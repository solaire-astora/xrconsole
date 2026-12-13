#include "stream_client.h"

#include <arpa/inet.h>
#include <chiaki/base64.h>
#include <chiaki/discovery.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <utility>

#include "log.h"
#include "psn_auth.h"
#include "status_screen.h"

namespace {

double NowSeconds() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + ts.tv_nsec * 1e-9;
}

ChiakiVideoResolutionPreset ResolutionPreset(int lines) {
    if (lines >= 1080) return CHIAKI_VIDEO_RESOLUTION_PRESET_1080p;
    if (lines >= 720) return CHIAKI_VIDEO_RESOLUTION_PRESET_720p;
    if (lines >= 540) return CHIAKI_VIDEO_RESOLUTION_PRESET_540p;
    return CHIAKI_VIDEO_RESOLUTION_PRESET_360p;
}

bool DecodePsnAccountId(const std::string& b64, uint8_t out[CHIAKI_PSN_ACCOUNT_ID_SIZE]) {
    size_t size = CHIAKI_PSN_ACCOUNT_ID_SIZE;
    return chiaki_base64_decode(b64.c_str(), b64.size(), out, &size) == CHIAKI_ERR_SUCCESS &&
           size == CHIAKI_PSN_ACCOUNT_ID_SIZE;
}

constexpr double kRetryDelaySeconds = 5.0;
constexpr double kRegistRetryDelaySeconds = 30.0;
constexpr double kPsnRetryDelaySeconds = 15.0;

// True if the console answers a discovery request at `host` (ready or in rest mode), i.e. it is
// on this network. Same request as ConsoleDiscovery.java, from the same local port range.
bool ConsoleAnswersOnLan(const std::string& host) {
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(9302);
    if (inet_pton(AF_INET, host.c_str(), &dst.sin_addr) != 1) return false;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    for (int port = 9303; port <= 9319; port++) {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        local.sin_port = htons(static_cast<uint16_t>(port));
        if (bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0) break;
    }
    timeval tv{0, 500000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    static const char kSearch[] = "SRCH * HTTP/1.1\ndevice-discovery-protocol-version:00030010\n";
    bool answered = false;
    for (int i = 0; i < 3 && !answered; i++) {
        sendto(fd, kSearch, sizeof(kSearch), 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
        char buf[512];
        sockaddr_in from{};
        socklen_t from_len = sizeof(from);
        const ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &from_len);
        answered = n > 0 && from.sin_addr.s_addr == dst.sin_addr.s_addr;
    }
    close(fd);
    return answered;
}

}  // namespace

StreamClient::StreamClient(std::string files_dir, std::string internal_dir)
    : files_dir_(std::move(files_dir)), internal_dir_(std::move(internal_dir)) {
    chiaki_log_init(&log_, CHIAKI_LOG_ALL & ~CHIAKI_LOG_VERBOSE & ~CHIAKI_LOG_DEBUG, &StreamClient::LogCb, nullptr);
    LOGI("config dir: %s", files_dir_.c_str());
}

StreamClient::~StreamClient() {
    CancelPreparing();
    if (regist_active_) {
        chiaki_regist_stop(&regist_);
        chiaki_regist_fini(&regist_);
    }
    if (session_active_) {
        chiaki_session_stop(&session_);
        chiaki_session_join(&session_);
        chiaki_session_fini(&session_);
    }
}

void StreamClient::Tick(ANativeWindow* window, StatusScreen& screen, JNIEnv* env, jobject activity) {
    const double now = NowSeconds();
    switch (state_) {
        case State::kIdle: {
            if (now < next_action_time_) return;
            next_action_time_ = now + 2.0;  // poll for xrconsole.conf every 2 s
            config_ = LoadConfig(files_dir_);
            log_.level_mask = config_.chiaki_verbose ? CHIAKI_LOG_ALL
                                                     : CHIAKI_LOG_ALL & ~CHIAKI_LOG_VERBOSE & ~CHIAKI_LOG_DEBUG;
            if (!config_.test_video.empty()) {
                screen.Release();
                if (test_video_.Start(files_dir_ + "/" + config_.test_video, video_, window)) {
                    state_ = State::kTestVideo;
                    next_stats_time_ = now + 5.0;
                } else {
                    state_ = State::kRetryWait;
                    next_action_time_ = now + kRetryDelaySeconds;
                    screen.Show(window, ScreenStatus::kError);
                }
                return;
            }
            const bool can_register = !config_.pin.empty() && !config_.psn_account_id.empty();
            const bool lan_ready = !config_.host.empty() && config_.HasKeys();
            const bool psn_ready = !config_.psn_console_uid.empty() && !config_.psn_account_id.empty() &&
                                   HasPsnTokens(internal_dir_);
            if (!lan_ready && !psn_ready && (config_.host.empty() || !can_register)) {
                if (!waiting_logged_) {
                    LOGI("not set up yet (need host + registration keys, or a PSN console); waiting for "
                         "SetupActivity or %s/xrconsole.conf",
                         files_dir_.c_str());
                    waiting_logged_ = true;
                }
                needs_setup_ = true;
                screen.Show(window, ScreenStatus::kWaitingForConfig);
                return;
            }
            needs_setup_ = false;
            waiting_logged_ = false;
            screen.Show(window, ScreenStatus::kWorking);
            if (!config_.host.empty() && !config_.HasKeys() && can_register) {
                StartRegistration(now);
                return;
            }
            if (psn_ready) {  // the LAN check and PSN setup take seconds: off this thread
                StartPreparing(lan_ready, true);
                return;
            }
            if (!StartSession(window, screen, env, activity, nullptr)) {
                state_ = State::kRetryWait;
                next_action_time_ = now + kRetryDelaySeconds;
                screen.Show(window, ScreenStatus::kError);
            }
            return;
        }

        case State::kPreparing: {
            const int result = prep_result_.load();
            if (result == 0) return;
            prep_thread_.join();
            ChiakiHolepunchSession hp = nullptr;
            {
                std::lock_guard<std::mutex> lock(hp_mutex_);
                std::swap(hp, hp_session_);
            }
            const bool ok = result > 0 && StartSession(window, screen, env, activity, result == 2 ? hp : nullptr);
            if (!ok) {
                state_ = State::kRetryWait;
                next_action_time_ = now + (result == 1 ? kRetryDelaySeconds : kPsnRetryDelaySeconds);
                screen.Show(window, ScreenStatus::kError);
                if (result < 0) LOGI("PSN connection failed; retrying in %.0f s", kPsnRetryDelaySeconds);
            }
            return;
        }

        case State::kRegistering: {
            const int result = regist_result_.load();
            if (result == 0) return;
            chiaki_regist_fini(&regist_);  // joins the regist thread
            regist_active_ = false;
            if (result > 0 && SaveKeys(files_dir_, new_regist_key_, new_rp_key_)) {
                LOGI("registered with console; keys saved to xrconsole.keys");
                state_ = State::kIdle;
                next_action_time_ = 0.0;
            } else {
                LOGE("registration failed; check PIN (it expires) and psn_account_id, retrying in %.0f s",
                     kRegistRetryDelaySeconds);
                state_ = State::kRetryWait;
                next_action_time_ = now + kRegistRetryDelaySeconds;
                screen.Show(window, ScreenStatus::kError);
            }
            return;
        }

        case State::kStreaming:
            if (quit_.load()) {
                StopSession(env);
                state_ = State::kRetryWait;
                next_action_time_ = now + kRetryDelaySeconds;
                screen.Show(window, ScreenStatus::kError);
                LOGI("session ended; reconnecting in %.0f s", kRetryDelaySeconds);
                return;
            }
            LogStats(now);
            return;

        case State::kTestVideo: {
            LogStats(now);
            if (now < next_action_time_) return;
            next_action_time_ = now + 2.0;
            const std::string current = config_.test_video;
            config_ = LoadConfig(files_dir_);
            if (config_.test_video != current) {  // removed or changed: go back to idle
                StopSession(env);
                state_ = State::kIdle;
                next_action_time_ = 0.0;
            }
            return;
        }

        case State::kRetryWait:
            if (now >= next_action_time_) {
                state_ = State::kIdle;
                next_action_time_ = 0.0;
            }
            return;
    }
}

void StreamClient::StartRegistration(double now) {
    ChiakiRegistInfo info{};
    info.target = CHIAKI_TARGET_PS5_1;
    info.host = config_.host.c_str();  // chiaki strdup()s it
    info.broadcast = false;
    info.psn_online_id = nullptr;
    if (!DecodePsnAccountId(config_.psn_account_id, info.psn_account_id)) {
        LOGE("psn_account_id must be the base64 of an 8-byte account id");
        state_ = State::kRetryWait;
        next_action_time_ = now + kRegistRetryDelaySeconds;
        return;
    }
    info.pin = static_cast<uint32_t>(std::strtoul(config_.pin.c_str(), nullptr, 10));
    info.console_pin = 0;
    info.holepunch_info = nullptr;
    info.rudp = nullptr;

    regist_result_ = 0;
    if (chiaki_regist_start(&regist_, &log_, &info, &StreamClient::RegistCb, this) != CHIAKI_ERR_SUCCESS) {
        LOGE("chiaki_regist_start failed");
        state_ = State::kRetryWait;
        next_action_time_ = now + kRegistRetryDelaySeconds;
        return;
    }
    regist_active_ = true;
    state_ = State::kRegistering;
    LOGI("registering with %s ...", config_.host.c_str());
}

bool StreamClient::StartSession(ANativeWindow* window, StatusScreen& screen, JNIEnv* env, jobject activity,
                                ChiakiHolepunchSession hp) {
    const bool psn = hp != nullptr;
    ChiakiConnectInfo info{};
    info.ps5 = true;
    if (psn) {
        // Registration happens over PSN inside the session; no keys or address needed.
        info.host = config_.psn_console_name.empty() ? "PSN" : config_.psn_console_name.c_str();
        if (!DecodePsnAccountId(config_.psn_account_id, info.psn_account_id)) {
            LOGE("psn_account_id must be the base64 of an 8-byte account id");
            chiaki_holepunch_session_fini(hp);
            return false;
        }
    } else {
        info.host = config_.host.c_str();
        if (!HexToBytes(config_.regist_key_hex, reinterpret_cast<uint8_t*>(info.regist_key),
                        sizeof(info.regist_key)) ||
            !HexToBytes(config_.rp_key_hex, info.morning, sizeof(info.morning))) {
            LOGE("xrconsole.keys is malformed; delete it to register again");
            return false;
        }
        DecodePsnAccountId(config_.psn_account_id, info.psn_account_id);  // optional for LAN play
    }
    chiaki_connect_video_profile_preset(&info.video_profile, ResolutionPreset(config_.resolution),
                                        config_.fps >= 60 ? CHIAKI_VIDEO_FPS_PRESET_60 : CHIAKI_VIDEO_FPS_PRESET_30);
    info.video_profile.codec = config_.h265 ? CHIAKI_CODEC_H265 : CHIAKI_CODEC_H264;
    if (config_.bitrate_kbps > 0) info.video_profile.bitrate = static_cast<unsigned>(config_.bitrate_kbps);
    info.video_profile_auto_downgrade = true;
    info.enable_keyboard = false;
    info.enable_dualsense = false;
    info.audio_video_disabled = CHIAKI_NONE_DISABLED;
    info.auto_regist = false;
    info.holepunch_session = hp;  // chiaki_session_init takes ownership, also on failure
    info.rudp_sock = nullptr;
    info.packet_loss_max = 0.05;
    info.enable_idr_on_fec_failure = true;

    if (config_.wakeup && !psn) {
        // The wake-up credential is the regist key text interpreted as hex.
        char key_text[sizeof(info.regist_key) + 1] = {};
        std::memcpy(key_text, info.regist_key, sizeof(info.regist_key));
        const uint64_t credential = std::strtoull(key_text, nullptr, 16);
        chiaki_discovery_wakeup(&log_, nullptr, config_.host.c_str(), credential, true);
    }

    screen.Release();  // MediaCodec has to become the surface's producer
    if (!video_.Start(window, config_.h265, static_cast<int>(info.video_profile.width),
                      static_cast<int>(info.video_profile.height))) {
        if (hp) chiaki_holepunch_session_fini(hp);
        return false;
    }

    connected_ = false;
    quit_ = false;
    if (chiaki_session_init(&session_, &info, &log_) != CHIAKI_ERR_SUCCESS) {
        LOGE("chiaki_session_init failed");
        video_.Stop();
        return false;
    }
    chiaki_session_set_event_cb(&session_, &StreamClient::EventCb, this);
    chiaki_session_set_video_sample_cb(&session_, &StreamClient::VideoCb, this);
    ChiakiAudioSink sink;
    audio_.GetSink(&sink);
    chiaki_session_set_audio_sink(&session_, &sink);
    if (chiaki_session_start(&session_) != CHIAKI_ERR_SUCCESS) {
        LOGE("chiaki_session_start failed");
        chiaki_session_fini(&session_);
        video_.Stop();
        return false;
    }
    session_active_ = true;
    state_ = State::kStreaming;
    next_stats_time_ = NowSeconds() + 5.0;
    wifi_lock_.Acquire(env, activity);
    LOGI("connecting to %s%s: %ux%u@%u %s %u kbps", info.host, psn ? " through PSN" : "", info.video_profile.width,
         info.video_profile.height, info.video_profile.max_fps, config_.h265 ? "HEVC" : "H.264",
         info.video_profile.bitrate);
    return true;
}

void StreamClient::StopSession(JNIEnv* env) {
    if (session_active_) {
        chiaki_session_stop(&session_);
        chiaki_session_join(&session_);
        chiaki_session_fini(&session_);
        session_active_ = false;
    }
    connected_ = false;
    test_video_.Stop();
    video_.Stop();
    audio_.Stop();
    wifi_lock_.Release(env);
}

void StreamClient::StartPreparing(bool lan, bool psn) {
    prep_result_ = 0;
    prep_cancel_ = false;
    state_ = State::kPreparing;
    prep_thread_ = std::thread(&StreamClient::PrepareRoute, this, lan, psn, config_);
}

void StreamClient::PrepareRoute(bool lan, bool psn, Config cfg) {
    if (lan) {
        if (ConsoleAnswersOnLan(cfg.host)) {
            LOGI("console %s answers on this network: connecting locally", cfg.host.c_str());
            prep_result_ = 1;
            return;
        }
        LOGI("console %s not found on this network%s", cfg.host.c_str(), psn ? "; connecting through PSN" : "");
    }
    prep_result_ = psn && !prep_cancel_ && ConnectPsn(cfg) ? 2 : -1;
}

bool StreamClient::ConnectPsn(const Config& cfg) {
    uint8_t uid[32];
    if (!HexToBytes(cfg.psn_console_uid, uid, sizeof(uid))) {
        LOGE("PSN: psn_console_uid must be 64 hex characters");
        return false;
    }
    const double start = NowSeconds();
    std::string error;
    const std::string token = FreshPsnAccessToken(internal_dir_, &error);
    if (token.empty()) {
        LOGE("PSN: %s", error.c_str());
        return false;
    }
    ChiakiHolepunchSession hp = chiaki_holepunch_session_init(token.c_str(), &log_);
    if (!hp) {
        LOGE("PSN: holepunch session init failed");
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(hp_mutex_);
        hp_session_ = hp;
    }
    if (cfg.psn_port_guessing) chiaki_holepunch_session_force_port_guessing(hp, true);
    auto fail = [this](const char* step, ChiakiErrorCode err) {
        LOGE("PSN: %s failed: %s", step, chiaki_error_string(err));
        std::lock_guard<std::mutex> lock(hp_mutex_);
        chiaki_holepunch_session_fini(hp_session_);
        hp_session_ = nullptr;
        return false;
    };
    LOGI("PSN: setting up a connection to %s ...", cfg.psn_console_name.empty() ? "the console"
                                                                                : cfg.psn_console_name.c_str());
    ChiakiErrorCode err = chiaki_holepunch_upnp_discover(hp);
    if (err != CHIAKI_ERR_SUCCESS) return fail("UPnP discovery", err);
    if (prep_cancel_) return fail("setup", CHIAKI_ERR_CANCELED);
    err = chiaki_holepunch_session_create(hp);
    if (err != CHIAKI_ERR_SUCCESS) return fail("creating the PSN session", err);
    err = holepunch_session_create_offer(hp);
    if (err != CHIAKI_ERR_SUCCESS) return fail("creating the control offer", err);
    int32_t increment = 0;
    bool random_ports = false;
    if (chiaki_holepunch_session_get_stun_allocation(hp, &increment, &random_ports)) {
        // How our NAT maps ports, from STUN: 0 = same public port for every peer (easy to punch),
        // a fixed step = predictable, random = symmetric NAT (hard without port guessing).
        LOGI("PSN: our NAT's port allocation: %s (increment %d)%s", random_ports ? "random" : "predictable",
             increment, cfg.psn_port_guessing ? ", port guessing on" : "");
    }
    err = chiaki_holepunch_session_start(hp, uid, CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS5);
    if (err != CHIAKI_ERR_SUCCESS) return fail("starting the session on the console", err);
    err = chiaki_holepunch_session_punch_hole(hp, CHIAKI_HOLEPUNCH_PORT_TYPE_CTRL);
    if (err != CHIAKI_ERR_SUCCESS) return fail("punching the control hole", err);
    LOGI("PSN: control connection ready after %.1f s", NowSeconds() - start);
    return true;
}

void StreamClient::CancelPreparing() {
    if (!prep_thread_.joinable()) return;
    prep_cancel_ = true;
    {
        std::lock_guard<std::mutex> lock(hp_mutex_);
        if (hp_session_) chiaki_holepunch_main_thread_cancel(hp_session_, true);
    }
    prep_thread_.join();
    std::lock_guard<std::mutex> lock(hp_mutex_);
    if (hp_session_) {
        chiaki_holepunch_session_fini(hp_session_);
        hp_session_ = nullptr;
    }
}

void StreamClient::Stop(JNIEnv* env) {
    CancelPreparing();
    if (regist_active_) {
        chiaki_regist_stop(&regist_);
        chiaki_regist_fini(&regist_);
        regist_active_ = false;
    }
    StopSession(env);
    state_ = State::kIdle;
    next_action_time_ = 0.0;
}

void StreamClient::SetControllerState(const ChiakiControllerState& state) {
    if (!session_active_ || !connected_) return;
    ChiakiControllerState copy = state;
    chiaki_session_set_controller_state(&session_, &copy);
}

void StreamClient::LogStats(double now) {
    if (now < next_stats_time_) return;
    next_stats_time_ = now + 5.0;
    LOGI("video: rendered %llu, dropped stale %llu", static_cast<unsigned long long>(video_.frames_rendered()),
         static_cast<unsigned long long>(video_.frames_dropped()));
}

void StreamClient::LogCb(ChiakiLogLevel level, const char* msg, void*) {
    // Verbose/debug lines only arrive when chiaki_verbose is set; log them at INFO, since the
    // headset drops DEBUG priority from logcat.
    const int prio = level == CHIAKI_LOG_ERROR     ? ANDROID_LOG_ERROR
                     : level == CHIAKI_LOG_WARNING ? ANDROID_LOG_WARN
                                                   : ANDROID_LOG_INFO;
    __android_log_write(prio, "XRConsole/chiaki", msg);
}

void StreamClient::RegistCb(ChiakiRegistEvent* event, void* user) {
    auto* self = static_cast<StreamClient*>(user);
    if (event->type == CHIAKI_REGIST_EVENT_TYPE_FINISHED_SUCCESS && event->registered_host) {
        const ChiakiRegisteredHost* host = event->registered_host;
        std::memcpy(self->new_regist_key_, host->rp_regist_key, sizeof(self->new_regist_key_));
        std::memcpy(self->new_rp_key_, host->rp_key, sizeof(self->new_rp_key_));
        LOGI("registered: console \"%s\"", host->server_nickname);
        self->regist_result_ = 1;
    } else {
        self->regist_result_ = -1;
    }
}

void StreamClient::EventCb(ChiakiEvent* event, void* user) {
    auto* self = static_cast<StreamClient*>(user);
    switch (event->type) {
        case CHIAKI_EVENT_CONNECTED:
            LOGI("connected");
            self->connected_ = true;
            break;
        case CHIAKI_EVENT_LOGIN_PIN_REQUEST:
            if (!self->config_.login_pin.empty()) {
                chiaki_session_set_login_pin(&self->session_,
                                             reinterpret_cast<const uint8_t*>(self->config_.login_pin.data()),
                                             self->config_.login_pin.size());
            } else {
                LOGE("console asks for its login passcode: set login_pin in xrconsole.conf");
            }
            break;
        case CHIAKI_EVENT_QUIT:
            LOGI("quit: %s%s%s", chiaki_quit_reason_string(event->quit.reason),
                 event->quit.reason_str ? " - " : "", event->quit.reason_str ? event->quit.reason_str : "");
            self->quit_ = true;
            break;
        default:
            break;
    }
}

bool StreamClient::VideoCb(uint8_t* buf, size_t buf_size, int32_t, bool, void* user) {
    return static_cast<StreamClient*>(user)->video_.PushSample(buf, buf_size);
}

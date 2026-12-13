#pragma once

#include <android/native_window.h>
#include <chiaki/log.h>
#include <chiaki/regist.h>
#include <chiaki/remote/holepunch.h>
#include <chiaki/session.h>
#include <jni.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "audio_player.h"
#include "config.h"
#include "test_video.h"
#include "video_decoder.h"
#include "wifi_lock.h"

class StatusScreen;

// Runs registration and the Remote Play session and owns the decoders.
// Every public method runs on the android_main thread; chiaki callbacks and the route worker
// only set atomics (or feed the decoders), and the main thread acts on them in Tick().
//
// Route: a console registered on the LAN is used directly. When a PSN console is also set up,
// a worker first checks whether the LAN console answers here; if not, it sets up a connection
// through PSN (libchiaki holepunch: NAT traversal, registration over PSN, no PIN).
class StreamClient {
public:
    // files_dir: xrconsole.conf / xrconsole.keys; internal_dir: PSN tokens (app-private).
    StreamClient(std::string files_dir, std::string internal_dir);
    ~StreamClient();

    void Tick(ANativeWindow* window, StatusScreen& screen, JNIEnv* env, jobject activity);
    void SetControllerState(const ChiakiControllerState& state);
    // Tears down registration/session (XR session stopped or app exiting).
    void Stop(JNIEnv* env);

    const Config& config() const { return config_; }
    // True while waiting for host / account / registration that only SetupActivity can provide.
    bool needs_setup() const { return needs_setup_; }

private:
    enum class State { kIdle, kRegistering, kPreparing, kStreaming, kTestVideo, kRetryWait };

    void StartRegistration(double now);
    void StartPreparing(bool lan, bool psn);
    void PrepareRoute(bool lan, bool psn, Config cfg);  // worker thread
    bool ConnectPsn(const Config& cfg);                 // worker thread
    void CancelPreparing();
    // hp: holepunch session from ConnectPsn for a PSN connection (owned from here on), or nullptr.
    bool StartSession(ANativeWindow* window, StatusScreen& screen, JNIEnv* env, jobject activity,
                      ChiakiHolepunchSession hp);
    void StopSession(JNIEnv* env);
    void LogStats(double now);

    static void LogCb(ChiakiLogLevel level, const char* msg, void* user);
    static void RegistCb(ChiakiRegistEvent* event, void* user);
    static void EventCb(ChiakiEvent* event, void* user);
    static bool VideoCb(uint8_t* buf, size_t buf_size, int32_t frames_lost, bool frame_recovered, void* user);

    std::string files_dir_;
    std::string internal_dir_;
    Config config_;
    ChiakiLog log_{};
    State state_ = State::kIdle;
    double next_action_time_ = 0.0;
    double next_stats_time_ = 0.0;
    bool waiting_logged_ = false;
    bool needs_setup_ = false;

    ChiakiRegist regist_{};
    bool regist_active_ = false;
    std::atomic<int> regist_result_{0};  // 0 pending, 1 success, -1 failure
    uint8_t new_regist_key_[16] = {};
    uint8_t new_rp_key_[16] = {};

    std::thread prep_thread_;
    std::atomic<int> prep_result_{0};  // 0 pending, 1 LAN, 2 PSN, -1 failed
    std::atomic<bool> prep_cancel_{false};
    std::mutex hp_mutex_;
    ChiakiHolepunchSession hp_session_ = nullptr;  // being set up by the worker, guarded by hp_mutex_

    ChiakiSession session_{};
    bool session_active_ = false;
    std::atomic<bool> connected_{false};
    std::atomic<bool> quit_{false};

    VideoDecoder video_;
    TestVideoSource test_video_;
    AudioPlayer audio_;
    WifiLowLatencyLock wifi_lock_;
};

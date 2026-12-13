#include "jni_bridge.h"

#include <chiaki/base64.h>
#include <chiaki/common.h>
#include <chiaki/log.h>
#include <chiaki/regist.h>
#include <chiaki/remote/holepunch.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include "config.h"
#include "log.h"
#include "psn_auth.h"

void EnsureChiakiInit() {
    static std::once_flag once;
    std::call_once(once, [] {
        const ChiakiErrorCode err = chiaki_lib_init();
        if (err != CHIAKI_ERR_SUCCESS) LOGE("chiaki_lib_init failed: %s", chiaki_error_string(err));
    });
}

void LaunchSetupActivity(JNIEnv* env, jobject activity) {
    jclass activity_class = env->GetObjectClass(activity);
    jmethodID get_package = env->GetMethodID(activity_class, "getPackageName", "()Ljava/lang/String;");
    jstring package = static_cast<jstring>(env->CallObjectMethod(activity, get_package));

    jclass intent_class = env->FindClass("android/content/Intent");
    jobject intent = env->NewObject(intent_class, env->GetMethodID(intent_class, "<init>", "()V"));
    jstring class_name = env->NewStringUTF("dev.xrconsole.SetupActivity");
    jmethodID set_class = env->GetMethodID(intent_class, "setClassName",
                                           "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;");
    env->DeleteLocalRef(env->CallObjectMethod(intent, set_class, package, class_name));
    constexpr jint kFlagActivityNewTask = 0x10000000;
    jmethodID add_flags = env->GetMethodID(intent_class, "addFlags", "(I)Landroid/content/Intent;");
    env->DeleteLocalRef(env->CallObjectMethod(intent, add_flags, kFlagActivityNewTask));

    jmethodID start = env->GetMethodID(activity_class, "startActivity", "(Landroid/content/Intent;)V");
    env->CallVoidMethod(activity, start, intent);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        LOGE("starting SetupActivity failed");
    } else {
        LOGI("launched SetupActivity");
    }
    env->DeleteLocalRef(class_name);
    env->DeleteLocalRef(intent);
    env->DeleteLocalRef(intent_class);
    env->DeleteLocalRef(package);
    env->DeleteLocalRef(activity_class);
}

namespace {

struct RegistWait {
    std::mutex mutex;
    std::condition_variable cv;
    int result = 0;  // 0 pending, 1 ok, -1 failed
    uint8_t regist_key[16] = {};
    uint8_t rp_key[16] = {};
    std::string console_name;
    std::string errors;  // chiaki's error lines, newline-separated (the first ones carry the hint)
    int error_count = 0;
};

void RegistLog(ChiakiLogLevel level, const char* msg, void* user) {
    __android_log_write(level == CHIAKI_LOG_ERROR ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO, "XRConsole/chiaki", msg);
    if (level == CHIAKI_LOG_ERROR) {
        auto* wait = static_cast<RegistWait*>(user);
        std::lock_guard<std::mutex> lock(wait->mutex);
        if (wait->error_count++ < 3) {
            if (!wait->errors.empty()) wait->errors += "\n";
            wait->errors += msg;
        }
    }
}

void RegistDone(ChiakiRegistEvent* event, void* user) {
    auto* wait = static_cast<RegistWait*>(user);
    std::lock_guard<std::mutex> lock(wait->mutex);
    if (event->type == CHIAKI_REGIST_EVENT_TYPE_FINISHED_SUCCESS && event->registered_host) {
        const ChiakiRegisteredHost* host = event->registered_host;
        std::memcpy(wait->regist_key, host->rp_regist_key, sizeof(wait->regist_key));
        std::memcpy(wait->rp_key, host->rp_key, sizeof(wait->rp_key));
        wait->console_name.assign(host->server_nickname, strnlen(host->server_nickname, sizeof(host->server_nickname)));
        wait->result = 1;
    } else {
        wait->result = -1;
    }
    wait->cv.notify_all();
}

std::string ToString(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* chars = env->GetStringUTFChars(s, nullptr);
    std::string out(chars);
    env->ReleaseStringUTFChars(s, chars);
    return out;
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL Java_dev_xrconsole_SetupActivity_nativeRegister(JNIEnv* env, jclass,
                                                                                    jstring files_dir_j,
                                                                                    jstring host_j,
                                                                                    jstring psn_account_id_j,
                                                                                    jstring pin_j) {
    EnsureChiakiInit();
    const std::string files_dir = ToString(env, files_dir_j);
    const std::string host = ToString(env, host_j);
    const std::string psn_account_id = ToString(env, psn_account_id_j);
    const std::string pin = ToString(env, pin_j);

    ChiakiRegistInfo info{};
    info.target = CHIAKI_TARGET_PS5_1;
    info.host = host.c_str();
    info.broadcast = false;
    size_t id_size = sizeof(info.psn_account_id);
    if (chiaki_base64_decode(psn_account_id.c_str(), psn_account_id.size(), info.psn_account_id, &id_size) !=
            CHIAKI_ERR_SUCCESS ||
        id_size != sizeof(info.psn_account_id)) {
        return env->NewStringUTF("PSN 账号 ID 格式不对，请重新登录 PSN");
    }
    info.pin = static_cast<uint32_t>(std::strtoul(pin.c_str(), nullptr, 10));

    RegistWait wait;
    ChiakiLog log;
    chiaki_log_init(&log, CHIAKI_LOG_ALL & ~CHIAKI_LOG_VERBOSE & ~CHIAKI_LOG_DEBUG, RegistLog, &wait);
    ChiakiRegist regist;
    if (chiaki_regist_start(&regist, &log, &info, RegistDone, &wait) != CHIAKI_ERR_SUCCESS) {
        return env->NewStringUTF("无法开始注册");
    }
    LOGI("registering with %s ...", host.c_str());
    {
        std::unique_lock<std::mutex> lock(wait.mutex);
        if (!wait.cv.wait_for(lock, std::chrono::seconds(30), [&] { return wait.result != 0; })) {
            lock.unlock();
            chiaki_regist_stop(&regist);
            lock.lock();
            if (wait.result == 0) wait.errors = "超时：主机没有响应";
        }
    }
    chiaki_regist_fini(&regist);  // joins the regist thread

    if (wait.result != 1) {
        const std::string message = wait.errors.empty() ? "注册失败" : wait.errors;
        LOGE("registration failed: %s", message.c_str());
        return env->NewStringUTF(message.c_str());
    }
    if (!SaveKeys(files_dir, wait.regist_key, wait.rp_key)) {
        return env->NewStringUTF("注册成功，但写入 xrconsole.keys 失败");
    }
    LOGI("registered with console \"%s\"", wait.console_name.c_str());
    return env->NewStringUTF(("ok:" + wait.console_name).c_str());
}

namespace {
void ChiakiToLogcat(ChiakiLogLevel level, const char* msg, void*) {
    __android_log_write(level == CHIAKI_LOG_ERROR     ? ANDROID_LOG_ERROR
                        : level == CHIAKI_LOG_WARNING ? ANDROID_LOG_WARN
                                                      : ANDROID_LOG_INFO,
                        "XRConsole/chiaki", msg);
}
}  // namespace

// Consoles on the logged-in PSN account that Remote Play over the internet can reach.
// Returns "ok\n" followed by one "<device uid hex>\t<name>\t<1 if remote play is enabled>" line per
// PS5, or "error:<message>". Blocking (token refresh + one PSN request).
extern "C" JNIEXPORT jstring JNICALL Java_dev_xrconsole_SetupActivity_nativeListPsnConsoles(JNIEnv* env, jclass,
                                                                                           jstring internal_dir_j) {
    EnsureChiakiInit();
    const std::string dir = ToString(env, internal_dir_j);
    PrepareCaBundle(dir);
    std::string error;
    const std::string token = FreshPsnAccessToken(dir, &error);
    if (token.empty()) return env->NewStringUTF(("error:" + error).c_str());

    ChiakiLog log;
    chiaki_log_init(&log, CHIAKI_LOG_ALL & ~CHIAKI_LOG_VERBOSE & ~CHIAKI_LOG_DEBUG, ChiakiToLogcat, nullptr);
    ChiakiHolepunchDeviceInfo* devices = nullptr;
    size_t count = 0;
    const ChiakiErrorCode err =
        chiaki_holepunch_list_devices(token.c_str(), CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS5, &devices, &count, &log);
    if (err != CHIAKI_ERR_SUCCESS) {
        return env->NewStringUTF((std::string("error:读取 PSN 主机列表失败：") + chiaki_error_string(err)).c_str());
    }
    std::string out = "ok\n";
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < count; i++) {
        const ChiakiHolepunchDeviceInfo& d = devices[i];
        for (uint8_t b : d.device_uid) {
            out += kHex[b >> 4];
            out += kHex[b & 0xf];
        }
        out += '\t';
        out.append(d.device_name, strnlen(d.device_name, sizeof(d.device_name)));
        out += d.remoteplay_enabled ? "\t1\n" : "\t0\n";
    }
    chiaki_holepunch_free_device_list(&devices);
    LOGI("PSN: %zu PS5 console(s) on the account", count);
    return env->NewStringUTF(out.c_str());
}

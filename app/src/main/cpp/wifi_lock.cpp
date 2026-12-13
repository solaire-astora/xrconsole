#include "wifi_lock.h"

#include "log.h"

namespace {

bool ClearException(JNIEnv* env, const char* what) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    LOGW("Wi-Fi lock: exception in %s", what);
    return true;
}

}  // namespace

void WifiLowLatencyLock::Acquire(JNIEnv* env, jobject activity) {
    if (lock_) return;
    constexpr jint kWifiModeFullLowLatency = 4;  // WifiManager.WIFI_MODE_FULL_LOW_LATENCY (API 29)

    jclass context_class = env->GetObjectClass(activity);
    jmethodID get_system_service =
        env->GetMethodID(context_class, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jstring wifi_name = env->NewStringUTF("wifi");
    jobject wifi_manager = env->CallObjectMethod(activity, get_system_service, wifi_name);
    env->DeleteLocalRef(wifi_name);
    env->DeleteLocalRef(context_class);
    if (ClearException(env, "getSystemService") || !wifi_manager) return;

    jclass wm_class = env->GetObjectClass(wifi_manager);
    jmethodID create_lock = env->GetMethodID(wm_class, "createWifiLock",
                                             "(ILjava/lang/String;)Landroid/net/wifi/WifiManager$WifiLock;");
    jstring tag = env->NewStringUTF("xrconsole");
    jobject lock = env->CallObjectMethod(wifi_manager, create_lock, kWifiModeFullLowLatency, tag);
    env->DeleteLocalRef(tag);
    env->DeleteLocalRef(wm_class);
    env->DeleteLocalRef(wifi_manager);
    if (ClearException(env, "createWifiLock") || !lock) return;

    jclass lock_class = env->GetObjectClass(lock);
    jmethodID acquire = env->GetMethodID(lock_class, "acquire", "()V");
    env->CallVoidMethod(lock, acquire);
    env->DeleteLocalRef(lock_class);
    if (ClearException(env, "WifiLock.acquire")) {
        env->DeleteLocalRef(lock);
        return;
    }
    lock_ = env->NewGlobalRef(lock);
    env->DeleteLocalRef(lock);
    LOGI("Wi-Fi low-latency lock acquired");
}

void WifiLowLatencyLock::Release(JNIEnv* env) {
    if (!lock_) return;
    jclass lock_class = env->GetObjectClass(lock_);
    jmethodID release = env->GetMethodID(lock_class, "release", "()V");
    env->CallVoidMethod(lock_, release);
    env->DeleteLocalRef(lock_class);
    ClearException(env, "WifiLock.release");
    env->DeleteGlobalRef(lock_);
    lock_ = nullptr;
    LOGI("Wi-Fi low-latency lock released");
}

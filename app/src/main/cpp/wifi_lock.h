#pragma once

#include <jni.h>

// Holds a WifiManager WIFI_MODE_FULL_LOW_LATENCY lock while streaming: turns off Wi-Fi
// power save and limits background scans, which otherwise show up as periodic stutter.
class WifiLowLatencyLock {
public:
    void Acquire(JNIEnv* env, jobject activity);
    void Release(JNIEnv* env);

private:
    jobject lock_ = nullptr;  // global ref to WifiManager.WifiLock
};

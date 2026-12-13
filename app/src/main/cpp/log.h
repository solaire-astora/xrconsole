#pragma once

#include <android/log.h>

#define XRCONSOLE_LOG_TAG "XRConsole"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, XRCONSOLE_LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, XRCONSOLE_LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, XRCONSOLE_LOG_TAG, __VA_ARGS__)

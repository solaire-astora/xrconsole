#pragma once

#include <jni.h>

// chiaki_lib_init() once per process: the VR activity and the 2D SetupActivity share it.
void EnsureChiakiInit();

// Starts dev.xrconsole.SetupActivity (2D window, own task) from the VR activity.
void LaunchSetupActivity(JNIEnv* env, jobject activity);

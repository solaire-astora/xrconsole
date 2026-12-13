#pragma once

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/native_window.h>
#include <jni.h>

// Values are passed to dev.xrconsole.StatusCard as ints: keep them in step with it.
enum class ScreenStatus {
    kWaitingForConfig = 0,  // "等待设置": the setup window is open / xrconsole.conf missing
    kWorking = 1,           // "正在连接": registering / waking / connecting
    kError = 2,             // "暂时连不上": last attempt failed, retrying
};

// While no video is playing, draws a status card (dev.xrconsole.StatusCard, rendered by Android's
// Canvas into a bitmap and drawn here as a texture) into the video surface with GLES, so the
// screen layer is visible and the state is readable in the headset. Without the Java side it
// falls back to a plain graphite fill. Release() must be called before MediaCodec takes the surface.
class StatusScreen {
public:
    StatusScreen(EGLDisplay display, EGLConfig config, EGLContext context, EGLSurface pbuffer)
        : display_(display), config_(config), context_(context), pbuffer_(pbuffer) {}

    // Looks up dev.xrconsole.StatusCard through the activity's class loader. `env` must belong to
    // the thread that calls Show(); the class reference is kept for the life of the process.
    void AttachJava(JNIEnv* env, jobject activity);

    void Show(ANativeWindow* window, ScreenStatus status);
    void Release();

private:
    bool DrawCard(int width, int height, ScreenStatus status);
    bool EnsureProgram();

    EGLDisplay display_;
    EGLConfig config_;
    EGLContext context_;
    EGLSurface pbuffer_;
    EGLSurface surface_ = EGL_NO_SURFACE;
    bool has_status_ = false;
    ScreenStatus status_ = ScreenStatus::kWaitingForConfig;

    JNIEnv* env_ = nullptr;
    jclass card_class_ = nullptr;
    jmethodID render_ = nullptr;
    GLuint program_ = 0;
    GLuint texture_ = 0;
};

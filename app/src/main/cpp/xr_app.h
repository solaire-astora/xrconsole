#pragma once

#include <EGL/egl.h>
#include <android/native_window.h>
#include <jni.h>

// openxr_platform.h needs the platform/graphics types above.
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

struct android_app;

// Where and how big the video screen is. A curved screen is a cylinder around `anchor`
// (XR_KHR_composition_layer_cylinder), so `fov_rad` is exactly its arc; a flat one is a quad
// `distance_m` in front of `anchor`.
struct ScreenView {
    float anchor[3];  // viewer position, LOCAL space
    float yaw;        // radians about +Y; 0 = facing -Z
    float distance_m;
    float fov_rad;    // horizontal field of view
    bool curved;
};

// Minimal OpenXR host: one world-locked quad layer backed by an Android surface swapchain
// (XR_KHR_android_surface_swapchain). The decoder renders into that surface directly and
// the compositor samples it once when composing the layer. No eye buffers are rendered.
class XrApp {
public:
    static constexpr int kSurfaceWidth = 1920;
    static constexpr int kSurfaceHeight = 1080;

    bool Init(android_app* app, JNIEnv* env);
    void Shutdown();

    void PollEvents();
    bool session_running() const { return session_running_; }
    bool exit_requested() const { return exit_requested_; }

    // Submits the screen layer. `show_frame` adds a teal border behind it (screen adjust mode).
    // Falls back to a flat quad if the runtime lacks the cylinder extension.
    void RenderFrame(const ScreenView& view, bool show_frame);
    bool supports_curved() const { return has_cylinder_ext_; }

    // Head position (LOCAL space) and yaw at the last frame's predicted display time.
    bool LocateHead(float pos[3], float* yaw) const;

    ANativeWindow* video_window() const { return window_; }
    EGLDisplay egl_display() const { return egl_display_; }
    EGLConfig egl_config() const { return egl_config_; }
    EGLContext egl_context() const { return egl_context_; }
    EGLSurface egl_pbuffer() const { return egl_pbuffer_; }

private:
    bool InitEgl();
    bool PaintSolid(ANativeWindow* window, float r, float g, float b);
    void OnSessionStateChanged(XrSessionState state);
    void RequestRefreshRate();

    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId system_id_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSpace local_space_ = XR_NULL_HANDLE;
    XrSpace view_space_ = XR_NULL_HANDLE;
    XrTime last_display_time_ = 0;
    XrSwapchain swapchain_ = XR_NULL_HANDLE;
    XrSwapchain frame_swapchain_ = XR_NULL_HANDLE;  // solid teal, shown behind the screen while adjusting
    ANativeWindow* frame_window_ = nullptr;
    XrEnvironmentBlendMode blend_mode_ = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    XrSessionState session_state_ = XR_SESSION_STATE_UNKNOWN;
    bool session_running_ = false;
    bool exit_requested_ = false;
    bool has_refresh_rate_ext_ = false;
    bool has_cylinder_ext_ = false;

    ANativeWindow* window_ = nullptr;

    EGLDisplay egl_display_ = EGL_NO_DISPLAY;
    EGLConfig egl_config_ = nullptr;
    EGLContext egl_context_ = EGL_NO_CONTEXT;
    EGLSurface egl_pbuffer_ = EGL_NO_SURFACE;
};

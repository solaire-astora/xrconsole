#include "xr_app.h"

#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/native_window_jni.h>
#include <android_native_app_glue.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "log.h"

namespace {

#define XR_CHECK(call)                                                       \
    do {                                                                     \
        const XrResult xr_check_result = (call);                             \
        if (XR_FAILED(xr_check_result)) {                                    \
            LOGE("%s failed: %d", #call, static_cast<int>(xr_check_result)); \
            return false;                                                    \
        }                                                                    \
    } while (0)

template <typename T>
bool GetProc(XrInstance instance, const char* name, T* fn) {
    const XrResult r = xrGetInstanceProcAddr(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(fn));
    if (XR_FAILED(r) || !*fn) {
        LOGE("xrGetInstanceProcAddr(%s) failed: %d", name, static_cast<int>(r));
        return false;
    }
    return true;
}

}  // namespace

bool XrApp::Init(android_app* app, JNIEnv* env) {
    PFN_xrInitializeLoaderKHR initialize_loader = nullptr;
    if (!GetProc(XR_NULL_HANDLE, "xrInitializeLoaderKHR", &initialize_loader)) return false;
    XrLoaderInitInfoAndroidKHR loader_info{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    loader_info.applicationVM = app->activity->vm;
    loader_info.applicationContext = app->activity->clazz;
    XR_CHECK(initialize_loader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loader_info)));

    uint32_t ext_count = 0;
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &ext_count, nullptr));
    std::vector<XrExtensionProperties> props(ext_count, {XR_TYPE_EXTENSION_PROPERTIES});
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, ext_count, &ext_count, props.data()));
    std::set<std::string> available;
    for (const auto& p : props) available.insert(p.extensionName);

    std::vector<const char*> extensions = {
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
        XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
        XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME,
    };
    for (const char* ext : extensions) {
        if (!available.count(ext)) {
            LOGE("required OpenXR extension missing: %s", ext);
            return false;
        }
    }
    has_refresh_rate_ext_ = available.count(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME) > 0;
    if (has_refresh_rate_ext_) extensions.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    has_cylinder_ext_ = available.count(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME) > 0;
    if (has_cylinder_ext_) extensions.push_back(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
    LOGI("curved screen (%s): %s", XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME,
         has_cylinder_ext_ ? "available" : "not available, using a flat quad");

    XrInstanceCreateInfoAndroidKHR android_info{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android_info.applicationVM = app->activity->vm;
    android_info.applicationActivity = app->activity->clazz;
    XrInstanceCreateInfo create_info{XR_TYPE_INSTANCE_CREATE_INFO};
    create_info.next = &android_info;
    std::strncpy(create_info.applicationInfo.applicationName, "XRConsole", XR_MAX_APPLICATION_NAME_SIZE - 1);
    create_info.applicationInfo.applicationVersion = 1;
    std::strncpy(create_info.applicationInfo.engineName, "none", XR_MAX_ENGINE_NAME_SIZE - 1);
    create_info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    create_info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    create_info.enabledExtensionNames = extensions.data();
    XR_CHECK(xrCreateInstance(&create_info, &instance_));

    XrInstanceProperties instance_props{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_SUCCEEDED(xrGetInstanceProperties(instance_, &instance_props))) {
        LOGI("OpenXR runtime: %s %u.%u.%u", instance_props.runtimeName,
             XR_VERSION_MAJOR(instance_props.runtimeVersion), XR_VERSION_MINOR(instance_props.runtimeVersion),
             XR_VERSION_PATCH(instance_props.runtimeVersion));
    }

    XrSystemGetInfo system_info{XR_TYPE_SYSTEM_GET_INFO};
    system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XR_CHECK(xrGetSystem(instance_, &system_info, &system_id_));

    // Required before session creation even though we never render with GL into XR images.
    PFN_xrGetOpenGLESGraphicsRequirementsKHR get_gles_requirements = nullptr;
    if (!GetProc(instance_, "xrGetOpenGLESGraphicsRequirementsKHR", &get_gles_requirements)) return false;
    XrGraphicsRequirementsOpenGLESKHR gles_requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    XR_CHECK(get_gles_requirements(instance_, system_id_, &gles_requirements));

    if (!InitEgl()) return false;

    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = egl_display_;
    binding.config = egl_config_;
    binding.context = egl_context_;
    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
    session_info.next = &binding;
    session_info.systemId = system_id_;
    XR_CHECK(xrCreateSession(instance_, &session_info, &session_));

    XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    space_info.poseInReferenceSpace.orientation.w = 1.0f;
    XR_CHECK(xrCreateReferenceSpace(session_, &space_info, &local_space_));
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR_CHECK(xrCreateReferenceSpace(session_, &space_info, &view_space_));

    uint32_t blend_count = 0;
    XR_CHECK(xrEnumerateEnvironmentBlendModes(instance_, system_id_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0,
                                              &blend_count, nullptr));
    std::vector<XrEnvironmentBlendMode> blend_modes(blend_count);
    XR_CHECK(xrEnumerateEnvironmentBlendModes(instance_, system_id_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                              blend_count, &blend_count, blend_modes.data()));
    if (!blend_modes.empty()) blend_mode_ = blend_modes[0];

    // The video surface (XR_KHR_android_surface_swapchain): format/sampleCount/faceCount/mipCount
    // are left 0 and arraySize 1; width/height become the surface's default buffer size.
    PFN_xrCreateSwapchainAndroidSurfaceKHR create_surface_swapchain = nullptr;
    if (!GetProc(instance_, "xrCreateSwapchainAndroidSurfaceKHR", &create_surface_swapchain)) return false;
    XrSwapchainCreateInfo swapchain_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    swapchain_info.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    swapchain_info.width = kSurfaceWidth;
    swapchain_info.height = kSurfaceHeight;
    swapchain_info.arraySize = 1;
    jobject surface = nullptr;
    XR_CHECK(create_surface_swapchain(session_, &swapchain_info, &swapchain_, &surface));
    window_ = ANativeWindow_fromSurface(env, surface);
    if (!window_) {
        LOGE("ANativeWindow_fromSurface failed");
        return false;
    }

    // Tiny solid-colour surface for the adjust-mode border; painted once, the compositor keeps it.
    swapchain_info.width = 16;
    swapchain_info.height = 16;
    jobject frame_surface = nullptr;
    if (XR_SUCCEEDED(create_surface_swapchain(session_, &swapchain_info, &frame_swapchain_, &frame_surface))) {
        frame_window_ = ANativeWindow_fromSurface(env, frame_surface);
        if (!frame_window_ || !PaintSolid(frame_window_, 0.133f, 0.722f, 0.812f)) LOGW("adjust-mode border unavailable");
    }
    LOGI("OpenXR ready: surface swapchain %dx%d, blend mode %d", kSurfaceWidth, kSurfaceHeight,
         static_cast<int>(blend_mode_));
    return true;
}

bool XrApp::InitEgl() {
    egl_display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(egl_display_, nullptr, nullptr)) {
        LOGE("eglInitialize failed: 0x%x", eglGetError());
        return false;
    }
    const EGLint config_attribs[] = {EGL_RED_SIZE,        8,
                                     EGL_GREEN_SIZE,      8,
                                     EGL_BLUE_SIZE,       8,
                                     EGL_ALPHA_SIZE,      8,
                                     EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
                                     EGL_SURFACE_TYPE,    EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                                     EGL_NONE};
    EGLint num_configs = 0;
    if (!eglChooseConfig(egl_display_, config_attribs, &egl_config_, 1, &num_configs) || num_configs < 1) {
        LOGE("eglChooseConfig failed: 0x%x", eglGetError());
        return false;
    }
    const EGLint context_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    egl_context_ = eglCreateContext(egl_display_, egl_config_, EGL_NO_CONTEXT, context_attribs);
    if (egl_context_ == EGL_NO_CONTEXT) {
        LOGE("eglCreateContext failed: 0x%x", eglGetError());
        return false;
    }
    const EGLint pbuffer_attribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    egl_pbuffer_ = eglCreatePbufferSurface(egl_display_, egl_config_, pbuffer_attribs);
    if (egl_pbuffer_ == EGL_NO_SURFACE || !eglMakeCurrent(egl_display_, egl_pbuffer_, egl_pbuffer_, egl_context_)) {
        LOGE("EGL pbuffer setup failed: 0x%x", eglGetError());
        return false;
    }
    return true;
}

bool XrApp::PaintSolid(ANativeWindow* window, float r, float g, float b) {
    EGLSurface surface = eglCreateWindowSurface(egl_display_, egl_config_, window, nullptr);
    if (surface == EGL_NO_SURFACE) return false;
    const bool ok = eglMakeCurrent(egl_display_, surface, surface, egl_context_);
    if (ok) {
        glClearColor(r, g, b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        eglSwapBuffers(egl_display_, surface);
    }
    eglMakeCurrent(egl_display_, egl_pbuffer_, egl_pbuffer_, egl_context_);
    eglDestroySurface(egl_display_, surface);
    return ok;
}

bool XrApp::LocateHead(float pos[3], float* yaw) const {
    if (view_space_ == XR_NULL_HANDLE || last_display_time_ == 0) return false;
    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(xrLocateSpace(view_space_, local_space_, last_display_time_, &loc))) return false;
    const XrSpaceLocationFlags needed = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if ((loc.locationFlags & needed) != needed) return false;
    pos[0] = loc.pose.position.x;
    pos[1] = loc.pose.position.y;
    pos[2] = loc.pose.position.z;
    // Yaw of the view's forward (-Z) vector, ignoring pitch and roll.
    const XrQuaternionf& q = loc.pose.orientation;
    const float fx = -2.0f * (q.x * q.z + q.w * q.y);
    const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    *yaw = std::atan2(-fx, -fz);
    return true;
}

void XrApp::Shutdown() {
    if (window_) ANativeWindow_release(window_);
    window_ = nullptr;
    if (frame_window_) ANativeWindow_release(frame_window_);
    frame_window_ = nullptr;
    if (frame_swapchain_ != XR_NULL_HANDLE) xrDestroySwapchain(frame_swapchain_);
    frame_swapchain_ = XR_NULL_HANDLE;
    if (swapchain_ != XR_NULL_HANDLE) xrDestroySwapchain(swapchain_);
    if (view_space_ != XR_NULL_HANDLE) xrDestroySpace(view_space_);
    view_space_ = XR_NULL_HANDLE;
    if (local_space_ != XR_NULL_HANDLE) xrDestroySpace(local_space_);
    if (session_ != XR_NULL_HANDLE) xrDestroySession(session_);
    if (instance_ != XR_NULL_HANDLE) xrDestroyInstance(instance_);
    swapchain_ = XR_NULL_HANDLE;
    local_space_ = XR_NULL_HANDLE;
    session_ = XR_NULL_HANDLE;
    instance_ = XR_NULL_HANDLE;
    if (egl_display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(egl_display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (egl_pbuffer_ != EGL_NO_SURFACE) eglDestroySurface(egl_display_, egl_pbuffer_);
        if (egl_context_ != EGL_NO_CONTEXT) eglDestroyContext(egl_display_, egl_context_);
        eglTerminate(egl_display_);
    }
    egl_display_ = EGL_NO_DISPLAY;
}

void XrApp::PollEvents() {
    if (instance_ == XR_NULL_HANDLE) return;
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance_, &event) == XR_SUCCESS) {
        switch (event.type) {
            case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
                OnSessionStateChanged(reinterpret_cast<const XrEventDataSessionStateChanged*>(&event)->state);
                break;
            case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
                LOGW("OpenXR instance loss pending");
                exit_requested_ = true;
                break;
            case XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB: {
                const auto* e = reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB*>(&event);
                LOGI("display refresh rate %.0f -> %.0f Hz", e->fromDisplayRefreshRate, e->toDisplayRefreshRate);
                break;
            }
            default:
                break;
        }
        event = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void XrApp::OnSessionStateChanged(XrSessionState state) {
    LOGI("session state %d -> %d", static_cast<int>(session_state_), static_cast<int>(state));
    session_state_ = state;
    switch (state) {
        case XR_SESSION_STATE_READY: {
            XrSessionBeginInfo begin_info{XR_TYPE_SESSION_BEGIN_INFO};
            begin_info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            if (XR_SUCCEEDED(xrBeginSession(session_, &begin_info))) {
                session_running_ = true;
                RequestRefreshRate();
            } else {
                LOGE("xrBeginSession failed");
            }
            break;
        }
        case XR_SESSION_STATE_STOPPING:
            xrEndSession(session_);
            session_running_ = false;
            break;
        case XR_SESSION_STATE_EXITING:
        case XR_SESSION_STATE_LOSS_PENDING:
            session_running_ = false;
            exit_requested_ = true;
            break;
        default:
            break;
    }
}

void XrApp::RequestRefreshRate() {
    if (!has_refresh_rate_ext_) return;
    PFN_xrEnumerateDisplayRefreshRatesFB enumerate_rates = nullptr;
    PFN_xrRequestDisplayRefreshRateFB request_rate = nullptr;
    if (!GetProc(instance_, "xrEnumerateDisplayRefreshRatesFB", &enumerate_rates) ||
        !GetProc(instance_, "xrRequestDisplayRefreshRateFB", &request_rate)) {
        return;
    }
    uint32_t count = 0;
    if (XR_FAILED(enumerate_rates(session_, 0, &count, nullptr)) || count == 0) return;
    std::vector<float> rates(count);
    if (XR_FAILED(enumerate_rates(session_, count, &count, rates.data()))) return;
    std::string list;
    for (float r : rates) list += std::to_string(static_cast<int>(r)) + " ";
    // 60 fps content can't be paced evenly at 72/90 Hz (no 60/120 Hz), so take the highest rate:
    // the shortest hold time per repeated frame.
    const float best = *std::max_element(rates.begin(), rates.end());
    const XrResult r = request_rate(session_, best);
    LOGI("display refresh rates: %s-> requested %.0f Hz (%d)", list.c_str(), best, static_cast<int>(r));
}

void XrApp::RenderFrame(const ScreenView& view, bool show_frame) {
    XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frame_state{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(xrWaitFrame(session_, &wait_info, &frame_state))) return;
    last_display_time_ = frame_state.predictedDisplayTime;
    XrFrameBeginInfo begin_info{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(xrBeginFrame(session_, &begin_info))) return;

    const XrQuaternionf orientation = {0.0f, std::sin(view.yaw * 0.5f), 0.0f, std::cos(view.yaw * 0.5f)};
    const float aspect = static_cast<float>(kSurfaceWidth) / kSurfaceHeight;
    const bool show_border = show_frame && frame_swapchain_ != XR_NULL_HANDLE;
    constexpr float kBorderFraction = 0.02f;  // of the screen width, on every side
    constexpr float kBorderBehindM = 0.01f;

    XrSwapchainSubImage video{};
    video.swapchain = swapchain_;
    video.imageRect.extent = {kSurfaceWidth, kSurfaceHeight};
    XrSwapchainSubImage border_image{};
    border_image.swapchain = frame_swapchain_;
    border_image.imageRect.extent = {16, 16};

    // Layers are composited in order: border first, video on top.
    XrCompositionLayerQuad quads[2];
    XrCompositionLayerCylinderKHR cylinders[2];
    const XrCompositionLayerBaseHeader* layers[2];
    uint32_t count = 0;

    if (view.curved && has_cylinder_ext_) {
        // Cylinder around the viewer: pose = viewer, the screen is `radius` down its -Z.
        XrCompositionLayerCylinderKHR screen{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
        screen.space = local_space_;
        screen.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        screen.subImage = video;
        screen.pose.orientation = orientation;
        screen.pose.position = {view.anchor[0], view.anchor[1], view.anchor[2]};
        screen.radius = view.distance_m;
        screen.centralAngle = view.fov_rad;
        screen.aspectRatio = aspect;  // arc length : height, keeps the picture 16:9 along the arc
        if (show_border) {
            XrCompositionLayerCylinderKHR border = screen;
            border.subImage = border_image;
            border.radius = view.distance_m + kBorderBehindM;
            const float arc = view.distance_m * view.fov_rad;
            const float margin = kBorderFraction * arc;
            border.centralAngle = (arc + 2 * margin) / border.radius;
            border.aspectRatio = (arc + 2 * margin) / (arc / aspect + 2 * margin);
            cylinders[0] = border;
            layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cylinders[0]);
        }
        cylinders[1] = screen;
        layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&cylinders[1]);
    } else {
        const float fx = -std::sin(view.yaw), fz = -std::cos(view.yaw);  // forward
        const float width_m = 2.0f * view.distance_m * std::tan(view.fov_rad / 2.0f);
        XrCompositionLayerQuad screen{XR_TYPE_COMPOSITION_LAYER_QUAD};
        screen.space = local_space_;
        screen.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        screen.subImage = video;
        screen.pose.orientation = orientation;
        screen.pose.position = {view.anchor[0] + fx * view.distance_m, view.anchor[1],
                                view.anchor[2] + fz * view.distance_m};
        screen.size = {width_m, width_m / aspect};
        if (show_border) {
            XrCompositionLayerQuad border = screen;
            border.subImage = border_image;
            border.pose.position = {screen.pose.position.x + fx * kBorderBehindM, screen.pose.position.y,
                                    screen.pose.position.z + fz * kBorderBehindM};
            const float margin = kBorderFraction * width_m;
            border.size = {width_m + 2 * margin, width_m / aspect + 2 * margin};
            quads[0] = border;
            layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quads[0]);
        }
        quads[1] = screen;
        layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quads[1]);
    }

    XrFrameEndInfo end_info{XR_TYPE_FRAME_END_INFO};
    end_info.displayTime = frame_state.predictedDisplayTime;
    end_info.environmentBlendMode = blend_mode_;
    end_info.layerCount = frame_state.shouldRender ? count : 0;
    end_info.layers = layers;
    xrEndFrame(session_, &end_info);
}

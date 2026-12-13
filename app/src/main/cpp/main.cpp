// XRConsole: minimal PS5 Remote Play client for PICO headsets.
// libchiaki receives the stream, MediaCodec decodes straight into an OpenXR
// Android-surface swapchain, and the compositor shows it as one quad layer.

#include <android_native_app_glue.h>
#include <chiaki/common.h>
#include <jni.h>

#include <ctime>
#include <string>

#include "config.h"
#include "gamepad.h"
#include "jni_bridge.h"
#include "log.h"
#include "psn_auth.h"
#include "screen_control.h"
#include "status_screen.h"
#include "stream_client.h"
#include "xr_app.h"

namespace {

struct AppContext {
    Gamepad gamepad;
    bool resumed = false;
};

void OnAppCmd(android_app* app, int32_t cmd) {
    auto* ctx = static_cast<AppContext*>(app->userData);
    switch (cmd) {
        case APP_CMD_RESUME: ctx->resumed = true; break;
        case APP_CMD_PAUSE: ctx->resumed = false; break;
        default: break;
    }
}

int32_t OnInputEvent(android_app* app, AInputEvent* event) {
    auto* ctx = static_cast<AppContext*>(app->userData);
    return ctx->gamepad.OnInputEvent(event) ? 1 : 0;
}

double NowSeconds() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + ts.tv_nsec * 1e-9;
}

}  // namespace

void android_main(android_app* app) {
    JNIEnv* env = nullptr;
    app->activity->vm->AttachCurrentThread(&env, nullptr);

    AppContext ctx;
    app->userData = &ctx;
    app->onAppCmd = OnAppCmd;
    app->onInputEvent = OnInputEvent;

    EnsureChiakiInit();

    XrApp xr;
    const bool xr_ok = xr.Init(app, env);
    if (!xr_ok) {
        LOGE("OpenXR init failed, finishing");
        ANativeActivity_finish(app->activity);
    }

    const char* files_dir = app->activity->externalDataPath ? app->activity->externalDataPath
                                                            : app->activity->internalDataPath;
    const std::string dir = files_dir ? files_dir : ".";
    const std::string internal_dir = app->activity->internalDataPath ? app->activity->internalDataPath : dir;
    PrepareCaBundle(internal_dir);
    StatusScreen screen(xr.egl_display(), xr.egl_config(), xr.egl_context(), xr.egl_pbuffer());
    screen.AttachJava(env, app->activity->clazz);
    StreamClient stream(dir, internal_dir);
    const Config initial = LoadConfig(dir);
    ScreenController screen_ctl(initial.screen_distance_m, initial.screen_fov_deg,
                                initial.screen_curved && xr.supports_curved());
    LOGI("screen: %s, %.0f° wide at %.2f m; hold L3+R3 for 1 s to adjust", screen_ctl.curved() ? "curved" : "flat",
         screen_ctl.fov_deg(), screen_ctl.distance_m());
    bool finishing = false;
    bool setup_launched = false;  // at most once per time the XR session runs

    while (!app->destroyRequested) {
        // Block while there's nothing to render; otherwise just drain pending events.
        for (;;) {
            const int timeout_ms = (!xr_ok || (!ctx.resumed && !xr.session_running())) ? 100 : 0;
            int events = 0;
            android_poll_source* source = nullptr;
            const int ident = ALooper_pollOnce(timeout_ms, nullptr, &events, reinterpret_cast<void**>(&source));
            if (ident < 0 && ident != ALOOPER_POLL_CALLBACK) break;
            if (source) source->process(app, source);
            if (app->destroyRequested) break;
        }
        if (!xr_ok || app->destroyRequested) continue;

        xr.PollEvents();
        if (xr.exit_requested() && !finishing) {
            finishing = true;
            ANativeActivity_finish(app->activity);
        }
        if (!xr.session_running()) {
            stream.Stop(env);  // no-op when already idle
            setup_launched = false;
            continue;
        }

        stream.Tick(xr.video_window(), screen, env, app->activity->clazz);
        if (stream.needs_setup() && !setup_launched) {
            setup_launched = true;
            LaunchSetupActivity(env, app->activity->clazz);
        }
        ChiakiControllerState pad;
        ctx.gamepad.Poll(&pad);
        const bool was_adjusting = screen_ctl.adjusting();
        const ScreenController::Result r = screen_ctl.Update(pad, NowSeconds());
        if (r.send_idle) {
            ChiakiControllerState idle;
            chiaki_controller_state_set_idle(&idle);
            stream.SetControllerState(idle);
        }
        if (r.forward) stream.SetControllerState(pad);
        if (r.recenter) {
            float head[3], yaw;
            if (xr.LocateHead(head, &yaw)) screen_ctl.Recenter(head, yaw);
        }
        if (screen_ctl.adjusting() != was_adjusting) {
            LOGI("screen adjust mode %s: %s, %.0f° wide at %.2f m (%.2f m across)",
                 screen_ctl.adjusting() ? "on" : "off", screen_ctl.curved() ? "curved" : "flat", screen_ctl.fov_deg(),
                 screen_ctl.distance_m(), screen_ctl.width_m());
        }
        if (r.save &&
            !SaveScreenLayout(dir, screen_ctl.distance_m(), screen_ctl.fov_deg(), screen_ctl.curved())) {
            LOGW("could not save screen layout to xrconsole.conf");
        }
        ScreenView view{};
        screen_ctl.Anchor(view.anchor, &view.yaw);
        view.distance_m = screen_ctl.distance_m();
        view.fov_rad = screen_ctl.fov_deg() * 3.14159265f / 180.0f;
        view.curved = screen_ctl.curved();
        xr.RenderFrame(view, screen_ctl.adjusting());
    }

    stream.Stop(env);
    screen.Release();
    xr.Shutdown();
    app->activity->vm->DetachCurrentThread();
}

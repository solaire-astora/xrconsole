# XRConsole — PS5 Remote Play on PICO headsets (prototype)

A minimal native OpenXR app: **libchiaki** (from [chiaki-ng](https://github.com/streetpea/chiaki-ng)) receives the
PS5 Remote Play stream, **MediaCodec** decodes it straight into an **OpenXR Android surface swapchain**
(`XR_KHR_android_surface_swapchain`), and the compositor shows it as a single world-locked **quad layer**.
No eye buffers are rendered by the app.

```
PS5 ──Remote Play (LAN)──▶ libchiaki ──AU──▶ MediaCodec (c2.qti.*.decoder.low_latency)
                                                   │ renders newest frame only
                                                   ▼
                              Surface from xrCreateSwapchainAndroidSurfaceKHR
                                                   │ the compositor samples it directly
                                                   ▼
                                       XrCompositionLayerQuad (2.4 m wide, 2.5 m away)
```

Why this shape: a regular 2D Android player is composed as a window first and only then drawn into the VR
view, which adds resampling and latency. A composition layer backed by a surface swapchain hands the decoded
frame to the OpenXR compositor directly, which samples it once.

## Layout

| Path | What |
|---|---|
| `app/src/main/cpp/main.cpp` | `android_main` loop (NativeActivity) |
| `app/src/main/cpp/xr_app.*` | OpenXR instance/session, EGL (binding only), surface swapchain, quad layer, refresh rate |
| `app/src/main/cpp/stream_client.*` | registration + session state machine, config, wake-up |
| `app/src/main/cpp/video_decoder.*` | low-latency MediaCodec, drops stale frames |
| `app/src/main/cpp/audio_player.*` | Opus via MediaCodec → AAudio (low latency, bounded queue) |
| `app/src/main/cpp/gamepad.*` | Android gamepad (DualSense over Bluetooth) → `ChiakiControllerState` |
| `app/src/main/cpp/status_screen.*` | status card drawn into the surface when not streaming (text and layout from `StatusCard.java`, uploaded as a GLES texture) |
| `app/src/main/cpp/wifi_lock.*` | `WIFI_MODE_FULL_LOW_LATENCY` lock while streaming |
| `app/src/main/cpp/CMakeLists.txt` | builds the app against `third_party/prebuilt`; with `XRCONSOLE_DEPS_FROM_SOURCE=ON` (used by `tools/build_deps.sh`) builds libchiaki the way chiaki-ng's Android build does instead (OpenSSL/json-c/miniupnpc external projects, curl submodule) |
| `third_party/prebuilt/arm64-v8a` | static libchiaki + OpenSSL, curl, json-c, miniupnpc, nanopb, jerasure, gf-complete and their headers, built by `tools/build_deps.sh`; `SOURCES.txt` lists the exact sources |
| `third_party/chiaki-ng` | not in Git: chiaki-ng at a pinned commit + 4 submodules (nanopb, jerasure, gf-complete, curl), fetched by `tools/setup.sh` |
| `app/src/main/cpp/test_video.*` | debug source: plays a local mp4 through the same decoder/surface |
| `app/src/main/cpp/screen_control.*` | gamepad-driven screen size/distance/curvature/recenter (pure logic, host-testable) |
| `app/src/main/cpp/jni_bridge.*` | starts `SetupActivity` from the VR side; `nativeRegister` (libchiaki registration) for it |
| `app/src/main/java/dev/xrconsole/SetupActivity.java` | 2D first-run setup: PSN account id (scan from a computer / WebView / typed) → pick console → Link Device PIN → register |
| `app/src/main/java/dev/xrconsole/Ui.java`, `StatusCard.java` | the look of the setup window and the VR status card ("Graphite Query" style: graphite grid canvas, flat modules, light type, one teal accent `#22B8CF`) |
| `app/src/main/java/dev/xrconsole/PsnLogin.java` | PSN OAuth: fixed login link, code → token → account id (as chiaki-ng's `psnaccountid.cpp`) |
| `app/src/main/java/dev/xrconsole/ConsoleDiscovery.java` | LAN discovery (UDP 9302 `SRCH`, as libchiaki's `discovery.c`) |
| `app/src/main/java/dev/xrconsole/ConfigFile.java` | updates keys in `xrconsole.conf` without touching other lines |
| `tools/xrconsole-login.html` | computer-side PSN login page: Sony login → paste the redirect → `xrconsole://setup?code=…` QR code (self-contained, no network) |
| `tools/make_icon.py` | the app icon: writes the adaptive icon layers (`res/drawable/ic_launcher_*.xml`), `tools/icon.svg`, and `assets/icon.jpg` (1024×1024, for the Vibe Lab listing; `assets/` is not in Git) |
| `tools/` | `build_deps.sh` (rebuild `third_party/prebuilt`), `setup.sh` (fetch what it needs), `protoc` shim (grpcio-tools in `tools/venv`, no system install), `make_test_clip.swift` |

## Build

Requirements: Android SDK with NDK 27.2.12479018 and CMake 3.22.1, JDK 17. That is also what the
PICO Vibe Lab build service has: it builds `./gradlew assembleRelease` from the GitHub repository and signs the APK
itself, so the release build type has no signing config. Only public Maven repositories are used (Google,
Maven Central); nothing else is downloaded or run during the build.

```bash
./gradlew assembleDebug
adb install -r -g app/build/outputs/apk/debug/app-debug.apk
```

libchiaki and its dependencies are linked from `third_party/prebuilt/arm64-v8a` (committed). Building them needs
Python (protoc + nanopb), Perl and make (OpenSSL) and downloads from openssl.org and GitHub, which the build
service doesn't allow, so they are rebuilt on a developer machine when chiaki-ng changes (or the package name,
which is compiled into curl's CA bundle path):

```bash
tools/setup.sh          # once: chiaki-ng at the pinned commit + submodules, tools/venv with grpcio-tools
tools/build_deps.sh     # rebuilds third_party/prebuilt/arm64-v8a with NDK 27.2.12479018; commit the result
```

`tests/screen_control_test.cpp` unit-tests the screen adjustment logic on the Mac; the build command is at the
top of the file (use Xcode's toolchain, e.g. `DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`).

## Run

On the PS5 first: Settings → System → Remote Play → enable Remote Play. For wake-up from rest mode also enable
"Stay connected to the internet" and "Enable turning on PS5 from network" under Power Saving.

### First run: everything in the headset

Launch **XRConsole**. While it is not set up, it opens **XRConsole 设置** (a 2D window over the VR view):

1. **Log in to PSN** (the account used on the PS5) to get its account id, stored as `psn_account_id`:
   - **在头显里登录（推荐, first option）**: Sony's page in a WebView; the app catches the redirect itself. Needs a
     headset network that loads Sony's login page well, and an account that signs in with a password.
   - **扫码登录** (fallback): on a computer, open `tools/xrconsole-login.html` (a local file is fine) and log in on
     Sony's page from there; PS App QR sign-in works because the login is on the computer's screen. Paste
     the address the login tab lands on (`remoteplay.dl.playstation.net/remoteplay/redirect?code=…`) back
     into the page, which shows a QR code of `xrconsole://setup?code=…`. In the headset press **打开扫码** (the
     system scanner, `com.picoxr.qrcode.action.scan`), scan it, press **复制**, and go back to the setup
     window: it reads the link from the clipboard, clears it, and exchanges the code for the account id
     (two small requests from the headset).
   - **直接填写账号 ID** (small button): the id never changes; step 2 shows it, so it can be typed on another
     headset or after a reinstall.

   The code works once and expires within minutes; if Sony refuses it, press 重新开始 on the page and log in
   again. The password is typed into Sony's page only and is not stored. `xrconsole://setup?account_id=…` is
   also accepted.
2. **Pick the PS5** from the consoles found on the LAN (ready or in rest mode), or type its IP.
3. On the PS5 open **Settings → System → Remote Play → Link Device**, type the 8-digit number and press
   **注册**. On success `host` goes to `xrconsole.conf`, the keys to `xrconsole.keys`, and the app switches back to
   the VR view, wakes the console and connects.

Pair a DualSense with the headset over Bluetooth to play. **XRConsole 设置** also has its own launcher entry, to
re-register or switch consoles later ("已注册过，直接开始" skips back to VR).

### Sharing with the team

Send two things: the APK and `tools/xrconsole-login.html`. Its Sony login link must stay identical to
`PsnLogin.loginUrl()`.

Why it works this way: Sony's redirect after login is fixed to its own page, so outside the headset's WebView
nothing can catch the code automatically; the phone can't scan a code shown inside the headset; and the
headset's system scanner opens `https://` results in the browser but offers **复制** for anything else, which
is why the page wraps the code in a `xrconsole://` link.

### Screen size and position

Hold **L3 + R3** (both sticks pressed) for 1 s. A teal border appears and the gamepad stops going to the
console until you leave:

| Input | Effect |
|---|---|
| left stick up / down | bigger / smaller (horizontal field of view, 30°–120°) |
| right stick up / down | further / closer, same field of view (1–8 m) |
| R1 | curved ↔ flat |
| △ | put the screen in front of where you are looking |
| □ | back to the default (~62° at 2.5 m) |
| ✕, or L3 + R3 for 1 s | keep and leave (saved to `xrconsole.conf`) |
| ○ | undo and leave |

The screen is curved by default: an `XR_KHR_composition_layer_cylinder` layer centred on the viewer, so the
field of view is exactly the arc's angle and every point is the same distance away (no stretched edges at
wide angles). The picture stays 16:9 along the arc. Without the extension the app falls back to a flat quad.
Settings are stored as `screen_distance_m` / `screen_fov_deg` / `screen_curved`; an old `screen_width_m` is
read as a flat screen's width and converted.

### Alternatively: config file

Everything the setup writes can be pushed by hand instead (`xrconsole.conf.example`; with `pin` set the VR app
registers by itself):

```bash
adb push xrconsole.conf /sdcard/Android/data/dev.xrconsole/files/xrconsole.conf
```

While nothing is streaming the screen shows a status card: **等待设置** = not set up, **正在连接** = registering /
connecting, **暂时连不上** = last attempt failed (retries every 5 s; 30 s after a failed registration). Logs: `adb logcat -s XRConsole XRConsole/chiaki`.

### Without a console: test video

`test_video=<file>` in `xrconsole.conf` plays a local mp4 through the same decoder, surface and quad (looping,
at the file's timing). `tools/make_test_clip.swift` makes a 1920×1080 60 fps H.264 clip with a sweeping bar and
a per-frame block row, so drops/repeats are visible:

```bash
swift tools/make_test_clip.swift /tmp/test.mp4 10
adb push /tmp/test.mp4 /sdcard/Android/data/dev.xrconsole/files/test.mp4
```

`psn_account_id` is the base64 of the 8-byte little-endian PSN `user_id`. Besides the in-app setup,
`third_party/chiaki-ng/scripts/psn-account-id.py` prints it from a computer.

## Verified on a PICO headset (PICO OS 6.4.0), without a console

- OpenXR: instance/session via the Khronos loader, session reaches FOCUSED, surface swapchain 1920×1080,
  refresh rates offered 72/90 → 90 Hz requested.
- Status screen (EGL into the surface) shows in both eyes, correctly oriented.
- Test video (60 fps H.264): `c2.qti.avc.decoder.low_latency`, ~58 frames/s rendered, ~4% dropped as
  "stale" (two frames decoded at once → only the newest is rendered).
- Session path against a host that refuses: `c2.qti.hevc.decoder.low_latency` starts, chiaki session
  request fails, decoder stops, EGL takes the surface back (red band), retries every 5 s; Wi-Fi lock
  acquire/release works. Registration path fails cleanly the same way.
- Setup: with no config the VR activity opens **XRConsole 设置**; it shows as a 2D window over the running VR
  view (the XR session stays FOCUSED). Sony's login page loads in the WebView. Step 2 lists nothing on a
  network without a PS5; manual IP → step 3 → PIN → `nativeRegister` runs libchiaki registration and shows
  its error in the window. "已注册过，直接开始" switches back to the VR activity, which then connects.

## Verified with a real PS5 (home network)

- Discovery finds the PS5; Link Device PIN registration in the setup window succeeds; the stream runs at
  1920×1080 HEVC 15 Mbps, ~59.8 frames/s shown, ~0.05% stale drops; stereo 48 kHz audio; a DualSense paired
  with the headset drives the console. Leaving VR stops the session, coming back reconnects.
- The in-headset PSN login timed out on that network (every connection from the headset to Sony took
  8–10 s); the account id was fetched on a computer instead.
- System scanner: a `xrconsole://setup?code=…` QR code from the Mac screen is read, 复制 puts it on the
  clipboard, and the setup window picks it up on focus and sends the code to Sony (a fake code: HTTP 400 in
  1.4 s on an office network). The page's QR encoder decodes correctly with CoreImage for versions 1–6 and
  all 8 masks.
- **Not yet verified: the scan path with a real login.**

## Known limits (prototype)

- 60 fps content on the headset's 72–90 Hz display can't be paced evenly (no 60/120 Hz mode); the app asks for the
  highest rate. Frame-release pacing against `xrWaitFrame` is a next step.
- No PICO controller input yet, only Android gamepads. No haptics / adaptive triggers / touchpad / mic.
- PS5 only.
- In-headset UI is the setup window and a status card while not streaming; no overlay while playing.
- PSN login borrows the official Remote Play Windows client's OAuth client id, like chiaki does, inside an
  embedded WebView (which could technically read what is typed). Fine for personal testing, not for a product.
- Screen recentering (△) uses yaw only and is not saved; at start the screen is in front of the LOCAL origin.
- The curved screen has been checked on the headset only up to "extension available"; its rendering is
  not verified yet.

## License

libchiaki / chiaki-ng is AGPL-3.0 (with an OpenSSL exception). This prototype links it, so it is AGPL-3.0 too.
Not endorsed by Sony; for personal/internal evaluation.

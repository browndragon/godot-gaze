# Platform Runtime Semantics Matrix

This document summarizes the runtime display geometry, windowing, pointer input, camera ingestion, and neural inference semantics across all six supported `godot-gaze` platforms.

---

## 1. Canonical Coordinate Unit: Godot Window Pixels (`win_px`)

Across every platform, `GazeDisplayServer` exposes display size, window client rect, and cursor coordinates in **Godot Window Pixels (`win_px`)** — defined as the exact 2D pixel coordinate space expected by Godot's `Window`, `root->get_final_transform()`, and canvas input events on that platform:

- **`win_px` = Hardware / Surface Backing Pixels** on **macOS**, **Windows** (Per-Monitor DPI-Aware v2), **Linux**, **Android**, and **iOS**.
- **`win_px` = CSS Logical Pixels** on **Web** (`devicePixelRatio`-independent DOM layout space).

Because `GazeDisplayServer::get_pixel_pitch_mm()` computes `size_mm / size_win_px` directly in millimeters per `win_px`, 3D camera-to-display ray projection and [`window_px_to_canvas()`](architecture.md#72-the-unified-coordinate-contract-godot-window-pixels-win_px) remain invariant across all platforms without ad-hoc scale multipliers in `src/godot/`.

---

## 2. Per-Platform Semantics

| Platform | `win_px` Unit | Physical Size (`mm`) Source | Client Window Rect Source | Cursor & Button Source | Camera Ingestion & Raw Buffer Format | ONNX Execution Provider | Key Platform Notes |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **macOS** | Retina / backing pixels (`points * backingScaleFactor`) | `CGDisplayScreenSize` per `CGDirectDisplayID` (with `0.20 mm/pt` fallback when EDID is absent) | Cocoa `[NSWindow contentRectForFrameRect:]` converted to global primary-top-left `win_px` via `cocoa_rect_to_desktop_px()` | `[NSEvent mouseLocation]` converted with the cursor monitor's `backingScaleFactor`; `[NSEvent pressedMouseButtons]` | `GodotCamera` (`CameraServer` / `AVFoundation`, `FEED_RGBA_IMAGE`) -> packed BGR8 | Static/shared ORT (`XNNPACK` + CPU) | Wait past initial `4x4` AVFoundation placeholder frames; global desktop coordinates preserve negative secondary-monitor origins. |
| **Windows** | Per-Monitor DPI-Aware v2 physical pixels (`scale_factor = effective_dpi / 96.0`) | `EnumDisplayMonitors` (primary first) + `GetDpiForMonitor(MDT_RAW_DPI)` (fallback: `CreateDCW` `HORZSIZE`/`VERTSIZE` -> `MDT_EFFECTIVE_DPI`) | Native `HWND` (`DisplayServer::WINDOW_HANDLE`) -> `GetClientRect` + `ClientToScreen` in physical `win_px` | `GetCursorPos` (physical desktop `win_px`); `GetAsyncKeyState` (`L/R/MBUTTON`) | Dedicated-thread `WMFCamera` (`MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING`, `MFVideoFormat_RGB24` [B,G,R], unpacked via `unpack_bgr24_strided()`) | Shared ORT (`XNNPACK` + CPU) | `DisplayServer.window_get_position()` includes DWM borders; native `HWND` client rect removes them. Handles both top-down (`stride > 0`) and bottom-up (`stride < 0`) padded DIB strides. |
| **Linux** | Surface pixels (`DisplayServerX11` / `DisplayServerWayland`) | `DisplayServer::screen_get_size` + `DisplayServer::screen_get_dpi()` (EDID via XRandR on X11 and `wl_output::geometry` on Wayland) | `DisplayServer::window_get_position()` + `window_get_size()` | `DisplayServer::mouse_get_position()` & `mouse_get_button_state()` | `GodotCamera` (`CameraServer` / V4L2) -> packed BGR8 | Shared ORT (`XNNPACK` + CPU) | Zero direct `libX11`/`libXrandr` linkage; identical path handles X11 and Wayland without X11 runtime dependencies on Wayland-only systems. |
| **Android** | Physical surface pixels (`DisplayMetrics`) | `AndroidRuntime` `Activity.getResources().getDisplayMetrics()` (`widthPixels`, `heightPixels`, exact `xdpi`, `ydpi`, `density`; fallback to `DisplayServerAndroid` if unavailable) | `DisplayServer::window_get_position()` + `window_get_size()` (supports split-screen & foldables) | Touchscreen only (`mouse_get_position()` invalid `{0, 0}`, button mask `0`) | `GodotCamera` (`Camera2`, YUV/NV12 or RGBA) -> packed BGR8 | Shared ORT (`NNAPI` + `XNNPACK` + CPU) | Uses `xdpi`/`ydpi` directly rather than Android's bucketed `densityDpi` to avoid 5–10% panel width error. |
| **iOS** | Oriented backing pixels (`bounds.size * screen.scale`) | iOS 15+ `UIWindowScene` (`keyWindow` / `screen` bounds * scale) + `UIDevice.userInterfaceIdiom` native PPI (`460` Super Retina iPhone, `326` 2x LCD iPhone, `264` iPad Retina) | `UIWindowScene.keyWindow` bounds scaled by `screen.scale` | Touchscreen only (`mouse_get_position()` invalid `{0, 0}`, button mask `0`) | `GodotCamera` (`AVFoundation`) -> packed BGR8 | Static ORT (`libonnxruntime.a`, `XNNPACK` + CPU) | All iOS display metrics and `window_rect` operate in backing pixels to match `DisplayServerIOS` and maintain consistent `mm / win_px` pitch. |
| **Web** | CSS logical pixels (`window.screen` & DOM layout) | CSS pixel dimensions mapped at standard `96 CSS DPI` reference (`~0.26458 mm/CSS px`), keeping `dpr` in `get_screen_scale()` | `window.gazeBridge.getCanvasScreenRect()` (`screenLeft/Top` + browser chrome offsets + `canvas.getBoundingClientRect()`) | Passive DOM pointer listeners (`window.__gaze_last_mouse_x/y/buttons`) | Dedicated Web Worker (`gaze_worker.js` + `gaze_worker_core.wasm`) reading `getUserMedia` / `MockVisionServer` RGBA -> BGR8 | Self-hosted `onnxruntime-web@1.31.1` (WASM SIMD / Threads EP) | Never multiply CSS coordinates by `devicePixelRatio`; `DisplayServerWeb` cannot query global button masks directly, so `gaze_bridge.js` supplies DOM state. |

---

## 3. Platform Verification Status (Phase 5.5b)

| Platform | Target / Runtime | Verified Coverage | Status & Notes |
| :--- | :--- | :--- | :--- |
| **macOS** | `arm64` host (`scons tests` + windowed suites) | Native C++ (`167/167` cases, `11,119/11,119` asserts), GUT (`25/25`), headless E2E, movies (`6/6`), benchmark goldenfile (`IDENTICAL`), and multi-monitor Retina windowed suites | **Verified** |
| **Web** | `wasm32` (`threads=no` & `threads=yes`) in headless Chrome | `./scripts/export_web_test.sh && scons tests/web` (`tests/web/sidecar` real 4-model ORT + CSS `lpix`, `tests/web/godot` `WebTest` E2E with `[DisplayRuntime] driver=web`) | **Verified** |
| **Android** | `arm64-v8a` on `Medium_Phone_API_36` AVD | `scons platform=android target=template_debug arch=arm64`, `./scripts/export_android_test.sh`, and `HEADLESS=true scons tests/android_managed` (`[DisplayRuntime] driver=Android` `2400x1080`, `145.14x65.31 mm`, `scale=2.625`, exact `xdpi`/`ydpi`, zero `GazeDisplayServerAndroid_RuntimeMissing`, full 4-model E2E) | **Verified** |
| **Linux** | `arm64` Ubuntu 24.04 Colima container + `Xvfb` | `./scripts/run_linux_container_tests.sh`: `scons tests/native` (`165/165` cases) and `LinuxTest` export under `xvfb-run` `1920x1080@96dpi` (`[DisplayRuntime] driver=X11`, full 4-model E2E) | **Verified** (`linux/x86_64` and live Wayland desktop session not run locally; queued for CI) |
| **iOS** | `arm64-simulator` (Xcode 16.2 / iOS 18.3 Simulator) | `./scripts/run_ios.sh --run` (`test_native.ios.simulator.arm64`: `165/165` cases, `11,099/11,099` asserts) and Godot `--export-debug "iOS"` `.xcodeproj` export with `.xcframework` packaging (`libgaze.ios.template_debug.xcframework` + `onnxruntime.xcframework`) | **Partial (Upstream Blocker)**: Full Godot iOS Simulator `.app` link (`xcodebuild -sdk iphonesimulator`) is blocked on Godot `4.8.rc1` because its `ios.zip` template ships an `x86_64`-only `libgodot.a` alongside an `arm64`-only `AccessKit.xcframework`; re-run `./scripts/export_ios_test.sh` once Godot ships matching simulator slices. |
| **Windows** | `x86_64` | Pure-C++ unit tests (`display_metrics_math` + `unpack_bgr24_strided` in `test_display_and_camera_backends.cpp`) + cross-compile checks | **Pending CI & Manual Hardware QA**: Automated Windows CI build + native tests queued for Phase 5.6; physical Windows PC QA required for live `WMFCamera`, Per-Monitor DPI, and `HWND` client rect. |

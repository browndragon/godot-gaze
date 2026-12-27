# godot-gaze Project Backlog & TODO

This document tracks the prioritized outstanding tasks, design decisions, and future roadmap items for `godot-gaze`.

---

## 1. Gaze Server & Input Subsystem Architecture [DONE]

- **Objective**: Provide an idiomatic `InputEventGaze` subsystem and centralized `GazeServer` singleton managing hardware lifecycles and spatial ray projections.
- **Architecture Components**:
  - **GazeServer**: Manages tracking refcounts, background thread pipelining, and 3D inverse kinematics mouse emulation.
  - **InputEventGaze**: Native Godot input event delivering 2D viewport coordinates, 3D head/gaze transforms, and eye openness.
  - **Smoother**: Manages temporal filtering (OneEuroFilter) to stabilize output coordinates.
- **Status**: Completed.

## 2. Unified Vision Debug Overlay (`debug_feed.tscn`) [DONE]

- **Objective**: Create a cross-platform HUD to render live webcam frames, face landmarks, and eye crops inside Godot.
- **Design**: Build a unified Godot Control scene (`debug_feed.tscn`).

## 3. Proper Display Calibration Resource & Scene Persistence [DONE]

- **Objective**: Persist and manage **Display Calibration** state (`GazeDeviceProfile`: physical screen size / pixel pitch, logical screen resolution, and bezel camera placement offset) via `GazeServer`. This is especially important for Web exports where physical display metrics cannot be reliably queried from the OS.
- **Design**:
  - Guide the user through physical display geometry setup (screen/window placement, credit-card/ruler DPI sizing, bezel mount offset) and produce a `GazeDeviceProfile` resource.
  - Persist and reload `GazeDeviceProfile` using standard Godot `ResourceSaver` and `ResourceLoader` `.tres` serialization at one canonical `user://` path configured by a single `ProjectSettings` key (retiring legacy `.cfg` paths).
  - Automatically load the saved `GazeDeviceProfile` into `GazeServer` on application launch when present (otherwise falling back to `GazeDeviceProfile::create_system_guess()`), and allow hot-swapping updated profiles via `GazeServer.set_device_profile(...)`.
- **Explicit Scope Boundaries**:
  - **Biomechanical Gaze Calibration Excluded**: Per [`docs/rejected_designs.md`](docs/rejected_designs.md) and repeated empirical evaluations (see [`docs/gaze_model_evaluation.md`](docs/gaze_model_evaluation.md)), multi-point corner gaze/OLS bias calibration (`BioCalibration`, `corner_gaze_step.gd`) is out of scope and should be retired -- webcam/model signal limits cannot be reliably corrected by per-user angular offsets.
  - **Camera FOV Geometry Wizard (Optional Future Backlog)**: Estimating camera HFOV physically may be explored later if needed, but is not currently required.

## 4. Native Dependency Isolation & OpenCV Removal [DONE]

- **Objective**: Remove all OpenCV dependencies and compile native binaries with lightweight ONNX Runtime libraries.
- **Benefits**: Reduced packaged footprint size by over 90 MB, eliminated external brew/SDK requirements, and ensured 100% build self-containment.

## 5. Standardize Gaze Model Format [DONE]

- **Objective**: Standardize both the Native and Web Gaze Estimation pipelines on the unified `.ort` model format.
- **Details**: Unified the pipelines to load `.ort` models under custom-optimized minimal ONNX Runtime configurations for both native desktop/mobile platforms and browser sidecars.

## 6. Model Search Paths and Configurable Options [DONE]

- **Objective**: Introduce a configurable `gaze/models/search_paths` Project Setting to allow developers to customize where the plugin searches for model weights (e.g. `res://models` or `res://addons/godot-gaze/models`).
- **Status**: Completed. Path resolution utility `resolve_model_path()` handles lookup order and resolves filenames sequentially.

## 7. CI/CD Cross-Platform Compilation, Testing & Release Pipeline [DONE]

- **Objective**: Keep one unified GitHub Actions workflow (`.github/workflows/build.yml`) triggered solely on `v*` tag pushes and `workflow_dispatch` (never PRs or regular branch pushes) to build `template_debug`/`template_release` binaries and gate release packaging on the local + platform test superset.
- **Status**: Completed. Automated release jobs run `scons tests`, portable `--rendering-driver opengl3` `scons tests/godot/windowed` (including `Xvfb` + `openbox` on Linux), `template_release tests/native`, `scons platform=web tests/web` (`threads=no`), and `scons tests/ios/native` across the release targets (plus Android `arm64` builds), gating `scripts/package_release.py` packaging.

## 8. Zero-Copy Native Capture & Sparse Lazy Sampling [DONE]

- **Objective**: Eliminate Godot `CameraServer` GPU readback stalls, full-frame color conversions, and eager full-frame rotation/preview copies while keeping the lightweight ADAS neural inference + iterative SQPnP pipeline fast on CPU across all 6 platforms.
- **Delivered Architecture**:
  - **Direct Native Buffer Leases (`RawFrameLease` / `RawFrameView`)**: Replaced `GodotCamera` completely across all 5 native platforms (`AVFCamera` `CVPixelBufferRef` on macOS/iOS, `NDKCamera` `AImageReader` `YUV_420_888` on Android, `WMFCamera` native `IMFSample` lock on Windows, `V4L2Camera` 4-buffer `MMAP` ring on Linux), and upgraded Web (`src/web/`) to `MediaStreamTrackProcessor` `VideoFrame` (`NV12`/`I420`) with transferable `RGBA8` fallback and reused WASM/JS tensor staging.
  - **Fused Sparse Affine Sampler (`src/core/raw_frame_sampler.cpp`)**: Samples only the oriented/unrolled pixels needed by YuNet, Landmark, and Eye models directly into `uint8`-quantized planar BGR NCHW float32 ONNX tensors (and derives `EyeState` `32x32` directly from the `60x60` eye tensors), with zero intermediate full-frame CPU buffers.
  - **Unified On-Demand Debug Path**: Collapsed preview/crop switches into refcounted `set_debug_outputs_requested(bool)` honoring `GazePipelineConfig::debug_preview_size` (`320x240` default) and `debug_image_throttle_interval`, emitting oriented previews in lockstep with solved landmarks.
- **Design Decision Reference**: See [`docs/rejected_designs.md`](docs/rejected_designs.md) Item 4 for the architectural proof explaining why zero-copy native capture + CPU sparse sampling beats moving the small mid-pipeline-SQPnP ADAS networks onto the GPU.

## X. Test Automation Backlog

- **Android Emulator Permission Automation**: Script UI Automator or use ADB (`pm grant`) to pre-grant camera permissions automatically during instrumentation runs.
- **C++ State Machine Unit Tests [DONE]**: Shared pure-C++ `Gaze::CameraPermissionStateMachine` (`src/core/camera_permission.hpp`) wired across Apple, Android, Windows, Linux, and Web backends, exposed via `GazeServer.get_camera_permission_status()` and `camera_permission_changed`, and covered by `doctest` (`tests/test_camera_permission.cpp`) and GUT tests.
- **Reshoot `tests/resources/eyes_anatomical_right_wink.jpg` Fixture**: Replace the current anatomical right wink photo with one where the open anatomical left eye is clearly wide open (the existing photo's left eye is semi-squinted around ~0.64 openness, leaving narrow signal-separation margin).

## X. Full multiplat strategy

See [`docs/platform_matrix.md`](docs/platform_matrix.md) for the per-platform runtime semantics and Phase 5.5b verification status across all six targets (`win_px` coordinate contract, physical `mm` sources, camera ingestion, and ONNX Execution Providers):

- **macOS (`src/macos/`)**: **Primary dev platform & hardware verified** (`scons tests` 7/7 suites + multi-monitor Retina windowed suites).
- **Web (`src/web/`)**: **Verified in headless Chrome** (Dedicated Web Worker running `GazePipelineCore` WASM + self-hosted `onnxruntime-web@1.31.1`; CSS `win_px` adapter; `scons tests/web`).
- **Android (`src/android/`)**: **Emulator verified (`arm64-v8a` API 36)** (`AndroidRuntime` `DisplayMetrics` `xdpi`/`ydpi` + `DisplayServerAndroid` delegation; `scons tests/android` passing).
- **iOS (`src/ios/`)**: **Native Simulator verified (`arm64-simulator`), full `.app` blocked upstream** (iOS 15+ `UIWindowScene` backing pixels; `test_native.ios.simulator.arm64` passing `165/165` + `.xcframework` `.xcodeproj` export; full simulator link blocked on Godot `4.8.rc1` `ios.zip` `x86_64`/`arm64` slice mismatch).
- **Linux (`src/linux/`)**: **Container `Xvfb` verified (`arm64`)** (`DisplayServerX11`/`DisplayServerWayland` EDID DPI + client `win_px`; Colima Ubuntu 24.04 `165/165` native + `LinuxTest` under `Xvfb` passing).
- **Windows (`src/windows/`)**: **Implemented & pure-C++ unit-tested** (`EnumDisplayMonitors` + `Shcore` Per-Monitor DPI + `HWND` client rect + async strided `WMFCamera`; CI `tests/native` automated in Phase 5.6, live Windows PC webcam verification remains a manual hardware QA gate).

## 9. Simplify Backend Directory Layouts [DONE / SUPERSEDED]

- **Objective**: Isolate platform-specific implementations cleanly without inline `#ifdef`/`#if` conditionals.
- **Status**: Completed via `tools/scons/sources.py` (Single Source of Truth for SCons source & include selection) pairing dedicated per-platform directories (`src/apple/`, `src/macos/`, `src/ios/`, `src/linux/`, `src/windows/`, `src/android/`, `src/web/`) with `tests/test_style.py` Rule 4 banning inline preprocessor conditionals across `src/` outside allowlisted macros.

## 10. Audience-Specific Documentation & Testing Roadmap

- **Objective**: Develop structured documentation and robust test suites specifically targeted at the two primary audiences of the project: GDScript game developers and native C++ engine/plugin contributors.
- **Tasks for GDScript Users**:
  - **GDScript API Reference & Guides**: Write comprehensive XML class reference pages integrated with Godot's built-in editor documentation. Provide tutorials on utilizing the `InputEventGaze` subsystem, `GazeServer` singleton, handling tracking events in `_unhandled_input(event)`, and customizing calibration resources.
  - **GDScript Integration Demo Project**: Build a small, clean template project demonstrating 3D viewport coordinate mapping, custom UI calibration overlays, and basic gaze-driven gameplay mechanics.
  - **GDScript Integration Tests**: Implement E2E and integration tests using Godot's GDScript test integration frameworks (like GUT - Godot Unit Test) to verify the behavior of `GazeServer`, calibration resources, and input events directly from scripts.
- **Tasks for C++ Contributors**:
  - **C++ Contribution & Compilation Guide**: Document the project build process, detailing platform dependencies, SCons compilation flags, GDExtension binding mechanisms, and cross-compilation setup.
  - **Native ML Pipeline Integration Guide**: Provide step-by-step instructions on updating or replacing neural models (`.ort` format) and writing platform-agnostic wraps/inference loops within `src/native/` (e.g. updating input/output shapes or sign conventions).
  - **Comprehensive Native Unit Testing**: Expand standard unit tests (using the pure C++ `doctest` suite) to cover state machines, calibration estimators, and projection math. Introduce mock interfaces for platform-dependent behaviors (e.g. mocking `OS` or browser/JS bridges).
- **Status**: Backlog. Priority roadmap items for community/ecosystem enablement.


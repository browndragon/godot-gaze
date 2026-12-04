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

## 3. Proper Display Calibration Resource & Scene Persistence

- **Objective**: Persist and manage **Display Calibration** state (`GazeDeviceProfile`: physical screen size / pixel pitch, logical screen resolution, and bezel camera placement offset) via `GazeServer`. This is especially important for Web exports where physical display metrics cannot be reliably queried from the OS.
- **Design**:
  - Guide the user through physical display geometry setup (screen/window placement, credit-card/ruler DPI sizing, bezel mount offset) and produce a `GazeDeviceProfile` resource.
  - Persist and reload `GazeDeviceProfile` using standard Godot `ResourceSaver` and `ResourceLoader` `.tres` serialization at one canonical `user://` path configured by a single `ProjectSettings` key (retiring legacy `.cfg` paths).
  - Automatically load the saved `GazeDeviceProfile` into `GazeServer` on application launch when present (otherwise falling back to `GazeDeviceProfile::create_system_guess()`), and allow hot-swapping updated profiles via `GazeServer.set_device_profile(...)`.
- **Explicit Scope Boundaries**:
  - **Biomechanical Gaze Calibration Excluded**: Per [`docs/rejected_designs.md`](docs/rejected_designs.md) and repeated empirical evaluations (see [`docs/gaze_model_evaluation.md`](docs/gaze_model_evaluation.md)), multi-point corner gaze/OLS bias calibration (`BioCalibration`, `corner_gaze_step.gd`) is out of scope and should be retired — webcam/model signal limits cannot be reliably corrected by per-user angular offsets.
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

## 7. CI/CD Cross-Platform Compilation Pipeline [DONE]

- **Objective**: Configure a GitHub Actions build workflow using runner matrices (macOS, Windows, Linux) to compile native GDExtension binaries for all platforms on target triggers and bundle them into export packages.
- **Status**: Completed. Workflow `.github/workflows/build.yml` compiles and bundles all binaries automatically.

## 8. Zero-Copy GPU Metal/DirectX/Vulkan Texture Pipeline [REVERTED/ABANDONED]

- **Objective**: Stream raw camera frames and eye crops entirely in VRAM without CPU-to-GPU memory roundtrips.
- **Platform Support Roadmap**:
  - **macOS**: Directly ingests Godot's `CameraTexture` `RID`, extracts the `id<MTLTexture>` pointer, performs resizing and eye warping via compute shaders on the GPU, and binds them to the ONNX Runtime session using native Metal texture bindings (`initWithMTLTexture`).
  - **Windows**: Partially completed (Direct3D12/DirectML bindings exist). A future roadmap item will complete the integration of Direct3D texture extraction and DirectML bindings to match the macOS zero-copy efficiency.
  - **Mobile/Linux/Android/iOS**: Direct GPU bindings are currently unimplemented (Roadmap / future iterations).
- **CPU Fallback Path**: Fully supported. If a platform or device does not yet support zero-copy GPU texture binding, the pipeline automatically falls back to CPU-based warping and CPU-based ONNX Runtime inference.
- **Project Settings**:
  - Developers can force the pipeline to use the CPU path by checking the project setting `gaze/config/force_cpu`.
- **Renderer Compatibility**:
  - **Forward+ / Mobile**: Compute shaders and native texture handles are supported. The GPU zero-copy path executes successfully if supported by the OS and graphics driver.
  - **Compatibility (OpenGL / WebGL)**: Compute shaders are not supported in Godot's Compatibility renderer. The plugin automatically and gracefully falls back to the CPU pipeline.
- **Status:** abandoned. We couldn't get pure-GPU eyecrops working, so GPU<->CPU<->GPU round trips on every frame to get face detect->eyecrop->gaze detect was too messy for too little benefit. Dropped for now until we have a design that can actually achieve and lock in the gains a pure GPU solution promises without thread stalls.

## X. Test Automation Backlog

- **Android Emulator Permission Automation**: Script UI Automator or use ADB (`pm grant`) to pre-grant camera permissions automatically during instrumentation runs.
- **C++ State Machine Unit Tests**: Unit test permission states and callback triggers using a mock `OS` and `JavaScriptBridge` interface wrapper layer in C++.

## X. Full multiplat strategy

See [`docs/platform_matrix.md`](docs/platform_matrix.md) for the per-platform runtime semantics across all six targets (`win_px` coordinate contract, physical `mm` sources, camera ingestion, and ONNX Execution Providers). Follow-up emulator/container/hardware verification (`5.5b` in `eyecandy/TODO.md`) tracks live execution on targets beyond macOS & Chrome Web:

- **macOS (`src/macos/`)**: **Primary dev platform & hardware verified** (multi-monitor global desktop origins & per-monitor `backingScaleFactor` fixed in Subphase 5.5).
- **Web (`src/web/`)**: **Subphase 5.4/5.5 parity verified** (Dedicated Web Worker running `GazePipelineCore` WASM + self-hosted `onnxruntime-web@1.31.1`; CSS `win_px` adapter; `scons tests/web` passing in headless Chrome).
- **Android (`src/android/`)**: **Subphase 5.5 implemented & NDK-compiled** (`AndroidRuntime` `DisplayMetrics` `xdpi`/`ydpi` + `DisplayServerAndroid` delegation; emulator E2E `tests/android_managed` tracked in follow-up `5.5b`).
- **iOS (`src/ios/`)**: **Subphase 5.5 modernized** (iOS 15+ `UIWindowScene` backing pixels matching `DisplayServerIOS`; local Xcode Simulator build & verification tracked in follow-up `5.5b`).
- **Linux (`src/linux/`)**: **Subphase 5.5 implemented & compiled** (`DisplayServerX11`/`DisplayServerWayland` EDID DPI + client `win_px`; Colima Linux container & desktop check tracked in follow-up `5.5b`).
- **Windows (`src/windows/`)**: **Subphase 5.5 implemented & unit-tested** (`EnumDisplayMonitors` + `Shcore` Per-Monitor DPI + `HWND` client rect + async strided `WMFCamera`; live Windows PC webcam verification tracked in follow-up `5.5b`).

## 9. Simplify Backend Directory Layouts

- **Objective**: Consolidate target-specific platform backends (e.g. moving target-specific backends out of custom sub-folders and putting them directly in the native source folder with platform suffixes, e.g. `*.windows.cpp`, `*.macos.cpp`).
- **Status**: Backlog. Tracked for future platform organization refactors.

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


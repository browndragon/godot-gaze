# Contributing to godot-gaze

Thank you for your interest in the Godot Gaze & Expression Tracking GDExtension plugin!
Please adhere to the following guidelines to maintain library quality, testability, and clean code separation.

---

# Project Layout & Rules

## 1. Directory Layout & Architecture Layers

The codebase is organized as a strictly layered architecture to ensure complete testability, layer purity, and platform separation. For the complete specification, component topologies, and concurrency model, see [System Architecture & Technical Specification](docs/architecture.md).

- `src/core/`: Zero-dependency, pure C++ structures, math, filters, strided frame unpacking, display coordinate math, and projection algorithms. **Must not depend on `godot-cpp` or ONNX Runtime.**
- `src/native/`: Platform-independent ML inference pipelines utilizing ONNX Runtime (CPU/XNNPACK) and shared OS abstractions.
- `src/macos/`, `src/ios/`: Apple CoreGraphics/Cocoa (`gaze_display_macos.mm`), UIKit `UIWindowScene` (`gaze_display_ios.mm`), and per-target `gaze_display_server_{macos,ios}.cpp` adapters + CoreML/Apple helpers.
- `src/windows/`: Windows-specific Per-Monitor DPI display metrics (`gaze_display_windows.cpp`, `gaze_display_server_windows.cpp`) and dedicated-thread `WMFCamera` (`wmf_camera.{hpp,cpp}`).
- `src/linux/`: Linux `GazeDisplayServer` split adapter (`gaze_display_server_linux.cpp`, delegating to X11/Wayland `DisplayServer`).
- `src/android/`: Android `GazeDisplayServer` split adapter (`gaze_display_server_android.cpp`, querying `AndroidRuntime` `DisplayMetrics`) and NNAPI setup (`platform_ort.android.cpp`).
- `src/web/`: Browser Emscripten DOM/pointer display adapter (`gaze_display_server_web.cpp`), `gaze_bridge.js`, and Web Worker (`gaze_worker.js`, `gaze_worker_core.cpp`).
- `src/godot/`: GDExtension bindings, input events (`InputEventGaze`), servers (`GazeServer`, `VisionServer`), and lifecycle orchestrations.
- `project/`: The Godot project containing the editor addon (`addons/godot-gaze/`).
- `tests/`: Standalone C++ and Python unit tests, regression benchmarks, and Godot headless/windowed integration tests.
- `docs/`: Technical specifications, architecture docs, and calibration/mathematical model guides.
- `thirdparty/`: External vendored packages (e.g. `doctest`, `one_euro_filter`, `godot-cpp`).

---

## 2. Coding Style & Safety Standards

To maintain a clean and safe C++ codebase, we enforce the following rules:
- **No Mutable Reference Parameters for Output**: Output parameters must be passed as pointers (e.g., `T*`) rather than mutable references (e.g., `T&`). Read-only inputs should be passed as const references (e.g., `const T&`).
- **Memory Safety**: Prefer smart pointers (`std::unique_ptr`, `std::shared_ptr`) over raw resource allocations.
- **Layer Isolation**: Ensure that core classes (`src/core/`) never reference GDExtension or ONNX headers directly.

---

## 3. Test-Driven Development (TDD) Practice

Any modifications or additions to the mathematical projection formulas, calibration logic, or smoothing filters must be written in `src/core/` and validated using the unit test suite.

Our testing strategy follows these core principles:
1. **Test-First Diagnostics**: When diagnosing an issue, first duplicate the issue with a failing test before writing any solution. If the issue cannot be reproduced with a test, reconsider your theory of action.
2. **Test Real Code**: Tests should invoke the actual production code under test, rather than mocking or duplicating the production environment.
3. **Justify Baseline Updates**: When updating the regression test benchmark report, you must provide a detailed justification in your commit message explaining why the changes are mathematically correct and overall beneficial.

---

## 4. Structured Logging Standards

To maintain ease of diagnostics across different platforms (especially on mobile and headless servers), we enforce key-value structured console output.

- Do **not** use `printf`, `std::cout`, or raw Godot prints inside core code.
- Use the macros defined in `src/core/log.hpp`:

  ```cpp
  #include "log.hpp"

  // Format: LOG_INFO("event_name", "key1", val1, "key2", val2)
  Gaze::log_info("CalibrationTriggered", "type", "3D", "target_x", 960, "target_y", 540);
  Gaze::log_error("ModelLoadFailed", "path", model_path, "error_code", -3);
  ```

---

# Developer Workflow

## 1. Development Environment Setup

This project uses `asdf` to manage local compiler toolchains, Python, and SCons.

### Prerequisites (macOS Host)

1. Install **asdf** package manager:
   ```bash
   brew install asdf
   ```
2. Install tools defined in `.tool-versions`:
   ```bash
   asdf install python
   asdf install scons
   asdf install emsdk
   ```
3. Install **Node.js** and **npm** (required for Web testing):
   ```bash
   brew install node
   ```
4. Install **Doxygen** (required for API documentation generation):
   ```bash
   brew install doxygen
   ```

---

## 2. Compiling the GDExtension Binary

SCons (`SConstruct` + `tools/scons/*.py`) compiles the GDExtension libraries for all supported targets (`template_debug` and `template_release`; Godot's editor uses `template_debug`):

```bash
# Compile for macOS
scons platform=macos target=template_debug
scons platform=macos target=template_release

# Compile for Windows
scons platform=windows target=template_debug

# Compile for Linux
scons platform=linux target=template_debug

# Compile for WebAssembly
scons platform=web target=template_debug

# Compile for Android (ARM64; SDK/NDK auto-discovered)
scons platform=android target=template_debug arch=arm64

# Compile for iOS (Simulator Export Template -> XCFramework)
scons platform=ios target=template_debug ios_simulator=yes arch=arm64
```

*Note: On macOS, SCons automatically performs ad-hoc codesigning (`codesign -s - --force`) on compiled libraries and test binaries.*

### Local Project Symlinking (Zero-Copy Development)
If you want to test and run your compiled binary changes directly inside another Godot game project:
1. Create a symbolic link inside your target game project's `addons/` directory pointing back to the repository's `project/addons/godot-gaze` folder:
   ```bash
   ln -s /path/to/godot-gaze/project/addons/godot-gaze /path/to/your-target-project/addons/godot-gaze
   ```
2. When you run SCons, any newly compiled `.dylib`/`.dll`/`.so`/`.wasm` file will be generated in `project/addons/godot-gaze/bin/` and instantly loaded by your target project without requiring manual file copy steps.

---

## 3. Running Automated Tests via SCons

All host and cross-platform tests are integrated into SCons under a single canonical hierarchy (`scons tests/...`), backed by modular Python runners in `tools/testing/` and isolated per-variant `.dblite` files under `build/sconsign/`:

```bash
# Run the default local suite (fast, headless, non-focus-stealing: python + style + native + benchmark + movies + headless + overlay + GUT)
scons tests

# Run specific host suites:
scons tests/native           # Native C++ doctest unit tests
scons tests/style            # Static architectural/coordinate-space rules (incl. platform isolation)
scons tests/python           # Pytest unit tests
scons tests/godot/headless   # Headless GDScript integration tests
scons tests/godot/gut        # GUT unit test suite
scons tests/godot/overlay    # DebugCamFeed overlay robustness & leak tests
scons tests/godot/movies     # Recorded trajectory regression tests
scons tests/benchmark        # Accuracy benchmark vs. golden baseline
scons tests/godot/windowed   # Portable windowed GPU/coordinate GDScript tests (--rendering-driver opengl3, serialized)
scons tests/godot/hardware   # Opt-in physical webcam tests (camera_exit, scene_exit; excluded from tests & tests/all)

# Run cross-platform suites (each auto-builds its target binary, stages fixtures, exports, and executes):
scons tests/web              # tests/web/sidecar (4-model Worker) + tests/web/godot (WebTest Chrome E2E)
scons tests/android          # tests/android/godot (arm64 build + APK export + headless AVD E2E)
scons tests/ios              # tests/ios/native (iOS Simulator doctest) + tests/ios/export (.xcodeproj)
                             # (tests/ios/godot is opt-in until Godot 4.8 ships matching simulator slices)
scons tests/linux            # tests/linux/native + tests/linux/godot (Docker + Xvfb + openbox on non-Linux hosts)

# Aggregate suites:
scons tests/cross            # All cross-platform suites supported on the host OS
scons tests/all              # Full local release gate (tests + tests/godot/windowed + tests/cross)
```

- Keep all platform-specific native code in dedicated per-platform directories wired via `tools/scons/sources.py` (`src/apple/`, `src/macos/`, `src/ios/`, `src/linux/`, `src/windows/`, `src/android/`, `src/web/`) rather than inline `#ifdef`/`#if` switches; `tests/test_style.py` Rule 4 enforces zero inline preprocessor conditionals across `src/` outside the narrow allowlist.
- When adding a new platform test suite, add a runner module under `tools/testing/<platform>.py` using `tools/testing/common.py` (`stage_test_resources`, `run_scons_subbuild`, `export_godot_preset`, `assert_e2e_log`) and register `tests/<platform>/*` aliases in `tests/SConscript` rather than adding standalone shell scripts in `scripts/`.
- Running any test target redirects its output to `build/tests/logs/tests.<target>.log` and mirrors it to the terminal.
- Benchmark reports comparing execution to checked-in baselines are written to `build/tests/artifacts/gaze_benchmark_report.md`.
- SCons fails the build if error tolerances shift beyond established limits.

---

## 4. API Documentation

To generate and view the API documentation locally:

```bash
./scripts/generate_docs.sh
```

The documentation will be generated in `docs/doxygen/html/index.html`.

---

## 5. Release Guidelines & GitHub Workflows

Releases are automated via GitHub Actions on release tags only to keep workflow spend focused on release verification.

### Triggering a Pre-compiled Release
- **Tag-based Release (Production)**: When you push a git tag starting with `v` (e.g. `v1.0.0`), `.github/workflows/build.yml` runs automatically.
- **Workflow Dispatch (Manual)**: You can also trigger `.github/workflows/build.yml` manually from the **Actions** tab of the GitHub repository.

### Release Artifact Packaging
On `v*` tag pushes and `workflow_dispatch` only (never on PRs or regular branch pushes), `.github/workflows/build.yml` compiles `template_debug` and `template_release` binaries and runs the local + platform test superset across macOS (`tests`, `tests/godot/windowed`, `template_release tests/native`), Linux `x86_64`/`arm64` (`tests`, `Xvfb` + `openbox` `tests/godot/windowed`, `template_release tests/native`), Windows (`tests`, `tests/godot/windowed`, `template_release tests/native`), Web (`wasm32` `threads=no` + `tests/web`), iOS (dual-slice `.xcframework`s + `tests/ios/native`), and Android (`arm64`). Users who need optional variants such as `platform=android arch=x86_64` or `platform=web threads=yes` can still compile them locally via SCons. Passing all platform jobs gates the `package` job, which downloads and prunes the 4 canonical `.ort` models, validates everything with `scripts/package_release.py`, and publishes per-platform zips (`godot-gaze-<platform>.zip`) plus `godot-gaze-all.zip`.

To update or swap neural models locally cleanly, edit `scripts/download_models.sh` / `scripts/convert_model.py` and re-run `./scripts/download_models.sh` so only the canonical `.ort` models and `required_operators.config` remain in `project/addons/godot-gaze/models/`.

# System Architecture & Technical Specification

**Project:** `godot-gaze`  
**Integration:** Godot 4 GDExtension Plugin  

---

## 1. Architectural Topology

`godot-gaze` is engineered as a strictly layered 3D gaze-tracking and facial analysis engine. It decouples high-level engine nodes from numerical algorithms, hardware ingestion, and ONNX Runtime neural inference backends.

```mermaid
flowchart TD
    subgraph L4["Layer 4: Godot High-Level Frontends (InputEvent & UI)"]
        IE["InputEventGaze / InputEventGazeMissing<br/>(Native Input Dispatch)"]
        HUD["Debug HUD / Overlay<br/>(debug_cam_feed.tscn)"]
        DP["GazeDeviceProfile<br/>(Screen Geometry & Mount Offsets)"]
        FA["FillAccumulator<br/>(Inertial 2nd-Order Dwell Engine)"]
    end

    subgraph L3["Layer 3: Godot GDExtension Servers & Platform Backends"]
        GS["GazeServer Singleton<br/>(Coordinates GazeTrackingState, GazePipelineRunner, GazePointerController)"]
        VS["VisionServer Singleton<br/>(Frame Ingestion & Textures)"]
        GDS["GazeDisplayServer<br/>(Window Pixel (win_px) Platform Abstraction)"]
        MGE["MouseGazeEmulation<br/>(Pointer Stillness Arbitration)"]
        JS["Web Worker Bridge<br/>(WebBindingState / gaze_bridge.js)"]
        WIN["Windows Backend<br/>(Per-Monitor DPI Display & Async WMFCamera)"]
    end

    subgraph L2["Layer 2: Native ML Inference & Pipeline"]
        GTP["GazeTrackingPipeline<br/>(Asynchronous Worker Loop)"]
        YN["ORTYuNetDetector<br/>(Face Detection & Bounding Box)"]
        LM["ORTLandmarkModel<br/>(ADAS 35-Point Landmark Regression)"]
        PNP["SQPnP / LM PnP Solvers<br/>(Non-Linear Head Pose Optimization)"]
        EM["ORTEyeStateModel<br/>(32x32 Open/Closed Classifier)"]
        GM["ORTGazeModel<br/>(ADAS-0002 Gaze Vector Regression)"]
    end

    subgraph L1["Layer 1: Core Math & Utilities (Zero-Dependency C++)"]
        PE["ProjectionEngine & ScreenProjector<br/>(Ray-Plane & Viewport Pixel Math)"]
        MD["MathDefs, GazeBasis3D, Rodrigues, Warper<br/>(POD Math & Image Geometry)"]
        PL["Pool & AtomicMailbox<br/>(Lock-Free Inter-Thread Queues)"]
        GFD["GazeFrameData POD<br/>(Double-Buffered Frame Payloads)"]
        MSA["MouseStillnessArbitrator<br/>(Anchor Bubble Motion Thresholding)"]
    end

    IE --> GS & VS
    GS --> GTP & GDS & MGE
    MGE --> MSA
    GTP --> YN & LM & PNP & EM & GM
    GTP --> GFD & PL
    GS --> PE & MD
```

---

## 2. Layer Isolation & Purity Rules

1. **Layer 1 (Core - `src/core/`):**
   - Must remain **100% zero-dependency pure C++17/20 standard library**.
   - No inclusion of `<godot_cpp/...>` headers, no Godot RIDs, no ONNX Runtime headers, and no platform-specific OS APIs.
   - Responsible for pure geometric math, screen projections, numerical solvers, and thread-safe data containers (`AtomicMailbox`, `Pool`).

2. **Layer 2 (Native ML - `src/native/`):**
   - Wraps ONNX Runtime (`onnxruntime_cxx_api.h`).
   - Implements multi-threaded inference pipelining (`GazeTrackingPipeline`).
   - Does not depend on Godot engine types or GDScript bindings.
   - For detailed neural model specifications, tensor formats, and provenances, see [Vision Models & Camera Ingestion Specification](vision_models.md).

3. **Layer 3 (Platforms & Servers - `src/godot/`, `src/macos/`, `src/windows/`, `src/linux/`, `src/android/`, `src/ios/`, `src/web/`):**
   - Implements Godot's server architecture (`GazeServer`, `VisionServer`, `GazeDisplayServer`) with `GazeServer` decomposed into focused collaborators (`GazeTrackingState`, `GazePipelineRunner`, `GazePointerController`) using non-recursive `std::mutex` guards and unlocked callbacks, and `GazeDisplayServer` selecting platform display overrides statically via per-platform `.cpp` linkage.
   - Manages platform camera feeds (Windows Media Foundation, Godot CameraFeed, Web `getUserMedia`).
   - Normalizes hardware capture frames to packed BGR8 working buffers (see [Vision Models & Camera Ingestion Specification](vision_models.md#1-camera-ingestion-architecture--color-formats)).

4. **Layer 4 (High-Level Nodes & Events - `src/godot/` & downstream scenes):**
   - `GazeTracker` declarative node and `GazeTracker.track_node()` lifecycle manager.
   - `InputEventGazeBase`, `InputEventGaze`, `InputEventGazeMissing`, and resources (`GazeDeviceProfile`, `GazePipelineConfig`).
   - Communicates with backends solely by managing `GazeTracker` lifecycle, querying `GazeServer`, or receiving input events.

---

## 3. Concurrency & Threading Model

```mermaid
sequenceDiagram
    autonumber
    participant MainThread as Godot Main Thread (GazeServer)
    participant RequestMailbox as AtomicMailbox<GazeFrameData*>
    participant WorkerThread as GazeTrackingPipeline Worker Thread
    participant ResultsMailbox as AtomicMailbox<GazeFrameData*>

    Note over MainThread,WorkerThread: Frame Ingestion & Dispatch
    MainThread->>RequestMailbox: push_frame_request(frame_data)
    WorkerThread->>RequestMailbox: take(data) (Lock-Free)
    Note over WorkerThread: 1. Counter-rotate frame for Roll<br/>2. YuNet Face Detection<br/>3. ADAS 35-pt Landmark Regression<br/>4. Levenberg-Marquardt PnP Head Pose<br/>5. Dense 60x60 Eye Crops<br/>6. Eye Openness & Gaze Estimation
    WorkerThread->>ResultsMailbox: push_result(data) (Lock-Free)
    MainThread->>ResultsMailbox: pop_result(&out_res) (Every _process frame)
    MainThread->>MainThread: Update Spatial RIDs & Screen Projections
```

- **Lock-Free Pipeline Execution:** The background inference worker thread communicates with Godot exclusively via `AtomicMailbox<GazeFrameData*>`. The worker loop never acquires any `GazeServer` component mutex.
- **Component Mutex Safety:** `GazeTrackingState`, `GazePipelineRunner`, and `GazePointerController` each guard their internal state with a non-recursive `std::mutex`, never nest locks, and release all locks before dispatching Godot signals, `GazeEventFactory` calls, `Input::parse_input_event()`, `GazeDisplayServer::parse_mouse_*()`, or `ResourceLoader::load()`.

---

## 4. Hardware & Memory Model: Why CPU RAM is the Common Denominator

Our tracking pipeline is a multi-stage **hybrid pipeline**:
$$\text{Camera Frame} \xrightarrow{\text{CPU}} \text{YuNet CNN} \xrightarrow{\text{CPU Transform}} \text{ADAS LM CNN} \xrightarrow{\text{CPU PnP Solver}} \text{ADAS GazeNet CNN} \xrightarrow{\text{Screen Projection}}$$

### Why Zero-Copy GPU Roundtrips Were Rejected
- **Iterative Solvers on CPU:** Head pose estimation requires a non-linear Levenberg-Marquardt / SQPnP optimization solver over 35 $(X, Y)$ landmarks. This is an iterative CPU numerical algorithm.
- **Cross-Platform GDExtension Boundaries:** Passing GPU textures directly into neural execution providers (e.g. DirectML, Metal, WebGPU) without CPU readbacks requires compute shaders for intermediate bounding-box rotations and eye crops across macOS, Windows, Android, and WebAssembly.
- **Contiguous CPU Memory:** Pre-allocating contiguous BGR buffers (`GazeFrameData::camera_raw_bgr`, `GazeFrameData::rotated_frame_bgr`) provides zero-allocation steady-state performance at 60 FPS without GPU $\leftrightarrow$ CPU synchronization pipeline bubbles.

---

## 5. WebAssembly & JavaScript Boundary Architecture

For Godot Web exports (HTML5 / WebAssembly):

```mermaid
flowchart LR
    subgraph Worker["Dedicated Web Worker (gaze_worker.js)"]
        ORTW["Self-Hosted onnxruntime-web<br/>(WASM EP, 4 .ort Models)"]
        CoreW["gaze_worker_core.wasm<br/>(src/core/ GazePipelineCore + SQPnP)"]
    end

    subgraph BrowserJS["Browser Main Thread (gaze_bridge.js)"]
        Cam["getUserMedia / MockVisionServer<br/>RGBA Frames"]
    end

    subgraph GodotWASM["Godot C++ GDExtension (WebAssembly)"]
        Bridge["WebBindingState & GazePipelineRunner<br/>(EM_ASM Binary Transfer)"]
        Server["GazeServer & GazeTrackingState"]
    end

    Cam --> CoreW
    CoreW <--> ORTW
    CoreW -- "128-Float Packet + On-Demand Preview/Crops" --> Bridge --> Server
```

1. **Main-Thread Camera & DOM Bridge (`gaze_bridge.js`):**
   - Manages browser permissions, `navigator.mediaDevices.getUserMedia` capture (or receives `MockVisionServer` frames in `web_test` builds), screen-space CSS `win_px` canvas geometry (`getCanvasScreenRect()`), and passive DOM pointer listeners (`window.__gaze_last_mouse_*`).
   - Owns zero pipeline math and performs no `console.*` monkey-patching or DOM debug overlays (Godot's `debug_cam_feed.tscn` renders on-demand preview/eye-crop buffers inside the engine viewport).

2. **Dedicated Web Worker & Shared Pure-C++ Core (`gaze_worker.js` + `gaze_worker_core.wasm`):**
   - Loads all 4 `.ort` models from Godot's `ProjectSettings` (`gaze/models/*`) through self-hosted `onnxruntime-web@1.31.1` staged in `project/addons/godot-gaze/bin/web/ort/` (zero external CDN requests).
   - Executes 100% of pipeline logic (YuNet pre/post-processing, 35-pt ADAS landmark regression, SQPnP 3D head pose, eye openness, ADAS gaze estimation, and canonical unrolling) via `src/core/GazePipelineCore` compiled to standalone WASM, guaranteeing native/web mathematical parity.
   - Emits a compact 128-float typed-array packet (plus optional preview RGB and 60×60 eye-crop BGR buffers only when requested) copied into C++ via `EM_ASM` in `WebBindingState` and queued into `GazePipelineRunner`.

---

## 6. Input Subsystem & Event Architecture

`godot-gaze` models eye-gaze as first-class engine input events routed through Godot's standard input tree (`Input.parse_input_event()`), while providing seamless OS mouse emulation and 2nd-order inertial dwell mechanics.

```mermaid
flowchart TD
    GS["GazeServer Singleton"] -->|Constructs 60 FPS Frame Event| IEG["InputEventGaze / InputEventGazeMissing<br/>(inherits InputEventAction)"]
    IEG -->|Input.parse_input_event| INP["Godot Input Pipeline"]
    INP -->|Standard Dispatch| UN["Node._unhandled_input / _input"]
    INP -->|Dwell Control| FA["FillAccumulator (2nd-Order Inertial Dynamics)"]
    FA -->|fill_changed / filled| UI["UI Focus & Button Activation"]
    GS -->|emulate_mouse_from_gaze| MGE["MouseGazeEmulation & DisplayServer"]
```

### 6.1. First-Class Events: `InputEventGazeBase`, `InputEventGaze`, `InputEventGazeMissing`
- **Inheritance**: Subclasses `InputEventAction` (concrete in Godot's `ClassDB`), enabling registration and routing through `Input::get_singleton()->parse_input_event()`.
- **`InputEventGazeBase`**:
  - `window_id: int`, `frame_id: int`, `timestamp_usec: int`.
  - Continuous eye openness: `left_eye_openness: float`, `right_eye_openness: float` ($0.0$ closed to $1.0$ open).
  - `is_face_tracked() -> bool`: Virtual method returning `false` on `InputEventGazeBase` / `InputEventGazeMissing` and `true` on `InputEventGaze`.
  - `copy_from(other)`: Copies event base/derived fields into another `InputEventGazeBase` instance (used by custom `GazeEventFactory` subclasses).
- **`InputEventGaze`**:
  - Dispatched when face detection and gaze estimation succeed.
  - **Localized 2D Coordinates**:
    - `get_eye_gaze(local_to = null, clamping = CLAMPING_DEFAULT) -> Vector2`: Combined eye-gaze position in Godot Viewport Canvas coordinates (or in `local_to`'s local 2D space when a `CanvasItem` is passed). Defaults to `Vector2(NAN, NAN)` when unavailable/invalid; callers should check `pos.is_finite()`.
    - `get_nose_gaze(local_to = null, clamping = CLAMPING_DEFAULT) -> Vector2`: Head pose projection in Godot Viewport Canvas coordinates (or `local_to`'s local space). Defaults to `Vector2(NAN, NAN)` when unavailable/invalid.
    - Property `eye_gaze: Vector2`: Reads/writes raw canvas eye-gaze position using default clamping.
  - **3D Spatial Transforms**:
    - `head_transform: Transform3D`: 3D head pose origin and orientation in camera millimeters.
    - `eye_transform: Transform3D`: 3D gaze ray origin and orientation in camera millimeters.
  - **Clamping (`ClampingMode`)**:
    - `CLAMPING_FREE` (`0`), `CLAMPING_CLAMPED` (`1`), `CLAMPING_DEFAULT` (`2`, inherits `gaze/pointing/default_clamping`). Non-finite (`NAN`) coordinates remain non-finite regardless of clamping mode.
- **`InputEventGazeMissing`**:
  - Dispatched when face or eye tracking drops or the sensor is inactive.
  - Carries `reason: MissingReason` (`REASON_NO_FACE_DETECTED = 0`, `REASON_OCCLUDED = 1`, `REASON_OUT_OF_BOUNDS = 2`, `REASON_SENSOR_INACTIVE = 3`).

### 6.2. Pointer Arbitration & Mouse Emulation (`MouseGazeEmulation`)
`godot-gaze` integrates a native C++ mouse stillness arbitrator ([`MouseStillnessArbitrator`](../src/core/mouse_stillness_arbitrator.hpp)) and pointer emulator ([`MouseGazeEmulation`](../src/godot/mouse_gaze_emulation.hpp)):
- **Stillness Arbitration**: When physical mouse motion exceeds the anchor bubble threshold (`mouse_stillness_threshold_px`, default $3.0\text{ px}$), the physical mouse claims instant authority. When the mouse remains motionless within the anchor bubble for `mouse_stillness_duration_sec` (default $1.5\text{ s}$), gaze smoothly resumes control via an eased blend transition (`mouse_emulation_transition_sec`, default $0.3\text{ s}$).
- **Bi-Directional Emulation**:
  - `gaze/pointing/emulate_mouse_from_gaze = true`: Synthesizes OS mouse motion and click events into Godot's `DisplayServer`, driving standard engine UI controls directly.
  - `gaze/pointing/emulate_gaze_from_mouse = true`: In developer environments without webcams, synthesizes `InputEventGaze` from mouse movements to exercise downstream gaze pipelines.

### 6.3. Inertial Dwell Mechanics (`FillAccumulator`)
For hands-free eye-gaze selection without physical clicks, `FillAccumulator` provides a 2nd-order dynamical dwell state machine:
- **Kinematic Formulation**:
  $$\frac{dv}{dt} = \begin{cases} a_{\text{fill}} & \text{if gazing on target (charging, } \text{error} \le 0) \\ -a_{\text{drain}} \cdot \text{penalty} & \text{if off target (releasing, } \text{error} > 0) \end{cases}$$
  $$\text{penalty} = 1.0 + \frac{\text{error}}{\text{error\_doubling\_distance}}$$
  $$\frac{d(\text{fill})}{dt} = v, \quad v \in [-v_{\text{drain}} \cdot \text{penalty}, +v_{\text{fill}}], \quad \text{fill} \in [0.0, 1.0]$$
- **Micro-Saccade & Blink Momentum Tolerance**: Because velocity ramps with finite acceleration ($a \approx 32\text{ units/s}^2$), a brief $100\text{–}150\text{ ms}$ physiological blink or micro-saccade only begins decelerating positive velocity. The accumulator coasts forward or holds, preventing jarring resets or progress dumps during natural gaze flutter.
- **Fuzzy Boundary Matching (`error_doubling_distance`)**: For dwell UI controls, near-miss boundary tremors ($10\text{ px}$) incur negligible drain penalty ($\approx 1.1\times$), providing forgiving foveal tolerance. In contrast, an intentional saccade across the display ($300\text{ px}$) scales the drain penalty to $4\times$, purging momentum and draining in $<150\text{ ms}$ so the next target can be acquired immediately.
- **Signal Separation Invariant**: Enforces a strict domain separation bound ($\Delta \ge 0.50$ between empty and full states) preventing accidental activations.
- **Signals**: `fill_started`, `fill_changed(fill: float)`, `filled`, `emptied`.

---

## 7. GazeDisplayServer & Platform Windowing Abstraction

To ensure mathematically consistent projection geometry and seamless mouse-gaze emulation, `godot-gaze` introduces `GazeDisplayServer` as an authoritative platform windowing and pointer abstraction.

### 7.1. Architectural Rationale: Override Only Where Needed
Direct reliance on Godot's built-in `DisplayServer` across tracking and projection code is strictly prohibited in `godot-gaze` (enforced by `tests/test_style.py`). `GazeDisplayServer` centralizes all display geometry and pointer queries for four concrete reasons:
- **Physical panel dimensions in `mm`**: Godot's `DisplayServer` exposes integer DPI (`screen_get_dpi()`), not physical millimeters. On desktop/mobile OSes where exact physical glass measurements are exposed (`CGDisplayScreenSize` on macOS, `GetDpiForMonitor(MDT_RAW_DPI)` on Windows, `DisplayMetrics.xdpi/ydpi` on Android), `GazeDisplayServer` queries them directly.
- **Client-area canvas origin without OS borders/chrome**: `GazeDisplayServer` needs the exact top-left pixel of the drawable Godot canvas (excluding titlebars, Windows DWM borders/drop-shadows, and browser chrome) so 3D camera-to-screen rays align cleanly with canvas widgets.
- **Web pointer & button masks**: `DisplayServerWeb` cannot query global mouse button masks or CSS screen-space canvas bounds directly.
- **Headless mocking (`MockGazeDisplayServer`)**: Subclassing `GazeDisplayServer` provides deterministic CI fixtures without OS side effects.

Implementation uses a compile-time split-`.cpp` design: [`gaze_display_server.cpp`](../src/godot/gaze_display_server.cpp) provides shared methods and `default_*()` helpers backed by Godot's `DisplayServer`, while `SCons` links the single target platform file (`src/<platform>/gaze_display_server_<platform>.cpp`) defining the four `query_*` hooks with zero runtime vtable/indirection overhead and zero fake hardcoded resolutions.

### 7.2. The Unified Coordinate Contract: Godot Window Pixels (`win_px`)
Across the entire project, exactly **two** coordinate systems exist:
1. **Camera Millimeters (3D Physical)**: Physical metric coordinates centered at the tracking camera sensor ($+X$ right, $+Y$ up, $-Z$ forward in Godot camera convention).
2. **Godot Window Pixels (`win_px`, 2D)**: The authoritative 2D display, window, and pointer coordinate space matching Godot's `Window`, `root->get_final_transform()`, and mouse events on the active platform (native backing pixels on macOS/Windows/Linux/Android/iOS; CSS logical pixels on Web).

All spatial and pointer queries on `GazeDisplayServer` operate strictly in **`win_px`**:
* **`get_screen_size_pixels()`**: Display dimensions $(W_{\text{disp}}, H_{\text{disp}})_{\text{win\_px}}$.
* **`get_window_rect_pixels()`**: Drawable client-area rect $[x, y, w, h]_{\text{win\_px}}$ relative to desktop top-left origin.
* **`mouse_get_position()`**: OS cursor screen position $(x, y)_{\text{win\_px}}$ relative to desktop top-left origin.
* **`get_window_mouse_position()`**: OS cursor position relative to the application window client area in `win_px`.
* **`mouse_get_button_state()`**: Bitmask of pressed mouse buttons directly from the OS/`DisplayServer`.
* **`get_screen_scale()`**: HiDPI scale factor ($2.0$ on macOS Retina, $\text{effective DPI}/96$ on Windows, `devicePixelRatio` on Web).
* **`get_pixel_pitch_mm()`**: Physical millimeters per `win_px`: $(W_{\text{mm}} / W_{\text{win\_px}}, H_{\text{mm}} / H_{\text{win\_px}})$.
* **`window_px_to_canvas()`**: Authoritative viewport transformation converting window-local `win_px` directly to canonical 2D Viewport canvas coordinates (inverting `root->get_final_transform()`) without any scale multipliers.

### 7.3. Platform Runtime Semantics Matrix

See [Platform Runtime Semantics Matrix](platform_matrix.md) for the full six-platform breakdown of `win_px` definitions, physical millimeter sources, client window rect handling, camera ingestion formats, and ONNX Execution Providers.


# Rejected Designs & Anti-Patterns

This document records architectural decisions, technical theories, and design patterns that have been tested, rejected, or identified as anti-patterns in `godot-gaze`. Contributors must consider these Frequently Asserted Quibbles when evaluating features or diagnosing issues.

---

## 1. Frequently Asserted Quibbles & Technical Traps

1. **Mac Webcam Feed Mirroring Assumption**:
   * **False Assumption**: Assuming macOS webcam feeds are horizontally mirrored by default and adding manual GDScript or C++ flip logic.
   * **Fact**: Frame orientation is handled consistently upstream by Godot and AVFoundation. Adding manual flips breaks facial landmark alignment and gaze vector projection math.

2. **Custom Classifiers & Synthesized Heuristics**:
   * **False Assumption**: Inventing hardcoded heuristics, state machines, or synthesized dummy algorithms when an ML feature (like blink detection or iris tracking) is needed.
   * **Fact**: Inventing custom heuristics fails in practice. When a model or classifier is required, search upstream open-source alternatives (OpenCV, MediaPipe, OpenVINO, ONNX Model Zoo) for models supported by established literature.

3. **Attributing Head Pose Tracking Errors to Calibration**:
   * **False Assumption**: Claiming 3D head pose translation or rotation errors are caused by missing or uncalibrated screen/bio geometry.
   * **Fact**: Gaze projection vectors may relate to bio or screen calibration, but head pose tracking errors have never been caused by calibration. Head pose errors are always caused by logic bugs (misaligned spatial transformations, bad PnP solve inputs, invented landmark coordinates, or frame offset math).

4. **Zero-Copy GPU Neural Inference vs. Zero-Copy Native Capture**:
   * **Rejected Theory (Zero-Copy GPU Neural Inference)**: Streaming camera textures onto the GPU to run the lightweight ADAS neural models (`60x60` landmarks, `32x32` eye openness, `60x60` gaze) via Metal/DirectML/WebGPU Execution Providers.
   * **Proof & Quantitative Tradeoff**: Our pipeline runs a non-linear iterative CPU SQPnP head-pose solver on 35 `(x, y)` coordinates *between* the Landmark CNN and Gaze CNN (`gaze-estimation-adas-0002` requires `[yaw, pitch, roll]` in `head_pose_angles`). Because each batch-1 `60x60` / `32x32` model already executes in ~3-4 ms on CPU/XNNPACK (taking ~6 ms total per tracked frame without YuNet), GPU command encoding + synchronization + mid-pipeline CPU readback stalls cost as much or more than CPU execution. Moving neural inference onto the GPU only becomes net-positive if a future single-shot end-to-end model eliminates the mid-pipeline CPU PnP step and exceeds ~2-5 GFLOPs where GPU compute dominates dispatch overhead.
   * **Accepted Architecture (Zero-Copy Native Capture + Sparse Fused Sampling)**: The real bottleneck in the legacy CPU path was `GodotCamera`'s GPU texture readback stall (`CameraServer` / `RenderingServer::texture_2d_get()`), full-frame format conversion, and eager full-frame rotation/preview copies. Instead, all five native capture backends (`AVFCamera`, `WMFCamera`, `V4L2Camera`, `NDKCamera`) lease native OS camera buffers directly (`RawFrameLease` / `RawFrameView` in `NV12`, `I420`, `YUY2`, `BGRA8`, `BGR8`, `RGB8`), and Web transfers `VideoFrame` / `RGBA8` to the worker. A fused sparse affine sampler (`src/core/raw_frame_sampler.cpp`) converts colorspace, unrolls orientation/head roll, and writes `uint8`-quantized floats directly into ONNX input tensors (`3x60x60` = 10,800 pixels in `TRACKING`, ~1% of a 1080p frame) with zero intermediate full-frame CPU buffers.

5. **Ad-Hoc `* scale` / `/ scale` Compensation Around `window_px_to_canvas()`**:
   * **False Assumption**: Assuming `GazeDisplayServer` coordinates and Godot's `root->get_final_transform()` differ by `DisplayServer.screen_get_scale()`, and multiplying/dividing `win_pos` or `mouse_pos` by `scale` in `src/godot/` (or dividing OS backing pixels by `scale` on Windows/macOS/iOS).
   * **Fact**: Across all platforms, `GazeDisplayServer` operates strictly in **Godot Window Pixels (`win_px`)** — the exact 2D coordinate space expected by `root->get_final_transform()` and mouse events on that platform (backing pixels on macOS/Windows/Linux/Android/iOS; CSS px on Web). Every platform backend must emit `screen_size`, `window_rect`, and `mouse_pos` in `win_px`, keeping `pixel_pitch_mm = size_mm / size_win_px` consistent and keeping `window_px_to_canvas()` free of any scale multipliers. See [Platform Runtime Semantics Matrix](platform_matrix.md).

6. **CameraFeed Formats & ONNX Model Color Spaces**:
   * **False Assumption**: Assuming all camera feeds deliver ready `FORMAT_RGB8` directly, or that all deep learning models take RGB.
   * **Fact**: All four neural models in `godot-gaze` (YuNet, ADAS Landmarker, ADAS Gaze, and Eye Openness) require **BGR** input channel ordering. Rather than eagerly converting an entire 720p/1080p frame into a packed BGR8 buffer, `RawFrameView` preserves the camera's native pixel format (`NV12`, `I420`, `YUY2`, `BGRA8`, `RGBA8`, `BGR8`, `RGB8`, `R8`), color range (`FULL`, `VIDEO_BT601`, `VIDEO_BT709`), and signed scanline strides, and `sample_raw_to_bgr_tensor_f32()` performs inline YUV/RGB-to-BGR decode + bilinear sampling + `uint8` truncation directly into the planar BGR NCHW float32 tensor only for the sampled region. See [Vision Models & Camera Ingestion Specification](vision_models.md).

7. **Pure Top-Bezel Ray Anchoring for Gaze Models without Angular Gain**:
   * **False Assumption**: Modeling vertical screen projection strictly at the physical camera location ($Y = 0\text{ px}$, top bezel) in the absence of an angular pitch gain multiplier or personalized multi-point polynomial calibration.
   * **Fact**: Pre-trained appearance-based gaze estimation networks (such as OpenVINO ADAS-0002) predict subtle intra-socket eye vector deviations with compressed angular pitch ranges ($\approx \pm 5^\circ$ to $\pm 8^\circ$). When projected from the physical top bezel ($Y = 0$), a downward eye gaze of $-5^\circ$ at $500\text{ mm}$ eye relief only travels $43.7\text{ mm}$ ($\approx 218\text{ px}$), preventing the user from ever gazing below the screen midpoint ($Y = 540\text{ px}$). Centering the virtual optical axis at screen center ($Y = H/2$) provides symmetric vertical reach ($250\text{ px} \dots 830\text{ px}$) across typical viewing distances without requiring synthetic polynomial distortion.

8. **Dynamic Physical Hardware Resizing on Display Rotation**:
   * **False Assumption**: Swapping physical panel dimensions ($W_{\text{phys}} \leftrightarrow H_{\text{phys}}$) or assuming the mechanical camera mount position changes on device rotation.
   * **Fact**: Physical hardware panel dimensions ($W_{\text{phys}}, H_{\text{phys}}$) and camera mechanical mount position ($\mathbf{O}_{\text{mount}}$) remain fixed constants of the device chassis. Device orientation ($0^\circ, 90^\circ, 180^\circ, 270^\circ$) is strictly a software viewport orientation mapping ($R_{\text{display}}$) transforming physical display millimeter coordinates to viewport millimeter coordinates before pixel pitch scaling.

9. **Personalized Angle Kappa Calibration for Appearance-Based Webcam Tracking**:
   * **False Assumption**: Assuming user-specific optical-to-visual axis calibration (Angle Kappa $\boldsymbol{\kappa}$) is required and measurable to correct gaze projection errors on desktop monitors.
   * **Fact**: For typical users on desktop/laptop displays, anatomical Angle Kappa ($\approx 0.35^\circ\text{--}1.0^\circ$) is well below the angular noise floor of single-camera appearance-based neural networks ($\sigma \approx 1.5^\circ\text{--}2.0^\circ$). The observed large angular errors near screen edges ($-5^\circ$ on left, $+5^\circ$ on right) are not biological offsets, but **ocular eccentricity compression** of the appearance gaze model (trained on in-vehicle driver monitoring where gazes $> 10^\circ$ are accompanied by head turns). Attempting to calibrate Angle Kappa across the screen is an anti-pattern: it causes hypothesis thrashing because a single rigid rotation cannot reconcile symmetric opposite errors at the edges. Completely retired in favor of model-level wide-angle evaluation and head-space angular compensation. Additionally, all public APIs distinguishing "raw" vs "calibrated/cooked" gaze are retired.

---

## 2. Code Style & Integration Guidelines

1. **GDExtension Subclassing & Method Overrides**:
   * When overriding a virtual method in GDScript (e.g., `_process`), only invoke `super(...)` if that virtual method is explicitly defined in the C++ parent class.
   * Calling `super()` on a method NOT defined in the parent C++ class causes a GDScript runtime error. Inspect `src/godot/` C++ class bindings first.

2. **Explicit Coordinate Space Annotations**:
   * Methods transforming spatial coordinates (e.g., camera space, viewport space, inference space, screen space) must explicitly document and annotate coordinate systems at function parameter boundaries.

3. **GDExtension Signal Parameter Types**:
   * Signal signatures exposed from C++ to GDScript should use standard engine primitives (`Vector2`, `Transform2D`, `float`, `int`, `bool`) to avoid binding friction across script boundaries.

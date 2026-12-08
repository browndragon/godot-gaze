# Vision Models & Camera Ingestion Specification

This document details the hardware camera ingestion pipelines, neural network models, color spaces, tensor memory layouts, and coordinate transformations utilized in `godot-gaze`.

---

## 1. Camera Ingestion Architecture & Color Formats

Different OS and capture backends deliver video frames in varying native color spaces (`NV12`, `I420`, `YUY2`, `BGRA8`, `RGBA8`, `BGR8`, `RGB8`), ranges (`FULL`, `VIDEO_BT601`, `VIDEO_BT709`), and signed scanline strides. Instead of copying and converting entire camera frames up front, the ingestion layer wraps OS buffers in move-only `RawFrameLease` handles exposing a non-owning `RawFrameView`, and `src/core/raw_frame_sampler.cpp` performs fused sparse affine sampling directly into ONNX float32 input tensors.

```mermaid
flowchart TD
    subgraph OS["Zero-Copy OS / Web Capture Layer"]
        AVF["macOS / iOS AVFCamera<br/>(CVPixelBufferRef Lease: 420f/420v/32BGRA)"]
        WMF["Windows WMFCamera<br/>(IMFSample Lease: NV12/YUY2/RGB24)"]
        V4L2["Linux V4L2Camera<br/>(4-Slot MMAP Ring: NV12/YUYV/BGR24/RGB24)"]
        NDK["Android NDKCamera<br/>(AImageReader Lease: YUV_420_888)"]
        WEB["Web Worker<br/>(VideoFrame NV12/I420 or Transferable RGBA8)"]
    end

    subgraph SAMP["Fused Sparse Affine Sampler (src/core/raw_frame_sampler.cpp)"]
        LEASE["RawFrameLease / RawFrameView<br/>(Zero Full-Frame Conversion or Rotation)"]
        SPARSE["Fused Mount Roll + Unroll + Inline YUV/RGB->BGR + uint8 Quant"]
    end

    subgraph ONNX["ONNX Runtime (ORT) Model Tensors"]
        T_YN["YuNet Tensor (SEEKING only)<br/>[1, 3, 640, 640] NCHW"]
        T_LM["Landmark Tensor<br/>[1, 3, 60, 60] NCHW"]
        T_GM["Gaze Tensors (x2)<br/>[1, 3, 60, 60] NCHW"]
        T_EM["Eye State Tensors (x2)<br/>[1, 3, 32, 32] NCHW"]
    end

    subgraph DEBUG["On-Demand Debug Outputs (set_debug_outputs_requested(true))"]
        PREV_CAM["Oriented Camera Preview<br/>(RGB8 debug_preview_size, default 320x240)"]
        PREV_FACE["Face Crop Preview<br/>(GazeFrame 160x128 RGB8)"]
        PREV_EYE_L["Left Eye Crop Preview<br/>(GazeFrame 60x60 RGB8)"]
        PREV_EYE_R["Right Eye Crop Preview<br/>(GazeFrame 60x60 RGB8)"]
    end

    AVF & WMF & V4L2 & NDK & WEB --> LEASE --> SPARSE
    SPARSE --> T_YN & T_LM
    SPARSE --> T_GM --> T_EM
    LEASE -. "debug_outputs_requested" .-> PREV_CAM
    SPARSE -. "debug_outputs_requested" .-> PREV_FACE & PREV_EYE_L & PREV_EYE_R
```

### 1.1. Zero-Copy Lease & Preallocated Tensor Memory Model
Camera capture never allocates or duplicates full-resolution frames on the Godot main thread:
- **Short-Lived OS Leases (`RawFrameLease`)**: `VisionServer::grab_camera_frame_lease()` hands an RAII lease directly into `GazeFrameData::raw_frame`, the worker sparse-samples the required crop regions, and `GazeTrackingPipeline` resets the lease immediately when the frame finishes (~5 ms lifetime on `TRACKING`).
- **Preallocated Inference Buffers**: Tensor scratch buffers (`yunet_input_tensor`, `landmark_input_tensor`, `adas_left_eye_60_tensor`, `adas_right_eye_60_tensor`, `left_eye_32_tensor`, `right_eye_32_tensor`) are statically owned inside `GazePipelineCore` / `Pool<GazeFrameData>` with zero per-frame heap churn.
- **No Duplicate GPU Eye Sampling**: `EyeState` (`32x32`) downsamples directly from the already-sampled `60x60` planar BGR `float32` tensors (`downsample_nchw_60_to_eye_state_32`).

### 1.2. Platform-Specific Camera Ingestion Details

| Backend / OS | Raw Capture Format | Lease & Synchronization Mechanism | Sampling Action in `godot-gaze` |
| :--- | :--- | :--- | :--- |
| **macOS & iOS (`AVFCamera`)** | `420f` (`NV12` `FULL`), `420v` (`NV12` `VIDEO_BT601`), fallback `32BGRA` (`BGRA8`) | `AVCaptureVideoDataOutput` serial GCD queue; skips `<16x16` placeholders; locks `CVPixelBufferRef` read-only and unlocks + `CFRelease`s on `RawFrameLease::reset()`. | Sparse-sampled directly via `RawFrameSampler` (zero `CameraServer` GPU readback). |
| **Windows (`WMFCamera`)** | `MFVideoFormat_NV12`, `MFVideoFormat_YUY2`, fallback `MFVideoFormat_RGB24` | Dedicated MTA capture thread storing latest `IMFSample*`; locks via `IMF2DBuffer::Lock2D` (fallback `IMFMediaBuffer::Lock`) and balances `MFStartup`/`MFShutdown` per lease. | Inline YUV/signed-stride BGR decode on sampled pixels only (`+stride` or bottom-up `-stride`). |
| **Linux (`V4L2Camera`)** | `V4L2_PIX_FMT_NV12`, `YUYV`, `BGR24`, `RGB24` | Pure `<linux/videodev2.h>` 4-slot `V4L2_MEMORY_MMAP` ring with `poll()` + `VIDIOC_DQBUF`; `V4L2RingTracker` requeues slots via `VIDIOC_QBUF` on eviction and lease release. | Zero-copy mmap buffer read directly by `RawFrameSampler`. |
| **Android (`NDKCamera`)** | `AIMAGE_FORMAT_YUV_420_888` (`NV12` fast-path or `I420`/`NV21`) | `ACameraManager` + `AImageReader` (`maxImages = 4`); lease holds `AImage*` and `shared_ptr<AndroidReaderHolder>`, calling `AImage_delete` before `AImageReader_delete`. | `build_android_yuv420_view()` maps planar/semi-planar U/V strides directly. |
| **Web (`gaze_bridge.js` / Worker)** | WebCodecs `VideoFrame` (`NV12`/`I420`) with transferable `RGBA8` `ImageData` fallback | Worker copies `VideoFrame` planes into reusable WASM memory (`videoFrame.copyTo()` + `close()`) or transfers `ArrayBuffer` without cloning. | `gaze_worker_core.wasm` runs identical `GazePipelineCore` + `RawFrameSampler`. |

---

## 2. Model Catalog & Neural Preprocessing

All neural inference models in `godot-gaze` are executed via **ONNX Runtime (ORT)**—Microsoft's cross-platform machine learning engine—and consume **BGR** channels in **NCHW planar float format**:
* **N**: Batch size ($N=1$)
* **C**: Number of color channels ($C=3$, ordered Blue $\to$ Green $\to$ Red)
* **H**: Tensor height in pixels
* **W**: Tensor width in pixels

In planar NCHW layout, all Blue pixel floats are contiguous in memory, followed by all Green pixel floats, followed by all Red pixel floats (contrasting with interleaved/packed NHWC format $H \times W \times C$).

### 2.1. Model Specification Matrix

| Model Name | Model File | Provenance | Input Tensor Shape | Value Range & Normalization | Output Specification |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **YuNet Face Detector** | `face_detection_yunet_2023mar.ort` | OpenCV Zoo (`libfacedetection`) | `[1, 3, 640, 640]` NCHW | Raw floats $[0.0, 255.0]$ | Bounding boxes, confidence scores, 5 2D landmarks |
| **Facial Landmarker** | `facial-landmarks-35-adas-0002.ort` | Intel OpenVINO Model Zoo | `[1, 3, 60, 60]` NCHW | Raw floats $[0.0, 255.0]$ | 35 normalized 2D facial landmarks in $[0, 1]$ |
| **Gaze Estimation** | `gaze-estimation-adas-0002.ort` | Intel OpenVINO Model Zoo | `[1, 3, 60, 60]` (x2) + `[1, 3]` angles | Raw floats $[0.0, 255.0]$ | 3D Gaze vector $(v_x, v_y, v_z)$ in [Inference Camera Space](mathematical_model.md#11-inference-camera-space-opencv-standard) |
| **Eye Openness** | `open_closed_eye.ort` | Intel OpenVINO Model Zoo (`open-closed-eye-0001`) | `[1, 3, 32, 32]` (x2) NCHW | $\frac{\text{pixel} - 127.0}{255.0} \in [-0.5, +0.5]$ | 2-class Softmax probabilities `[closed, open]` in $[0.0, 1.0]$ |

---

## 3. Detailed Model Specifications

### 3.1. YuNet Face Detector (`ORTYuNetDetector`)
* **Lineage & Provenance**: Developed by Shiqi Yu (`libfacedetection`), upstreamed to OpenCV Model Zoo.
* **Network Architecture**: Multi-task anchor-based CNN with 8-, 16-, and 32-stride feature pyramids.
* **Preprocessing Pipeline**:
  1. Extracts a 1:1 square crop centered on the frame (`crop_size = min(width, height)`).
  2. Bilinearly resizes from `crop_size` to $640\times640$.
  3. Unrolls interleaved BGR8 into planar NCHW float tensor $[1, 3, 640, 640]$ without zero-centering or scaling.
* **Coordinate Mapping**:
  - Detected 5 landmarks (right eye, left eye, nose tip, right mouth corner, left mouth corner) are mapped back from $[0, 640]$ crop coordinates to 2D camera pixel space.
  - Computes initial face bounding boxes and coarse head roll estimates (see [Inference Camera Space](mathematical_model.md#11-inference-camera-space-opencv-standard)).

---

### 3.2. Intel ADAS 35-Point Facial Landmarker (`ORTLandmarkModel`)
* **Lineage & Provenance**: Intel OpenVINO Open Model Zoo (`facial-landmarks-35-adas-0002`).
* **Network Architecture**: Custom dense landmark regression CNN designed for automotive driver monitoring systems (ADAS).
* **Preprocessing Pipeline**:
  1. Crops face region using the expanded YuNet bounding box.
  2. Counter-rotates image by head roll angle $\phi_{\text{roll}}$ to present an upright face (see [Continuous Head Roll Un-Rotation Feedback Loop](mathematical_model.md#15-continuous-head-roll-un-rotation-feedback-loop)).
  3. Bilinearly resizes to $60\times60$.
  4. Unrolls interleaved BGR8 into planar NCHW float tensor $[1, 3, 60, 60]$ with pixel intensities $[0.0, 255.0]$.
* **Coordinate Mapping**:
  - Regresses 35 normalized 2D coordinates $(u_i, v_i) \in [0.0, 1.0]$ relative to the face crop.
  - Mapped back to 2D full-frame pixel space and fed alongside the [Canonical 35-Point Anthropometric 3D Face Model](mathematical_model.md#12-canonical-35-point-anthropometric-3d-face-model) into non-linear PnP solvers ([SQPnP and Levenberg-Marquardt](mathematical_model.md#14-head-pose-pnp-solvers-sqpnp--levenberg-marquardt)).

---

### 3.3. Intel ADAS Gaze Estimation (`ORTGazeModel`)
* **Lineage & Provenance**: Intel OpenVINO Open Model Zoo (`gaze-estimation-adas-0002`).
* **Network Architecture**: Multi-input CNN combining dense eye crops with head pose rotation angles.
* **Inputs**:
  - `left_eye_image`: $[1, 3, 60, 60]$ NCHW BGR float tensor (anatomical left eye, subject's left / image right).
  - `right_eye_image`: $[1, 3, 60, 60]$ NCHW BGR float tensor (anatomical right eye, subject's right / image left).
  - `head_pose_angles`: $[1, 3]$ float tensor containing `[yaw, pitch, roll]` Euler angles in **degrees** relative to the optical axis in [Inference Camera Space](mathematical_model.md#11-inference-camera-space-opencv-standard), computed from the PnP rotation matrix $R$.
* **Output**:
  - `gaze_vector/sink_port_0`: 3D unit direction vector $(v_x, v_y, v_z)$ in [Inference Camera Space](mathematical_model.md#11-inference-camera-space-opencv-standard) (+X right, +Y down, +Z forward).
* **Coordinate Transformations**:
  - Converted from Inference Camera Space to [Godot Camera Space](mathematical_model.md#13-godot-camera-space-standard-graphics-camera-space) by inverting Y and Z:
    $$\mathbf{v}_{\text{godot}} = (v_x, -v_y, -v_z)$$
  - Projected onto the [Physical Display Space](mathematical_model.md#16-physical-display-space-monitor-local-space) via 3D ray-plane intersection.

---

### 3.4. Open-Closed Eye Classifier (`ORTEyeStateModel`)
* **Lineage & Provenance**: Intel OpenVINO Model Zoo `open-closed-eye-0001` (`open_closed_eye.ort`, converted to ONNX opset 14 / ORT fixed optimization format).
* **Network Architecture**: Lightweight CNN classifier emitting 2-class Softmax probabilities (`[1, 2, 1, 1]` or `[1, 2]`: index `0` = Closed, index `1` = Open).
* **Preprocessing Pipeline**:
  1. Consumes the exact same $60\times60$ interleaved BGR8 eye crops extracted for the gaze model.
  2. Bilinearly downsamples from $60\times60$ to $32\times32$.
  3. Normalizes pixel values via zero-centering:
     $$x_{\text{norm}} = \frac{x_{\text{bgr}} - 127.0}{255.0} \in [-0.498, +0.502]$$
  4. Packs into planar NCHW float tensor $[1, 3, 32, 32]$ in BGR order.
* **Output**:
  - Extracts index `1` (`out_data[1]`, clamped to $[0.0, 1.0]$) as scalar openness probability $P(\text{open}) \in [0.0, 1.0]$.
  - `BlinkStateMachine` applies hysteresis (`open_threshold = 0.35`, `close_threshold = 0.25`) to track open/closed eye transitions, with calibration/validation tests enforcing clear signal separation ($\ge 0.70$ open, $\le 0.20$ closed).

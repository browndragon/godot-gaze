# Third-Party Notices

`godot-gaze` incorporates the following open-source libraries, bindings, and pre-trained models:

## Libraries & Headers

### 1. godot-cpp
- **License**: MIT License
- **Copyright**: Copyright (c) 2017-2026 Godot Engine contributors
- **Usage**: C++ GDExtension bindings for Godot 4 (`thirdparty/godot-cpp`).

### 2. ONNX Runtime
- **License**: MIT License
- **Copyright**: Copyright (c) Microsoft Corporation
- **Usage**: Native minimal ORT build (`thirdparty/onnxruntime`) and self-hosted `onnxruntime-web@1.31.1` WebAssembly inference runtime.

### 3. 1 Euro Filter (`one_euro_filter`)
- **License**: BSD 3-Clause License
- **Copyright**: Copyright (c) Nicolas Roussel
- **Usage**: Adaptive low-pass velocity filtering for pointer smoothing (`thirdparty/one_euro_filter`).

### 4. `stb_image.h`
- **License**: MIT License / Public Domain
- **Copyright**: Sean Barrett
- **Usage**: Image decoding for native test fixtures (`thirdparty/stb`).

### 5. doctest
- **License**: MIT License
- **Copyright**: Copyright (c) Viktor Kirilov
- **Usage**: C++ native unit test harness (`thirdparty/doctest`).

---

## Pre-Trained Neural Models

### 1. YuNet Face Detector (`face_detection_yunet_2023mar.ort`)
- **License**: MIT License
- **Copyright**: Copyright (c) 2021-2023 Shiqi Yu / OpenCV Zoo
- **Source**: OpenCV Model Zoo (`face_detection_yunet_2023mar`).

### 2. Intel OpenVINO ADAS 35-Point Facial Landmarks (`facial-landmarks-35-adas-0002.ort`)
- **License**: Apache License 2.0
- **Copyright**: Intel Corporation (OpenVINO Open Model Zoo 2023.0).

### 3. Intel OpenVINO ADAS Gaze Estimation (`gaze-estimation-adas-0002.ort`)
- **License**: Apache License 2.0
- **Copyright**: Intel Corporation (OpenVINO Open Model Zoo 2022.1).

### 4. Eye Openness Classifier (`open_closed_eye.ort`)
- **License**: MIT License (via OpenVINO Open Model Zoo public model `open-closed-eye-0001`).

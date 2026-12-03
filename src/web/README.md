/**
 * @dir src/web
 * @brief Web Platform Layer & Dedicated WASM Inference Worker
 *
 * When compiling for Web (`platform=web`), SCons omits native C++ ONNX Runtime sessions and delegates
 * browser camera capture, neural inference, and shared C++ math to a modular Web Worker pipeline:
 *
 * - `src/web/gaze_bridge.js`: Thin main-thread lifecycle, `getUserMedia` camera capture, CSS logical-pixel
 *   screen geometry (`getCanvasScreenRect()`), DOM pointer listeners, and typed-array marshaling.
 * - `src/web/gaze_worker.js`: Dedicated ES Module Web Worker running self-hosted `onnxruntime-web@1.31.1`
 *   (staged into gitignored `project/addons/godot-gaze/bin/web/ort/` via `scripts/setup_web_ort.sh`)
 *   against the 4 `.ort` models with zero external CDN requests.
 * - `src/web/gaze_worker_core.cpp`: Standalone Emscripten WASM wrapper (`gaze_worker_core.{mjs,wasm}` via
 *   `scons web/worker`) compiling the exact same pure-C++ `GazePipelineCore` (`src/core/`) and
 *   `model_codecs` as Native platforms (35-pt ADAS landmarks, SQPnP head pose, eye-state, ADAS gaze).
 * - `src/web/gaze_display_server_web.cpp`: Zero-Godot CSS logical-pixel (`lpix`) display/mouse queries.
 * - `src/godot/web_binding_state.{hpp,cpp}`: Godot-layer Emscripten `JavaScriptBridge` / `EM_ASM` bindings
 *   transferring the 128-float inference packet plus on-demand preview/eye-crop buffers into `GazePipelineRunner`.
 */

# Web Platform Layer

Provides the Emscripten CSS-`lpix` display backend, dedicated Web Worker WASM core (`gaze_worker_core.{mjs,wasm}`), and modular `gaze_bridge.js` / `gaze_worker.js` integration for full 4-model parity inside web browsers with zero CDN dependencies.

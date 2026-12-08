#include "web_binding_state.hpp"
#include "gaze_server.hpp"
#include "log.hpp"

#ifdef WEB_ENABLED
#include "../core/gaze_frame_data.hpp"
#include <emscripten.h>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/java_script_bridge.hpp>
#include <godot_cpp/core/class_db.hpp>

namespace godot {

void WebBindingState::_bind_methods() {
    ClassDB::bind_method(D_METHOD("feed_gaze_web_raw", "args"), &WebBindingState::feed_gaze_web_raw);
    ClassDB::bind_method(D_METHOD("on_sidecar_ready", "args"), &WebBindingState::on_sidecar_ready);
    ClassDB::bind_method(D_METHOD("on_permission_result", "args"), &WebBindingState::on_permission_result);
    ClassDB::bind_method(D_METHOD("on_worker_error", "args"), &WebBindingState::on_worker_error);
}

WebBindingState::~WebBindingState() {
    cleanup();
}

void WebBindingState::setup_callbacks() {
    if (callbacks_initialized) {
        return;
    }
    Engine *engine = Engine::get_singleton();
    if (!engine || !engine->has_singleton("JavaScriptBridge")) {
        return;
    }
    JavaScriptBridge *js = JavaScriptBridge::get_singleton();
    if (!js) {
        return;
    }

    permission_callback = js->create_callback(Callable(this, "on_permission_result"));
    feed_callback = js->create_callback(Callable(this, "feed_gaze_web_raw"));
    ready_callback = js->create_callback(Callable(this, "on_sidecar_ready"));
    error_callback = js->create_callback(Callable(this, "on_worker_error"));

    js->eval("window.godotGaze = window.godotGaze || {};");
    Ref<JavaScriptObject> window = js->get_interface("window");
    if (window.is_valid()) {
        Ref<JavaScriptObject> godotGaze = window->get("godotGaze");
        if (godotGaze.is_valid()) {
            godotGaze->set("on_permission", permission_callback);
            godotGaze->set("feed_gaze", feed_callback);
            godotGaze->set("on_ready", ready_callback);
            godotGaze->set("on_error", error_callback);
            callbacks_initialized = true;
        }
    }
}

bool WebBindingState::init_models(
    const std::vector<uint8_t> &yunet,
    const std::vector<uint8_t> &landmarks,
    const std::vector<uint8_t> &eye_state,
    const std::vector<uint8_t> &gaze
) {
    if (yunet.empty() || landmarks.empty() || eye_state.empty() || gaze.empty()) {
        Gaze::log_error("WebBindingState_InitModels_EmptyBuffer");
        return false;
    }

    EM_ASM(
        {
            const u8 = (typeof HEAPU8 !== "undefined") ? HEAPU8 : Module.HEAPU8;
            const yunetArr = new Uint8Array(u8.subarray($0 >>> 0, ($0 >>> 0) + ($1 | 0)));
            const lmArr = new Uint8Array(u8.subarray($2 >>> 0, ($2 >>> 0) + ($3 | 0)));
            const eyeArr = new Uint8Array(u8.subarray($4 >>> 0, ($4 >>> 0) + ($5 | 0)));
            const gazeArr = new Uint8Array(u8.subarray($6 >>> 0, ($6 >>> 0) + ($7 | 0)));

            if (window.gazeBridge && window.gazeBridge.initModels) {
                window.gazeBridge.initModels(yunetArr, lmArr, eyeArr, gazeArr).catch(function (err) {
                    if (window.godotGaze && window.godotGaze.on_error) {
                        window.godotGaze.on_error(err && err.message ? err.message : String(err));
                    }
                });
            } else {
                const pending = {};
                pending.yunet = yunetArr;
                pending.landmarks = lmArr;
                pending.eyeState = eyeArr;
                pending.gaze = gazeArr;
                window.__gaze_pending_models = pending;
                if (!document.querySelector('script[data-gaze-bridge="1"]')) {
                    const s = document.createElement("script");
                    s.src = "web/gaze_bridge.js";
                    s.dataset.gazeBridge = "1";
                    document.head.appendChild(s);
                }
            }
        },
        yunet.data(),
        static_cast<int>(yunet.size()),
        landmarks.data(),
        static_cast<int>(landmarks.size()),
        eye_state.data(),
        static_cast<int>(eye_state.size()),
        gaze.data(),
        static_cast<int>(gaze.size())
    );
    return true;
}

void WebBindingState::set_flags(
    double focal_length_px,
    double camera_roll_deg,
    bool auto_roll_enabled,
    float roll_hint_rad,
    bool debug_outputs_requested,
    int debug_preview_width,
    int debug_preview_height,
    int debug_image_throttle_interval
) {
    EM_ASM(
        {
            window.godotGaze = window.godotGaze || {};
            window.godotGaze.debugOutputsRequested = !!$4;
            if (window.gazeBridge && window.gazeBridge.setFlags) {
                window.gazeBridge.setFlags({
                    focalLengthPx: $0,
                    cameraRollDeg: $1,
                    autoRollEnabled: !!$2,
                    rollHintRad: $3,
                    debugOutputsRequested: !!$4,
                    debugPreviewWidth: ($5 | 0),
                    debugPreviewHeight: ($6 | 0),
                    debugImageThrottleInterval: ($7 | 0),
                });
            }
        },
        focal_length_px,
        camera_roll_deg,
        auto_roll_enabled ? 1 : 0,
        static_cast<double>(roll_hint_rad),
        debug_outputs_requested ? 1 : 0,
        debug_preview_width,
        debug_preview_height,
        debug_image_throttle_interval
    );
}

bool WebBindingState::submit_bgr_frame(const uint8_t *bgr, int width, int height, double timestamp_sec) {
    if (!bgr || width <= 0 || height <= 0) {
        return false;
    }

    const size_t pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    rgba_scratch.resize(pixel_count * 4);
    uint8_t *dst = rgba_scratch.data();
    for (size_t i = 0; i < pixel_count; ++i) {
        dst[i * 4 + 0] = bgr[i * 3 + 2]; // R
        dst[i * 4 + 1] = bgr[i * 3 + 1]; // G
        dst[i * 4 + 2] = bgr[i * 3 + 0]; // B
        dst[i * 4 + 3] = 255;            // A
    }

    const int accepted = EM_ASM_INT(
        {
            const b = window.gazeBridge;
            if (!b || !b.modelsReady || b.workerBusy || !b.submitFrame) {
                return 0;
            }
            const u8 = (typeof HEAPU8 !== "undefined") ? HEAPU8 : Module.HEAPU8;
            const len = ($1 | 0) * ($2 | 0) * 4;
            const rgbaView = u8.subarray($0 >>> 0, ($0 >>> 0) + len);
            b.submitFrame(rgbaView, $1 | 0, $2 | 0, $3).catch(function () {});
            return 1;
        },
        rgba_scratch.data(),
        width,
        height,
        timestamp_sec
    );
    return accepted != 0;
}

void WebBindingState::reset_worker() {
    EM_ASM({
        if (window.gazeBridge && window.gazeBridge.reset) {
            window.gazeBridge.reset();
        }
    });
}

bool WebBindingState::is_worker_ready() const {
    return EM_ASM_INT({
        return (window.gazeBridge && window.gazeBridge.modelsReady) ? 1 : 0;
    }) != 0;
}

bool WebBindingState::is_worker_busy() const {
    return EM_ASM_INT({
        return (window.gazeBridge && window.gazeBridge.workerBusy) ? 1 : 0;
    }) != 0;
}

bool WebBindingState::extract_latest_result(WebResultPayload &out_payload) {
    out_payload.has_packet = false;
    out_payload.preview_w = 0;
    out_payload.preview_h = 0;
    out_payload.preview_rgb.clear();
    out_payload.left_eye_bgr.clear();
    out_payload.right_eye_bgr.clear();

    int meta[6] = {0, 0, 0, 0, 0, 0}; // [has_pkt, prev_w, prev_h, prev_len, left_len, right_len]
    EM_ASM(
        {
            const i32 = (typeof HEAP32 !== "undefined") ? HEAP32 : Module.HEAP32;
            const m = ($0 >>> 2);
            const r = window.__gaze_latest_result;
            if (!r || !r.packet || r.packet.length < 128) {
                i32[m + 0] = 0;
                return;
            }
            i32[m + 0] = 1;
            i32[m + 1] = r.previewRgb ? (r.previewW | 0) : 0;
            i32[m + 2] = r.previewRgb ? (r.previewH | 0) : 0;
            i32[m + 3] = r.previewRgb ? (r.previewRgb.length | 0) : 0;
            i32[m + 4] = r.leftEyeBgr ? (r.leftEyeBgr.length | 0) : 0;
            i32[m + 5] = r.rightEyeBgr ? (r.rightEyeBgr.length | 0) : 0;
        },
        meta
    );

    if (meta[0] == 0) {
        return false;
    }

    out_payload.timestamp = EM_ASM_DOUBLE({
        const r = window.__gaze_latest_result;
        return (r && Number.isFinite(r.timestamp)) ? r.timestamp : 0.0;
    });

    const int prev_w = meta[1];
    const int prev_h = meta[2];
    const int prev_len = meta[3];
    const int left_len = meta[4];
    const int right_len = meta[5];

    if (prev_w > 0 && prev_h > 0 && prev_len >= prev_w * prev_h * 3) {
        out_payload.preview_w = prev_w;
        out_payload.preview_h = prev_h;
        out_payload.preview_rgb.resize(static_cast<size_t>(prev_w) * static_cast<size_t>(prev_h) * 3);
    }
    if (left_len >= static_cast<int>(Gaze::EYE_CROP_BYTES)) {
        out_payload.left_eye_bgr.resize(Gaze::EYE_CROP_BYTES);
    }
    if (right_len >= static_cast<int>(Gaze::EYE_CROP_BYTES)) {
        out_payload.right_eye_bgr.resize(Gaze::EYE_CROP_BYTES);
    }

    EM_ASM(
        {
            const f32 = (typeof HEAPF32 !== "undefined") ? HEAPF32 : Module.HEAPF32;
            const u8 = (typeof HEAPU8 !== "undefined") ? HEAPU8 : Module.HEAPU8;
            const r = window.__gaze_latest_result;
            if (!r || !r.packet) return;
            f32.set(r.packet.subarray(0, 128), ($0 >>> 2));
            if ($1 && r.previewRgb && ($2 | 0) > 0) {
                u8.set(r.previewRgb.subarray(0, ($2 | 0)), ($1 >>> 0));
            }
            if ($3 && r.leftEyeBgr && r.leftEyeBgr.length >= 10800) {
                u8.set(r.leftEyeBgr.subarray(0, 10800), ($3 >>> 0));
            }
            if ($4 && r.rightEyeBgr && r.rightEyeBgr.length >= 10800) {
                u8.set(r.rightEyeBgr.subarray(0, 10800), ($4 >>> 0));
            }
            delete window.__gaze_latest_result;
        },
        out_payload.packet,
        out_payload.preview_rgb.empty() ? nullptr : out_payload.preview_rgb.data(),
        static_cast<int>(out_payload.preview_rgb.size()),
        out_payload.left_eye_bgr.empty() ? nullptr : out_payload.left_eye_bgr.data(),
        out_payload.right_eye_bgr.empty() ? nullptr : out_payload.right_eye_bgr.data()
    );

    out_payload.has_packet = true;
    return true;
}

void WebBindingState::cleanup() {
    EM_ASM({
        if (window.gazeBridge) {
            if (window.gazeBridge.stopCamera) window.gazeBridge.stopCamera();
            if (window.gazeBridge.destroy) window.gazeBridge.destroy();
        }
        delete window.godotGaze;
        delete window.__gaze_latest_result;
        delete window.__gaze_pending_models;
        delete window.__gaze_pending_camera;
    });
    permission_callback.unref();
    feed_callback.unref();
    ready_callback.unref();
    error_callback.unref();
    callbacks_initialized = false;
}

void WebBindingState::feed_gaze_web_raw(const Array &args) {
    GazeServer *gs = GazeServer::get_singleton();
    if (gs) {
        gs->feed_gaze_web_raw(args);
    }
}

void WebBindingState::on_sidecar_ready(const Array &args) {
    Gaze::log_info("WebBindingState_WorkerReady");
}

void WebBindingState::on_permission_result(const Array &args) {
    bool granted = args.size() > 0 ? static_cast<bool>(args[0]) : false;
    Gaze::log_info("WebBindingState_PermissionResult", "granted", granted);
}

void WebBindingState::on_worker_error(const Array &args) {
    String msg = args.size() > 0 ? String(args[0]) : String("Unknown Web Worker error");
    Gaze::log_error("WebBindingState_WorkerError", "message", msg.utf8().get_data());
}

} // namespace godot
#endif

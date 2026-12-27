#include "web_binding_state.hpp"
#include "web_bridge_helpers.hpp"
#include "../core/gaze_frame_data.hpp"
#include "../core/log.hpp"
#include "../godot/vision_server.hpp"

#include <cstring>
#include <emscripten.h>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/java_script_bridge.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <utility>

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

void WebBindingState::set_result_handler(std::function<void(const WebResultPayload &)> handler) {
    result_handler = std::move(handler);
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
    ensure_web_bridge_script_injected();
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
    int debug_image_throttle_interval,
    float roll_hint_hysteresis_deg,
    float tracking_roi_lm_ratio_min,
    float tracking_roi_lm_ratio_max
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
                    rollHintHysteresisDeg: $8,
                    trackingRoiLmRatioMin: $9,
                    trackingRoiLmRatioMax: $10,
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
        debug_image_throttle_interval,
        static_cast<double>(roll_hint_hysteresis_deg),
        static_cast<double>(tracking_roi_lm_ratio_min),
        static_cast<double>(tracking_roi_lm_ratio_max)
    );
}

bool WebBindingState::submit_raw_frame(const Gaze::RawFrameView &view, double timestamp_sec) {
    if (!view.is_valid()) {
        return false;
    }

    const uint8_t *submit_ptr = nullptr;
    size_t submit_bytes = 0;
    int stride0 = view.strides[0];
    int stride1 = 0;
    int stride2 = 0;
    int plane1_off = 0;
    int plane2_off = 0;

    auto pack_tight_rows = [&](const uint8_t *plane, int32_t s, size_t row_bytes, int rows, size_t dst_off) {
        uint8_t *dst = raw_scratch.data() + dst_off;
        for (int y = 0; y < rows; ++y) {
            const uint8_t *src_row = plane + static_cast<ptrdiff_t>(y) * static_cast<ptrdiff_t>(s);
            std::memcpy(dst + static_cast<size_t>(y) * row_bytes, src_row, row_bytes);
        }
    };

    if (view.format == Gaze::PixelFormat::BGR8 || view.format == Gaze::PixelFormat::RGB8 ||
        view.format == Gaze::PixelFormat::BGRA8 || view.format == Gaze::PixelFormat::RGBA8 ||
        view.format == Gaze::PixelFormat::R8) {
        const size_t bpp = (view.format == Gaze::PixelFormat::BGRA8 || view.format == Gaze::PixelFormat::RGBA8)
            ? 4
            : (view.format == Gaze::PixelFormat::R8 ? 1 : 3);
        const size_t row_bytes = static_cast<size_t>(view.width) * bpp;
        submit_bytes = row_bytes * static_cast<size_t>(view.height);
        if (view.strides[0] == static_cast<int32_t>(row_bytes)) {
            submit_ptr = view.planes[0];
        } else {
            raw_scratch.resize(submit_bytes);
            pack_tight_rows(view.planes[0], view.strides[0], row_bytes, view.height, 0);
            submit_ptr = raw_scratch.data();
        }
        stride0 = static_cast<int>(row_bytes);
    } else if (view.format == Gaze::PixelFormat::NV12) {
        const int uv_w = (view.width + 1) / 2;
        const int uv_h = (view.height + 1) / 2;
        const size_t y_bytes = static_cast<size_t>(view.width) * static_cast<size_t>(view.height);
        const size_t uv_bytes = static_cast<size_t>(uv_w * 2) * static_cast<size_t>(uv_h);
        raw_scratch.resize(y_bytes + uv_bytes);
        pack_tight_rows(view.planes[0], view.strides[0], static_cast<size_t>(view.width), view.height, 0);
        pack_tight_rows(view.planes[1], view.strides[1], static_cast<size_t>(uv_w * 2), uv_h, y_bytes);
        submit_ptr = raw_scratch.data();
        submit_bytes = raw_scratch.size();
        stride0 = view.width;
        stride1 = uv_w * 2;
        plane1_off = static_cast<int>(y_bytes);
    } else {
        return false;
    }

    const int accepted = EM_ASM_INT(
        {
            const b = window.gazeBridge;
            if (!b || !b.modelsReady || b.workerBusy || !b.submitFrame) {
                return 0;
            }
            const u8 = (typeof HEAPU8 !== "undefined") ? HEAPU8 : Module.HEAPU8;
            const len = ($1 | 0);
            const rawView = u8.subarray($0 >>> 0, ($0 >>> 0) + len);
            b.submitFrame(rawView, $2 | 0, $3 | 0, $4, {
                pixelFormat: ($5 | 0),
                colorRange: ($6 | 0),
                stride0: ($7 | 0),
                stride1: ($8 | 0),
                stride2: ($9 | 0),
                plane1Offset: ($10 | 0),
                plane2Offset: ($11 | 0),
            }).catch(function () {});
            return 1;
        },
        submit_ptr,
        static_cast<int>(submit_bytes),
        view.width,
        view.height,
        timestamp_sec,
        static_cast<int>(view.format),
        static_cast<int>(view.color_range),
        stride0,
        stride1,
        stride2,
        plane1_off,
        plane2_off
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
    out_payload.left_eye_rgb.clear();
    out_payload.right_eye_rgb.clear();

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
            i32[m + 4] = r.leftEyeRgb ? (r.leftEyeRgb.length | 0) : 0;
            i32[m + 5] = r.rightEyeRgb ? (r.rightEyeRgb.length | 0) : 0;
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
        out_payload.left_eye_rgb.resize(Gaze::EYE_CROP_BYTES);
    }
    if (right_len >= static_cast<int>(Gaze::EYE_CROP_BYTES)) {
        out_payload.right_eye_rgb.resize(Gaze::EYE_CROP_BYTES);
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
            if ($3 && r.leftEyeRgb && r.leftEyeRgb.length >= 10800) {
                u8.set(r.leftEyeRgb.subarray(0, 10800), ($3 >>> 0));
            }
            if ($4 && r.rightEyeRgb && r.rightEyeRgb.length >= 10800) {
                u8.set(r.rightEyeRgb.subarray(0, 10800), ($4 >>> 0));
            }
            delete window.__gaze_latest_result;
        },
        out_payload.packet,
        out_payload.preview_rgb.empty() ? nullptr : out_payload.preview_rgb.data(),
        static_cast<int>(out_payload.preview_rgb.size()),
        out_payload.left_eye_rgb.empty() ? nullptr : out_payload.left_eye_rgb.data(),
        out_payload.right_eye_rgb.empty() ? nullptr : out_payload.right_eye_rgb.data()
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

void WebBindingState::feed_gaze_web_raw(const Array & /*args*/) {
    WebResultPayload payload;
    if (!extract_latest_result(payload) || !payload.has_packet) {
        Gaze::log_error("GazeServer_FeedWebRaw_ExtractFailed");
        return;
    }
    if (result_handler) {
        result_handler(payload);
    }
}

void WebBindingState::on_sidecar_ready(const Array & /*args*/) {
    Gaze::log_info("WebBindingState_WorkerReady");
}

void WebBindingState::on_permission_result(const Array &args) {
    const bool granted = args.size() > 0 ? static_cast<bool>(args[0]) : false;
    const String err_name = args.size() > 1 ? String(args[1]) : String();
    const CharString err_utf8 = err_name.utf8();
    Gaze::log_info("WebBindingState_PermissionResult", "granted", granted, "error", err_utf8.get_data());
    if (VisionServer *vs = VisionServer::get_singleton()) {
        vs->apply_web_permission_result(granted, err_utf8.get_data());
    }
}

void WebBindingState::on_worker_error(const Array &args) {
    String msg = args.size() > 0 ? String(args[0]) : String("Unknown Web Worker error");
    Gaze::log_error("WebBindingState_WorkerError", "message", msg.utf8().get_data());
}

} // namespace godot

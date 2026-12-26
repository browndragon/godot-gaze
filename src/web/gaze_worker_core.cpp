/**
 * @file gaze_worker_core.cpp
 * @brief Standalone Emscripten WASM C-ABI wrapper around GazePipelineCore for the Web Worker.
 *
 * Strictly zero Godot dependencies. Compiles cleanly with emcc -sMODULARIZE=1 -sEXPORT_ES6=1.
 */

#include "../core/gaze_frame_data.hpp"
#include "../core/gaze_pipeline_core.hpp"
#include "../core/math_defs.hpp"
#include "../core/model_codecs.hpp"
#include "../core/pipeline_config.hpp"
#include "../core/raw_frame.hpp"
#include "web_packet_abi.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define GAZE_KEEPALIVE EMSCRIPTEN_KEEPALIVE
#else
#define GAZE_KEEPALIVE
#endif

namespace {

constexpr int kDefaultPreviewWidth = 320;
constexpr int kDefaultPreviewHeight = 240;

struct WorkerContext {
    Gaze::GazePipelineCore core;
    Gaze::GazeFrameData frame_data;
    Gaze::GazeRect landmark_adj_box{};
    Gaze::OpenCVCameraVector3 last_rvec{0.0, 0.0, 0.0};
    Gaze::OpenCVCameraVector3 last_tvec{0.0, 0.0, 600.0};

    std::vector<uint8_t> raw_input_scratch;

    // YuNet output staging buffers (3 strides x 4 heads)
    std::array<std::vector<float>, 3> yunet_cls;
    std::array<std::vector<float>, 3> yunet_obj;
    std::array<std::vector<float>, 3> yunet_bbox;
    std::array<std::vector<float>, 3> yunet_kps;
    std::array<int, 3> yunet_num_anchors{0, 0, 0};

    std::vector<float> landmark_output_scratch;
    std::array<std::vector<float>, 2> eye_state_output_scratch;
    std::vector<float> gaze_output_scratch;

    std::vector<float> packet;
    std::vector<uint8_t> left_eye_crop;
    std::vector<uint8_t> right_eye_crop;
    bool has_crops = false;

    WorkerContext() : packet(Gaze::WebABI::kPacketFloatCount, 0.0f) {
        left_eye_crop.resize(Gaze::EYE_CROP_BYTES, 0);
        right_eye_crop.resize(Gaze::EYE_CROP_BYTES, 0);
    }
};

void write_packet(WorkerContext *ctx) {
    using namespace Gaze::WebABI;
    auto &p = ctx->packet;
    std::fill(p.begin(), p.end(), 0.0f);
    const auto &d = ctx->frame_data;

    p[FACE_DETECTED] = d.face_detected ? 1.0f : 0.0f;
    p[GAZE_SUCCESS] = d.gaze_success ? 1.0f : 0.0f;
    p[TRACKING_MODE] = (d.tracking_mode == Gaze::PipelineTrackingMode::TRACKING) ? 1.0f : 0.0f;
    p[CAMERA_WIDTH] = static_cast<float>(d.camera_width);
    p[CAMERA_HEIGHT] = static_cast<float>(d.camera_height);
    p[ROLL_HINT_RAD] = d.roll_hint_rad;
    p[LEFT_EYE_OPENNESS] = d.left_eye_openness;
    p[RIGHT_EYE_OPENNESS] = d.right_eye_openness;
    p[FACE_SCORE] = d.face_score;
    p[LANDMARK_RMSE_PX] = d.landmark_rmse_px;
    p[LANDMARK_QUALITY] = d.landmark_quality;

    if (d.face_detected) {
        const auto &b = d.head_transform.basis;
        p[HEAD_BASIS_XX + 0] = static_cast<float>(b.x.x);
        p[HEAD_BASIS_XX + 1] = static_cast<float>(b.x.y);
        p[HEAD_BASIS_XX + 2] = static_cast<float>(b.x.z);
        p[HEAD_BASIS_XX + 3] = static_cast<float>(b.y.x);
        p[HEAD_BASIS_XX + 4] = static_cast<float>(b.y.y);
        p[HEAD_BASIS_XX + 5] = static_cast<float>(b.y.z);
        p[HEAD_BASIS_XX + 6] = static_cast<float>(b.z.x);
        p[HEAD_BASIS_XX + 7] = static_cast<float>(b.z.y);
        p[HEAD_BASIS_XX + 8] = static_cast<float>(b.z.z);

        p[HEAD_TRANSLATION_X + 0] = static_cast<float>(d.head_translation.x);
        p[HEAD_TRANSLATION_X + 1] = static_cast<float>(d.head_translation.y);
        p[HEAD_TRANSLATION_X + 2] = static_cast<float>(d.head_translation.z);

        p[HEAD_ROTATION_X + 0] = static_cast<float>(d.head_rotation.x);
        p[HEAD_ROTATION_X + 1] = static_cast<float>(d.head_rotation.y);
        p[HEAD_ROTATION_X + 2] = static_cast<float>(d.head_rotation.z);

        p[GAZE_ORIGIN_X + 0] = static_cast<float>(d.gaze_origin.x);
        p[GAZE_ORIGIN_X + 1] = static_cast<float>(d.gaze_origin.y);
        p[GAZE_ORIGIN_X + 2] = static_cast<float>(d.gaze_origin.z);

        p[GAZE_DIRECTION_X + 0] = static_cast<float>(d.gaze_direction.x);
        p[GAZE_DIRECTION_X + 1] = static_cast<float>(d.gaze_direction.y);
        p[GAZE_DIRECTION_X + 2] = static_cast<float>(d.gaze_direction.z);

        p[FACE_BBOX_X + 0] = d.face_bbox_cam.x;
        p[FACE_BBOX_X + 1] = d.face_bbox_cam.y;
        p[FACE_BBOX_X + 2] = d.face_bbox_cam.width;
        p[FACE_BBOX_X + 3] = d.face_bbox_cam.height;

        for (int k = 0; k < 8; ++k) {
            p[FACE_OBB_BASE + k] = d.face_obb_cam_px[k];
        }
        if (d.has_landmarks_2d) {
            for (int k = 0; k < 70; ++k) {
                p[LANDMARKS_2D_BASE + k] = d.landmarks_2d_px[k];
            }
        }
    }
}

Gaze::RawFrameView build_web_raw_view(
    const std::vector<uint8_t> &buf,
    int width,
    int height,
    int pixel_format,
    int color_range,
    int stride0,
    int stride1,
    int stride2,
    int plane1_offset,
    int plane2_offset
) {
    Gaze::RawFrameView view;
    if (width <= 0 || height <= 0 || buf.empty()) {
        return view;
    }

    const Gaze::PixelFormat fmt = (pixel_format >= 1 && pixel_format <= 8)
        ? static_cast<Gaze::PixelFormat>(pixel_format)
        : Gaze::PixelFormat::UNKNOWN;
    const Gaze::ColorRange range = (color_range >= 0 && color_range <= 2)
        ? static_cast<Gaze::ColorRange>(color_range)
        : Gaze::ColorRange::FULL;

    if (fmt == Gaze::PixelFormat::BGR8 ||
        fmt == Gaze::PixelFormat::RGB8 ||
        fmt == Gaze::PixelFormat::BGRA8 ||
        fmt == Gaze::PixelFormat::RGBA8 ||
        fmt == Gaze::PixelFormat::R8 ||
        fmt == Gaze::PixelFormat::YUY2) {
        view = Gaze::RawFrameView::from_packed_buffer(
            fmt,
            buf.data(),
            buf.size(),
            width,
            height,
            stride0,
            false
        );
        view.color_range = range;
        return view;
    }

    if (fmt == Gaze::PixelFormat::NV12) {
        const int uv_w = (width + 1) / 2;
        const int uv_h = (height + 1) / 2;
        const int32_t eff_s0 = stride0 > 0 ? stride0 : width;
        const int32_t eff_s1 = stride1 > 0 ? stride1 : uv_w * 2;
        const size_t p1_off = plane1_offset > 0
            ? static_cast<size_t>(plane1_offset)
            : static_cast<size_t>(eff_s0) * static_cast<size_t>(height);
        const size_t need_uv = static_cast<size_t>(eff_s1) * static_cast<size_t>(uv_h);
        if (p1_off >= buf.size() || buf.size() - p1_off < need_uv || p1_off < static_cast<size_t>(eff_s0) * static_cast<size_t>(height)) {
            return Gaze::RawFrameView{};
        }
        return Gaze::RawFrameView::from_nv12(
            buf.data(),
            eff_s0,
            buf.data() + p1_off,
            eff_s1,
            width,
            height,
            range,
            false
        );
    }

    if (fmt == Gaze::PixelFormat::I420) {
        const int uv_w = (width + 1) / 2;
        const int uv_h = (height + 1) / 2;
        const int32_t eff_s0 = stride0 > 0 ? stride0 : width;
        const int32_t eff_s1 = stride1 > 0 ? stride1 : uv_w;
        const int32_t eff_s2 = stride2 > 0 ? stride2 : uv_w;
        const size_t p1_off = plane1_offset > 0
            ? static_cast<size_t>(plane1_offset)
            : static_cast<size_t>(eff_s0) * static_cast<size_t>(height);
        const size_t p2_off = plane2_offset > 0
            ? static_cast<size_t>(plane2_offset)
            : p1_off + static_cast<size_t>(eff_s1) * static_cast<size_t>(uv_h);
        const size_t need_u = static_cast<size_t>(eff_s1) * static_cast<size_t>(uv_h);
        const size_t need_v = static_cast<size_t>(eff_s2) * static_cast<size_t>(uv_h);
        if (p1_off >= buf.size() || buf.size() - p1_off < need_u ||
            p2_off >= buf.size() || buf.size() - p2_off < need_v ||
            p1_off < static_cast<size_t>(eff_s0) * static_cast<size_t>(height)) {
            return Gaze::RawFrameView{};
        }
        return Gaze::RawFrameView::from_i420(
            buf.data(),
            eff_s0,
            buf.data() + p1_off,
            eff_s1,
            buf.data() + p2_off,
            eff_s2,
            width,
            height,
            1,
            range,
            false
        );
    }

    return Gaze::RawFrameView{};
}

} // namespace

extern "C" {

GAZE_KEEPALIVE void *gaze_core_create() {
    return new WorkerContext();
}

GAZE_KEEPALIVE void gaze_core_destroy(void *handle) {
    delete static_cast<WorkerContext *>(handle);
}

GAZE_KEEPALIVE void gaze_core_reset(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return;
    ctx->core.reset_tracker();
}

GAZE_KEEPALIVE void gaze_core_configure_yunet(void *handle, int width, int height, int is_nhwc) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return;
    ctx->core.configure_yunet(width, height, is_nhwc != 0);
}

GAZE_KEEPALIVE void gaze_core_set_tracking_config(
    void *handle,
    float roll_hint_hysteresis_deg,
    float roi_lm_ratio_min,
    float roi_lm_ratio_max) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return;
    Gaze::PipelineConfig cfg = ctx->core.get_config();
    if (std::isfinite(roll_hint_hysteresis_deg) && roll_hint_hysteresis_deg >= 0.0f) {
        cfg.roll_hint_hysteresis_deg = roll_hint_hysteresis_deg;
    }
    if (std::isfinite(roi_lm_ratio_min) && std::isfinite(roi_lm_ratio_max) &&
        roi_lm_ratio_min > 0.0f && roi_lm_ratio_min < roi_lm_ratio_max) {
        cfg.tracking_roi_lm_ratio_min = roi_lm_ratio_min;
        cfg.tracking_roi_lm_ratio_max = roi_lm_ratio_max;
    }
    ctx->core.set_config(cfg);
}

GAZE_KEEPALIVE uint8_t *gaze_core_alloc_raw_input(void *handle, int byte_count) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx || byte_count <= 0) return nullptr;
    const size_t bytes = static_cast<size_t>(byte_count);
    if (ctx->raw_input_scratch.size() != bytes) {
        ctx->raw_input_scratch.resize(bytes);
    }
    return ctx->raw_input_scratch.data();
}

GAZE_KEEPALIVE int gaze_core_begin_frame(
    void *handle,
    int width,
    int height,
    int pixel_format,
    int color_range,
    int stride0,
    int stride1,
    int stride2,
    int plane1_offset,
    int plane2_offset,
    double timestamp_sec,
    double focal_length_px,
    double camera_roll_deg,
    int auto_roll_enabled,
    float roll_hint_rad,
    int want_debug_outputs,
    int debug_preview_w,
    int debug_preview_h) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx || width <= 0 || height <= 0) return -1;

    Gaze::RawFrameView view = build_web_raw_view(
        ctx->raw_input_scratch,
        width,
        height,
        pixel_format,
        color_range,
        stride0,
        stride1,
        stride2,
        plane1_offset,
        plane2_offset
    );
    if (!view.is_valid()) {
        return -1;
    }

    Gaze::PipelineConfig cfg = ctx->core.get_config();
    cfg.debug_preview_width = debug_preview_w > 0 ? debug_preview_w : kDefaultPreviewWidth;
    cfg.debug_preview_height = debug_preview_h > 0 ? debug_preview_h : kDefaultPreviewHeight;
    ctx->core.set_config(cfg);

    auto &d = ctx->frame_data;
    d.raw_frame.reset();
    d.raw_frame.view = view;
    d.raw_frame.timestamp = timestamp_sec;
    d.camera_width = width;
    d.camera_height = height;
    d.timestamp = timestamp_sec;
    d.camera_focal_length_px = focal_length_px;
    d.camera_roll_deg = camera_roll_deg;
    d.auto_roll_enabled = (auto_roll_enabled != 0);
    d.roll_hint_rad = roll_hint_rad;
    d.has_landmarks_2d = false;
    d.face_detected = false;
    d.gaze_success = false;
    d.face_score = 0.0f;

    const bool debug_enabled = (want_debug_outputs != 0);
    d.capture_debug_outputs = debug_enabled;
    d.has_debug_preview = false;
    d.has_debug_crops = false;
    ctx->has_crops = debug_enabled;
    if (ctx->has_crops) {
        d.left_eye_buffer = ctx->left_eye_crop.data();
        d.right_eye_buffer = ctx->right_eye_crop.data();
    } else {
        d.left_eye_buffer = nullptr;
        d.right_eye_buffer = nullptr;
    }

    bool needs_yunet = false;
    if (!ctx->core.begin_frame(&d, needs_yunet)) {
        d.raw_frame.reset();
        return -1;
    }

    return needs_yunet ? 1 : 0;
}

GAZE_KEEPALIVE float *gaze_core_get_yunet_input_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && !ctx->core.get_yunet_input_tensor().empty())
        ? ctx->core.get_yunet_input_tensor().data()
        : nullptr;
}

GAZE_KEEPALIVE int gaze_core_get_yunet_input_len(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? static_cast<int>(ctx->core.get_yunet_input_tensor().size()) : 0;
}

GAZE_KEEPALIVE int gaze_core_get_yunet_width(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->core.get_yunet_width() : 640;
}

GAZE_KEEPALIVE int gaze_core_get_yunet_height(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->core.get_yunet_height() : 640;
}

GAZE_KEEPALIVE int gaze_core_get_yunet_is_nhwc(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && ctx->core.get_yunet_is_nhwc()) ? 1 : 0;
}

GAZE_KEEPALIVE float *gaze_core_alloc_yunet_stride_buffer(void *handle, int stride_idx, int head_idx, int float_count) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx || stride_idx < 0 || stride_idx >= 3 || float_count <= 0) return nullptr;
    switch (head_idx) {
        case 0:
            ctx->yunet_num_anchors[stride_idx] = float_count;
            ctx->yunet_cls[stride_idx].resize(static_cast<size_t>(float_count));
            return ctx->yunet_cls[stride_idx].data();
        case 1:
            ctx->yunet_obj[stride_idx].resize(static_cast<size_t>(float_count));
            return ctx->yunet_obj[stride_idx].data();
        case 2:
            ctx->yunet_bbox[stride_idx].resize(static_cast<size_t>(float_count));
            return ctx->yunet_bbox[stride_idx].data();
        case 3:
            ctx->yunet_kps[stride_idx].resize(static_cast<size_t>(float_count));
            return ctx->yunet_kps[stride_idx].data();
        default:
            return nullptr;
    }
}

GAZE_KEEPALIVE int gaze_core_finish_yunet(void *handle, float score_thresh, float nms_thresh) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return 0;

    const float *cls_ptrs[3] = {
        ctx->yunet_cls[0].data(), ctx->yunet_cls[1].data(), ctx->yunet_cls[2].data()
    };
    const float *obj_ptrs[3] = {
        ctx->yunet_obj[0].data(), ctx->yunet_obj[1].data(), ctx->yunet_obj[2].data()
    };
    const float *bbox_ptrs[3] = {
        ctx->yunet_bbox[0].data(), ctx->yunet_bbox[1].data(), ctx->yunet_bbox[2].data()
    };
    const float *kps_ptrs[3] = {
        ctx->yunet_kps[0].data(), ctx->yunet_kps[1].data(), ctx->yunet_kps[2].data()
    };

    Gaze::YuNetResult yunet_res;
    const bool decode_ok = Gaze::yunet_decode_outputs(
        cls_ptrs,
        obj_ptrs,
        bbox_ptrs,
        kps_ptrs,
        ctx->yunet_num_anchors.data(),
        ctx->core.get_yunet_anchors(),
        ctx->frame_data.camera_width,
        ctx->frame_data.camera_height,
        ctx->core.get_yunet_width(),
        ctx->core.get_yunet_height(),
        0.0f,
        score_thresh,
        nms_thresh,
        yunet_res);
    return ctx->core.apply_yunet_result(&ctx->frame_data, yunet_res, decode_ok) ? 1 : 0;
}

GAZE_KEEPALIVE int gaze_core_prepare_landmarks(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return 0;
    return ctx->core.prepare_landmarks(&ctx->frame_data, ctx->landmark_adj_box) ? 1 : 0;
}

GAZE_KEEPALIVE const float *gaze_core_get_landmark_input_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && !ctx->core.get_landmark_input_tensor().empty())
        ? ctx->core.get_landmark_input_tensor().data()
        : nullptr;
}

GAZE_KEEPALIVE float *gaze_core_alloc_landmark_output(void *handle, int float_count) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx || float_count <= 0) return nullptr;
    ctx->landmark_output_scratch.resize(static_cast<size_t>(float_count));
    return ctx->landmark_output_scratch.data();
}

GAZE_KEEPALIVE int gaze_core_finish_landmarks(void *handle, int float_count) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return 0;
    bool retry_seeking = false;
    const bool ok = ctx->core.finish_landmarks_and_solve_pose(
        &ctx->frame_data,
        ctx->landmark_adj_box,
        float_count > 0 ? ctx->landmark_output_scratch.data() : nullptr,
        float_count > 0 ? static_cast<size_t>(float_count) : 0,
        ctx->last_rvec,
        ctx->last_tvec,
        retry_seeking);
    if (ok) return 1;
    return retry_seeking ? 2 : 0;
}

GAZE_KEEPALIVE int gaze_core_prepare_eyes_and_gaze(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return 0;
    return ctx->core.prepare_eyes_and_gaze(&ctx->frame_data, ctx->last_rvec, ctx->last_tvec) ? 1 : 0;
}

GAZE_KEEPALIVE const float *gaze_core_get_left_eye_32_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->core.get_left_eye_32_tensor().data() : nullptr;
}

GAZE_KEEPALIVE const float *gaze_core_get_right_eye_32_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->core.get_right_eye_32_tensor().data() : nullptr;
}

GAZE_KEEPALIVE const float *gaze_core_get_adas_left_eye_60_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->core.get_adas_left_eye_60_tensor().data() : nullptr;
}

GAZE_KEEPALIVE const float *gaze_core_get_adas_right_eye_60_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->core.get_adas_right_eye_60_tensor().data() : nullptr;
}

GAZE_KEEPALIVE const float *gaze_core_get_head_angles_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->core.get_head_pose_angles_deg() : nullptr;
}

GAZE_KEEPALIVE float *gaze_core_alloc_eye_state_output(void *handle, int eye_idx, int float_count) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx || eye_idx < 0 || eye_idx >= 2 || float_count <= 0) return nullptr;
    ctx->eye_state_output_scratch[eye_idx].resize(static_cast<size_t>(float_count));
    return ctx->eye_state_output_scratch[eye_idx].data();
}

GAZE_KEEPALIVE float *gaze_core_alloc_gaze_output(void *handle, int float_count) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx || float_count <= 0) return nullptr;
    ctx->gaze_output_scratch.resize(static_cast<size_t>(float_count));
    return ctx->gaze_output_scratch.data();
}

GAZE_KEEPALIVE void gaze_core_finish_frame(
    void *handle,
    int pose_succeeded,
    int left_eye_count,
    int right_eye_count,
    int gaze_count) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return;

    float left_open = 1.0f;
    float right_open = 1.0f;
    const float *left_ptr = (left_eye_count > 0 && !ctx->eye_state_output_scratch[0].empty())
        ? ctx->eye_state_output_scratch[0].data()
        : nullptr;
    const float *right_ptr = (right_eye_count > 0 && !ctx->eye_state_output_scratch[1].empty())
        ? ctx->eye_state_output_scratch[1].data()
        : nullptr;
    const bool left_ok = Gaze::eye_state_decode_output(
        left_ptr, left_eye_count > 0 ? static_cast<size_t>(left_eye_count) : 0, left_open);
    const bool right_ok = Gaze::eye_state_decode_output(
        right_ptr, right_eye_count > 0 ? static_cast<size_t>(right_eye_count) : 0, right_open);

    ctx->core.finish_frame(
        &ctx->frame_data,
        ctx->last_rvec,
        ctx->last_tvec,
        pose_succeeded != 0,
        left_ok,
        left_open,
        right_ok,
        right_open,
        gaze_count > 0 ? ctx->gaze_output_scratch.data() : nullptr,
        gaze_count > 0 ? static_cast<size_t>(gaze_count) : 0);
    ctx->frame_data.raw_frame.reset();
    write_packet(ctx);
}

GAZE_KEEPALIVE void gaze_core_finish_no_face(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    if (!ctx) return;
    ctx->core.finish_no_face(&ctx->frame_data);
    ctx->frame_data.raw_frame.reset();
    write_packet(ctx);
}

GAZE_KEEPALIVE const float *gaze_core_get_packet_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return ctx ? ctx->packet.data() : nullptr;
}

GAZE_KEEPALIVE int gaze_core_get_packet_len() {
    return Gaze::WebABI::kPacketFloatCount;
}

GAZE_KEEPALIVE const uint8_t *gaze_core_get_preview_rgb_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && ctx->frame_data.has_debug_preview && !ctx->frame_data.debug_preview_rgb.empty())
        ? ctx->frame_data.debug_preview_rgb.data()
        : nullptr;
}

GAZE_KEEPALIVE int gaze_core_get_preview_width(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && ctx->frame_data.debug_preview_width > 0) ? ctx->frame_data.debug_preview_width : kDefaultPreviewWidth;
}

GAZE_KEEPALIVE int gaze_core_get_preview_height(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && ctx->frame_data.debug_preview_height > 0) ? ctx->frame_data.debug_preview_height : kDefaultPreviewHeight;
}

GAZE_KEEPALIVE int gaze_core_has_crops(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && ctx->has_crops && ctx->frame_data.has_debug_crops && ctx->frame_data.face_detected) ? 1 : 0;
}

GAZE_KEEPALIVE const uint8_t *gaze_core_get_left_eye_crop_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && ctx->has_crops) ? ctx->left_eye_crop.data() : nullptr;
}

GAZE_KEEPALIVE const uint8_t *gaze_core_get_right_eye_crop_ptr(void *handle) {
    auto *ctx = static_cast<WorkerContext *>(handle);
    return (ctx && ctx->has_crops) ? ctx->right_eye_crop.data() : nullptr;
}

} // extern "C"

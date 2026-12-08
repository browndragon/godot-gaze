/**
 * @file model_codecs.hpp
 * @brief Zero-dependency pre/post-processors for YuNet, ADAS 35-pt Landmarks, Eye State, and ADAS Gaze models.
 *
 * Shared identically by the native ORT pipeline and the Web Worker WASM pipeline core.
 */
#pragma once

#include "camera_interface.hpp"
#include "face_pipeline.hpp"
#include "math_defs.hpp"
#include "opencv_space_conversions.hpp"
#include "raw_frame.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Gaze
{

struct YuNetAnchor
{
    float cx = 0.0f;
    float cy = 0.0f;
    float stride_x = 0.0f;
    float stride_y = 0.0f;
};

struct YuNetResult
{
    bool face_detected = false;
    float score = 0.0f;

    float roi_x = 0.0f;
    float roi_y = 0.0f;
    float roi_w = 0.0f;
    float roi_h = 0.0f;

    GodotCameraImageVector2 right_eye_px;
    GodotCameraImageVector2 left_eye_px;
    GodotCameraImageVector2 nose_tip_px;
    GodotCameraImageVector2 mouth_right_px;
    GodotCameraImageVector2 mouth_left_px;
};

// YuNet detector codec
std::vector<YuNetAnchor> yunet_generate_anchors(int width, int height);

bool yunet_preprocess_raw(
    const RawFrameView &view,
    double camera_roll_deg,
    double roll_unroll_rad,
    int model_w,
    int model_h,
    bool is_nhwc,
    std::vector<float> &out_tensor);

bool yunet_preprocess_bgr(
    const Frame &frame,
    int model_w,
    int model_h,
    bool is_nhwc,
    float roll_deg,
    std::vector<uint8_t> &scratch_bgr,
    std::vector<float> &out_tensor);

bool yunet_decode_outputs(
    const float *const cls_ptrs[3],
    const float *const obj_ptrs[3],
    const float *const bbox_ptrs[3],
    const float *const kps_ptrs[3],
    const int num_anchors[3],
    const std::vector<YuNetAnchor> &anchors,
    int frame_w,
    int frame_h,
    int model_w,
    int model_h,
    float roll_deg,
    float score_thresh,
    float nms_thresh,
    YuNetResult &out_result);

// Convenience overload assuming square model input (model_w == model_h).
inline bool yunet_decode_outputs(
    const float *const cls_ptrs[3],
    const float *const obj_ptrs[3],
    const float *const bbox_ptrs[3],
    const float *const kps_ptrs[3],
    const int num_anchors[3],
    const std::vector<YuNetAnchor> &anchors,
    int frame_w,
    int frame_h,
    int model_size,
    float roll_deg,
    float score_thresh,
    float nms_thresh,
    YuNetResult &out_result)
{
    return yunet_decode_outputs(
        cls_ptrs, obj_ptrs, bbox_ptrs, kps_ptrs, num_anchors,
        anchors, frame_w, frame_h, model_size, model_size,
        roll_deg, score_thresh, nms_thresh, out_result);
}

// ADAS 35-point facial landmark codec
GazeRect landmark_adjust_bbox(const GazeRect &bbox);

void landmark_pack_bgr_nchw(const uint8_t *raw_crop_60_bgr, float *out_tensor_3x60x60);

bool landmark_preprocess_raw(
    const RawFrameView &view,
    double camera_roll_deg,
    const GazeRect &working_face_bbox,
    double roll_unroll_rad,
    float *out_tensor_3x60x60,
    GazeRect &out_adj_box);

bool landmark_preprocess_camera_space(
    const uint8_t *src_bgr,
    int img_w,
    int img_h,
    const GazeRect &face_bbox,
    float roll_hint_rad,
    std::vector<uint8_t> &scratch_crop_60,
    float *out_tensor_3x60x60,
    GazeRect &out_adj_box);

bool landmark_preprocess_working_space(
    const uint8_t *src_bgr,
    int img_w,
    int img_h,
    const GazeRect &working_face_bbox,
    float roll_hint_rad,
    std::vector<uint8_t> &scratch_crop_60,
    float *out_tensor_3x60x60,
    GazeRect &out_adj_box);

bool landmark_decode_outputs(
    const float *raw_output,
    size_t count,
    const GazeRect &adj_box,
    int img_w,
    int img_h,
    float unroll_rad,
    std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> &out_landmarks);

// Open-closed eye classifier codec
void eye_state_preprocess_32(const uint8_t *raw_crop_60_bgr, float *out_tensor_3x32x32);

bool eye_state_decode_output(const float *raw_output, size_t count, float &out_openness);

// ADAS gaze estimator codec
void gaze_preprocess_eye_crop(const uint8_t *raw_crop_60_bgr, float *out_tensor_3x60x60);

bool gaze_compute_head_pose_angles_deg(const OpenCVCameraVector3 &head_rvec, float out_angles_deg[3]);

bool gaze_prepare_inputs(
    const EyeCrops &crops,
    float *out_left_eye_3x60x60,
    float *out_right_eye_3x60x60,
    float out_angles_deg[3]);

bool gaze_decode_output(
    const float *raw_output,
    size_t count,
    OpenVINOGazeVector3 &out_gaze_dir_openvino);

} // namespace Gaze

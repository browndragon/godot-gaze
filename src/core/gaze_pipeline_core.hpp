/**
 * @file gaze_pipeline_core.hpp
 * @brief Stateful, zero-dependency 9-stage gaze tracking pipeline math engine.
 *
 * Driven synchronously by GazeTrackingPipeline (native) and asynchronously across
 * ONNX Runtime Web calls by the Web Worker WASM wrapper.
 */
#pragma once

#include "camera_interface.hpp"
#include "gaze_frame_data.hpp"
#include "model_codecs.hpp"
#include "opencv_space_conversions.hpp"
#include "pipeline_config.hpp"
#include "sigmoidal_filter.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Gaze
{

class GazePipelineCore
{
private:
    PipelineConfig active_config;
    SigmoidalFilter roll_filter;

    bool face_found = false;
    PipelineTrackingMode tracking_mode = PipelineTrackingMode::SEEKING;
    OpenCVFaceVector3 roi_anchor_face{0.0, -12.0, 30.0};
    float roi_phys_w_mm = 320.0f;
    float roi_phys_h_mm = 480.0f;
    OpenCVCameraVector3 last_rvec{0.0, 0.0, 0.0};
    OpenCVCameraVector3 last_tvec{0.0, 0.0, 0.0};
    float last_roll_hint_rad = 0.0f;
    int last_frame_w = 0;
    int last_frame_h = 0;

    int yunet_width = 640;
    int yunet_height = 640;
    bool yunet_is_nhwc = false;
    std::vector<YuNetAnchor> yunet_anchors;
    std::vector<uint8_t> yunet_scratch_bgr;
    std::vector<float> yunet_input_tensor;

    std::vector<uint8_t> landmark_scratch_bgr;
    std::vector<float> landmark_input_tensor;

    std::vector<float> left_eye_32_tensor;
    std::vector<float> right_eye_32_tensor;
    std::vector<float> adas_left_eye_60_tensor;
    std::vector<float> adas_right_eye_60_tensor;
    float head_pose_angles_deg[3] = {0.0f, 0.0f, 0.0f};

    void orient_sensor_frame(GazeFrameData *data);
    void apply_roll_hint(GazeFrameData *data, Frame &working_frame);
    bool solve_head_pose(
        GazeFrameData *data,
        const Frame &working_frame,
        OpenCVCameraVector3 &out_rvec,
        OpenCVCameraVector3 &out_tvec);
    void extract_eye_crops(
        GazeFrameData *data,
        const Frame &working_frame,
        const OpenCVCameraVector3 &rvec,
        const OpenCVCameraVector3 &tvec);
    void unroll_to_canonical_godot_camera(GazeFrameData *data);

public:
    GazePipelineCore();

    void set_config(const PipelineConfig &p_config) { active_config = p_config; }
    const PipelineConfig &get_config() const { return active_config; }

    void configure_yunet(int width, int height, bool is_nhwc);

    void reset_face_tracking();
    void reset_tracker();

    PipelineTrackingMode get_tracking_mode() const { return tracking_mode; }
    bool is_face_found() const { return face_found; }

    /**
     * @brief Stages 0-2 entry: orients frame, applies temporal roll hint, and either
     *        projects the 3D ROI anchor (out_needs_yunet = false) or prepares YuNet
     *        input tensor in SEEKING mode (out_needs_yunet = true).
     */
    bool begin_frame(GazeFrameData *data, Frame &out_working_frame, bool &out_needs_yunet);

    /**
     * @brief Populates face_bbox / face_score from YuNet output in SEEKING mode.
     */
    bool apply_yunet_result(GazeFrameData *data, const YuNetResult &yunet_res, bool yunet_call_ok = true);

    /**
     * @brief Stage 3 prep: crops & packs the 60x60 landmark input tensor.
     */
    bool prepare_landmarks(GazeFrameData *data, const Frame &working_frame, GazeRect &out_adj_box);

    /**
     * @brief Stage 3 decode + Stage 4 SQPnP solve. If in TRACKING mode and landmark/pose
     *        fails, resets tracker to SEEKING, prepares fallback YuNet input, and sets
     *        out_retry_seeking = true.
     */
    bool finish_landmarks_and_solve_pose(
        GazeFrameData *data,
        Frame &working_frame,
        const GazeRect &adj_box,
        const float *lm_out,
        size_t lm_count,
        OpenCVCameraVector3 &out_rvec,
        OpenCVCameraVector3 &out_tvec,
        bool &out_retry_seeking);

    /**
     * @brief Stage 5 crop extraction + fills eye-state (32x32) and ADAS gaze (60x60 + Euler) buffers.
     */
    bool prepare_eyes_and_gaze(
        GazeFrameData *data,
        const Frame &working_frame,
        const OpenCVCameraVector3 &rvec,
        const OpenCVCameraVector3 &tvec);

    /**
     * @brief Stages 6-8 + temporal ROI/roll-filter update.
     */
    void finish_frame(
        GazeFrameData *data,
        const Frame &working_frame,
        const OpenCVCameraVector3 &rvec,
        const OpenCVCameraVector3 &tvec,
        bool pose_succeeded,
        bool left_eye_ok,
        float left_open,
        bool right_eye_ok,
        float right_open,
        const float *gaze_out,
        size_t gaze_count);

    /**
     * @brief Finalizes a frame cleanly when no face was detected.
     */
    void finish_no_face(GazeFrameData *data);

    // Staging buffer accessors
    const std::vector<YuNetAnchor> &get_yunet_anchors() const { return yunet_anchors; }
    int get_yunet_width() const { return yunet_width; }
    int get_yunet_height() const { return yunet_height; }
    bool get_yunet_is_nhwc() const { return yunet_is_nhwc; }

    std::vector<float> &get_yunet_input_tensor() { return yunet_input_tensor; }
    const std::vector<float> &get_landmark_input_tensor() const { return landmark_input_tensor; }
    const std::vector<float> &get_left_eye_32_tensor() const { return left_eye_32_tensor; }
    const std::vector<float> &get_right_eye_32_tensor() const { return right_eye_32_tensor; }
    const std::vector<float> &get_adas_left_eye_60_tensor() const { return adas_left_eye_60_tensor; }
    const std::vector<float> &get_adas_right_eye_60_tensor() const { return adas_right_eye_60_tensor; }
    const float *get_head_pose_angles_deg() const { return head_pose_angles_deg; }
};

} // namespace Gaze

/**
 * @file test_ort_helpers.hpp
 * @brief Test-only adapters driving production RawFrameView/model_codecs/ORT infer_* methods on BGR8 images.
 */
#pragma once

#include "raw_frame_sampler.hpp"
#include "model_codecs.hpp"
#include "ort_yunet_detector.hpp"
#include "ort_landmark_model.hpp"
#include "ort_eye_state_model.hpp"
#include "ort_gaze_model.hpp"
#include <vector>

namespace GazeTest
{

    inline bool run_yunet_bgr(
        Gaze::ORTYuNetDetector &detector,
        const uint8_t *bgr_data,
        int width,
        int height,
        Gaze::YuNetResult &out_result,
        float roll_hint_rad = 0.0f)
    {
        out_result = Gaze::YuNetResult();
        const Gaze::RawFrameView view = Gaze::RawFrameView::from_bgr8(bgr_data, width, height);
        std::vector<float> tensor;
        if (!Gaze::yunet_preprocess_raw(
                view, 0.0, static_cast<double>(-roll_hint_rad),
                detector.input_width, detector.input_height, detector.is_nhwc, tensor))
        {
            return false;
        }
        const auto anchors = Gaze::yunet_generate_anchors(detector.input_width, detector.input_height);
        const float roll_deg = roll_hint_rad * static_cast<float>(Gaze::RAD_TO_DEG);
        return detector.infer_from_tensor(tensor.data(), tensor.size(), width, height, roll_deg, anchors, out_result);
    }

    inline bool run_landmark_bgr(
        Gaze::ORTLandmarkModel &lm_model,
        const uint8_t *bgr_data,
        int img_w,
        int img_h,
        const Gaze::GazeRect &face_bbox,
        std::vector<Gaze::GodotCameraImageVector2> &out_landmarks_px)
    {
        out_landmarks_px.clear();
        const Gaze::RawFrameView view = Gaze::RawFrameView::from_bgr8(bgr_data, img_w, img_h);
        Gaze::GazeRect adj_box;
        std::vector<float> tensor(3 * 60 * 60, 0.0f);
        if (!Gaze::landmark_preprocess_raw(view, 0.0, face_bbox, 0.0, tensor.data(), adj_box))
        {
            return false;
        }
        std::vector<float> raw_out;
        if (!lm_model.infer_raw_tensor(tensor.data(), raw_out))
        {
            return false;
        }
        std::vector<Gaze::SpacedVector2<Gaze::Space::GodotCameraWorkingImagePixels>> tmp;
        if (!Gaze::landmark_decode_outputs(raw_out.data(), raw_out.size(), adj_box, img_w, img_h, 0.0f, tmp))
        {
            return false;
        }
        out_landmarks_px.resize(tmp.size());
        for (size_t i = 0; i < tmp.size(); ++i)
        {
            out_landmarks_px[i] = Gaze::GodotCameraImageVector2(tmp[i].x, tmp[i].y);
        }
        return true;
    }

    inline bool run_eye_state_60_bgr(
        Gaze::ORTEyeStateModel &eye_model,
        const uint8_t *crop_60_bgr,
        float &out_openness)
    {
        out_openness = 1.0f;
        const Gaze::RawFrameView view = Gaze::RawFrameView::from_bgr8(crop_60_bgr, 60, 60);
        if (!view.is_valid())
        {
            return false;
        }
        std::vector<float> tensor_60(3 * 60 * 60, 0.0f);
        if (!Gaze::sample_raw_to_bgr_tensor_f32(
                view, 0.0, 0.0f, 0.0f, 60.0f, 60.0f, 0.0, tensor_60.data(), 60, 60, false))
        {
            return false;
        }
        std::vector<float> tensor_32(3 * 32 * 32, 0.0f);
        Gaze::downsample_nchw_60_to_eye_state_32(tensor_60.data(), tensor_32.data());
        return eye_model.infer_raw_tensor(tensor_32.data(), out_openness);
    }

    inline bool run_gaze_eyes_bgr(
        Gaze::ORTGazeModel &gaze_model,
        const uint8_t *left_eye_60_bgr,
        const uint8_t *right_eye_60_bgr,
        const Gaze::OpenCVCameraVector3 &head_rvec,
        Gaze::OpenVINOGazeVector3 &out_gaze_dir_openvino)
    {
        const Gaze::RawFrameView l_view = Gaze::RawFrameView::from_bgr8(left_eye_60_bgr, 60, 60);
        const Gaze::RawFrameView r_view = Gaze::RawFrameView::from_bgr8(right_eye_60_bgr, 60, 60);
        if (!l_view.is_valid() || !r_view.is_valid())
        {
            return false;
        }
        float head_angles_deg[3] = {0.0f, 0.0f, 0.0f};
        if (!Gaze::gaze_compute_head_pose_angles_deg(head_rvec, head_angles_deg))
        {
            return false;
        }
        std::vector<float> adas_left_tensor(3 * 60 * 60, 0.0f);
        std::vector<float> adas_right_tensor(3 * 60 * 60, 0.0f);
        // ADAS "left_eye_image" = image-left (right_eye_60_bgr), "right_eye_image" = image-right (left_eye_60_bgr).
        Gaze::sample_raw_to_bgr_tensor_f32(r_view, 0.0, 0.0f, 0.0f, 60.0f, 60.0f, 0.0, adas_left_tensor.data(), 60, 60, false);
        Gaze::sample_raw_to_bgr_tensor_f32(l_view, 0.0, 0.0f, 0.0f, 60.0f, 60.0f, 0.0, adas_right_tensor.data(), 60, 60, false);

        std::vector<float> raw_out;
        if (!gaze_model.infer_raw_tensors(adas_left_tensor.data(), adas_right_tensor.data(), head_angles_deg, raw_out))
        {
            return false;
        }
        return Gaze::gaze_decode_output(raw_out.data(), raw_out.size(), out_gaze_dir_openvino);
    }

} // namespace GazeTest

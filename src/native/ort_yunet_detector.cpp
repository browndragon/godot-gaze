/**
 * @file ort_yunet_detector.cpp
 * @brief Native ONNX Runtime YuNet 5-Keypoint Face Detector Implementation
 */
#include "ort_yunet_detector.hpp"
#include "platform_ort.hpp"
#include "../core/log.hpp"
#include "../core/face_model_geometry.hpp"
#include <cstring>

namespace Gaze
{
    ORTYuNetDetector::ORTYuNetDetector(const std::string &p_model_path, float score_thresh, float nms_thresh)
        : model_path(p_model_path), score_threshold(score_thresh), nms_threshold(nms_thresh),
          memory_info(Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeCPU))
    {
    }

    ORTYuNetDetector::ORTYuNetDetector(const std::vector<uint8_t> &p_model_buffer, float score_thresh, float nms_thresh)
        : model_buffer(p_model_buffer), load_from_buffer(true), score_threshold(score_thresh), nms_threshold(nms_thresh),
          memory_info(Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeCPU))
    {
    }

    bool ORTYuNetDetector::initialize()
    {
        try
        {
            get_ort_env();
            Ort::SessionOptions session_options;
            session_options.SetIntraOpNumThreads(1);
            session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_BASIC);

            if (load_from_buffer)
            {
                log_info("ORTYuNetDetectorInitBuffer", "size", (int)model_buffer.size());
                session = platform_create_ort_session(get_ort_env(), model_buffer, &session_options);
            }
            else
            {
                log_info("ORTYuNetDetectorInitPath", "model_path", model_path);
                session = platform_create_ort_session(get_ort_env(), model_path, &session_options);
            }

            if (!session)
            {
                log_error("ORTYuNetDetectorSessionNull");
                return false;
            }

            try
            {
                auto type_info = session->GetInputTypeInfo(0);
                auto tensor_info = type_info.GetTensorTypeAndShapeInfo();
                auto shape = tensor_info.GetShape();
                if (shape.size() == 4)
                {
                    if (shape[1] == 3)
                    {
                        is_nhwc = false;
                        if (shape[2] > 0) input_height = static_cast<int>(shape[2]);
                        if (shape[3] > 0) input_width = static_cast<int>(shape[3]);
                    }
                    else if (shape[3] == 3)
                    {
                        is_nhwc = true;
                        if (shape[1] > 0) input_height = static_cast<int>(shape[1]);
                        if (shape[2] > 0) input_width = static_cast<int>(shape[2]);
                    }
                }
                log_info("ORTYuNetDetectorInputShape", "width", input_width, "height", input_height, "is_nhwc", is_nhwc);
            }
            catch (...) {}
        }
        catch (const std::exception &e)
        {
            log_error("ORTYuNetDetectorInitException", "what", e.what());
            return false;
        }

        cached_anchors = generate_anchors(input_width, input_height);
        cached_input_tensor_data.assign(1 * 3 * input_height * input_width, 0.0f);
        cached_resized_bgr.assign(input_width * input_height * 3, 0);

        log_info("ORTYuNetDetectorInitSuccess");
        return true;
    }

    void ORTYuNetDetector::set_config(const PipelineConfig &p_config)
    {
        config = p_config;
    }

    std::vector<GodotFaceVector3> ORTYuNetDetector::get_canonical_godot_model_points() const
    {
        auto cv_pts = FaceModelGeometry::get_5pt_model_points();
        std::vector<GodotFaceVector3> godot_pts(cv_pts.size());
        for (size_t i = 0; i < cv_pts.size(); ++i)
        {
            godot_pts[i] = GodotFaceVector3(-cv_pts[i].x, -cv_pts[i].y, cv_pts[i].z);
        }
        return godot_pts;
    }

    std::vector<ORTYuNetDetector::Anchor> ORTYuNetDetector::generate_anchors(int width, int height)
    {
        return yunet_generate_anchors(width, height);
    }

    bool ORTYuNetDetector::infer_from_tensor(
        const float *input_tensor_data,
        size_t input_tensor_count,
        int frame_w,
        int frame_h,
        float roll_deg,
        const std::vector<Anchor> &anchors,
        YuNetResult &out_result)
    {
        out_result = YuNetResult();
        if (!session || !input_tensor_data || input_tensor_count == 0)
        {
            return false;
        }

        std::vector<int64_t> input_shape = {1, 3, input_height, input_width};
        if (is_nhwc)
        {
            input_shape = {1, input_height, input_width, 3};
        }

        Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
            memory_info, const_cast<float *>(input_tensor_data), input_tensor_count,
            input_shape.data(), input_shape.size());

        try
        {
            auto output_tensors = session->Run(
                Ort::RunOptions{nullptr},
                input_names.data(),
                &input_tensor,
                1,
                output_names.data(),
                output_names.size());

            if (output_tensors.size() < 12)
            {
                return false;
            }

            const float *cls_ptrs[3];
            const float *obj_ptrs[3];
            const float *bbox_ptrs[3];
            const float *kps_ptrs[3];
            int num_anchors[3];

            for (int s = 0; s < 3; ++s)
            {
                num_anchors[s] = static_cast<int>(output_tensors[s].GetTensorTypeAndShapeInfo().GetShape()[1]);
                cls_ptrs[s] = output_tensors[s].GetTensorData<float>();
                obj_ptrs[s] = output_tensors[3 + s].GetTensorData<float>();
                bbox_ptrs[s] = output_tensors[6 + s].GetTensorData<float>();
                kps_ptrs[s] = output_tensors[9 + s].GetTensorData<float>();
            }

            return yunet_decode_outputs(
                cls_ptrs, obj_ptrs, bbox_ptrs, kps_ptrs, num_anchors,
                anchors, frame_w, frame_h, input_width, input_height,
                roll_deg, score_threshold, nms_threshold, out_result);
        }
        catch (const std::exception &e)
        {
            log_error("ORTYuNetDetectorProcessException", "what", e.what());
            return false;
        }
    }

    bool ORTYuNetDetector::process_frame_single_pass(const Frame &frame, YuNetResult &out_result, float roll_deg)
    {
        out_result = YuNetResult();
        if (!session || !yunet_preprocess_bgr(frame, input_width, input_height, is_nhwc, roll_deg, cached_resized_bgr, cached_input_tensor_data))
        {
            return false;
        }
        if (cached_anchors.empty())
        {
            cached_anchors = generate_anchors(input_width, input_height);
        }
        return infer_from_tensor(
            cached_input_tensor_data.data(),
            cached_input_tensor_data.size(),
            frame.width,
            frame.height,
            roll_deg,
            cached_anchors,
            out_result);
    }

    bool ORTYuNetDetector::process_frame(const Frame &frame, YuNetResult &out_result, float roll_hint_rad)
    {
        const float hint_deg = roll_hint_rad * static_cast<float>(RAD_TO_DEG);
        return process_frame_single_pass(frame, out_result, hint_deg);
    }

} // namespace Gaze

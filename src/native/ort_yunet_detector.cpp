/**
 * @file ort_yunet_detector.cpp
 * @brief Native ONNX Runtime YuNet 5-Keypoint Face Detector Implementation
 */
#include "ort_yunet_detector.hpp"
#include "ort_session_utils.hpp"
#include "../core/log.hpp"

namespace Gaze
{
    ORTYuNetDetector::ORTYuNetDetector(const std::string &p_model_path, float score_thresh, float nms_thresh)
        : model_path(p_model_path), score_threshold(score_thresh), nms_threshold(nms_thresh),
          memory_info(create_cpu_memory_info())
    {
    }

    ORTYuNetDetector::ORTYuNetDetector(const std::vector<uint8_t> &p_model_buffer, float score_thresh, float nms_thresh)
        : model_buffer(p_model_buffer), load_from_buffer(true), score_threshold(score_thresh), nms_threshold(nms_thresh),
          memory_info(create_cpu_memory_info())
    {
    }

    bool ORTYuNetDetector::initialize()
    {
        try
        {
            session = init_ort_session_from_source(load_from_buffer, model_buffer, model_path, "ORTYuNetDetector");
            if (!session)
            {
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
            catch (const std::exception &e)
            {
                log_error("ORTYuNetDetectorInputShapeQueryFailed", "what", e.what());
                session.reset();
                return false;
            }
        }
        catch (const std::exception &e)
        {
            log_error("ORTYuNetDetectorInitException", "what", e.what());
            session.reset();
            return false;
        }

        log_info("ORTYuNetDetectorInitSuccess");
        return true;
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

} // namespace Gaze

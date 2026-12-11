/**
 * @file ort_yunet_detector.hpp
 * @brief Native ONNX Runtime YuNet 5-Keypoint Face Detector
 */
#pragma once

#include "../core/model_codecs.hpp"
#include <onnxruntime_cxx_api.h>
#include <memory>
#include <vector>
#include <string>

namespace Gaze
{
    class ORTYuNetDetector
    {
    public:
        using Anchor = YuNetAnchor;

        int input_width = 640;
        int input_height = 640;
        bool is_nhwc = false;

    private:
        std::string model_path;
        std::vector<uint8_t> model_buffer;
        bool load_from_buffer = false;
        float score_threshold = 0.25f;
        float nms_threshold = 0.3f;

        std::unique_ptr<Ort::Session> session;
        Ort::MemoryInfo memory_info;

        std::vector<const char *> input_names = {"input"};
        std::vector<const char *> output_names = {
            "cls_8", "cls_16", "cls_32",
            "obj_8", "obj_16", "obj_32",
            "bbox_8", "bbox_16", "bbox_32",
            "kps_8", "kps_16", "kps_32"
        };

    public:
        ORTYuNetDetector(const std::string &p_model_path, float score_thresh = 0.25f, float nms_thresh = 0.3f);
        ORTYuNetDetector(const std::vector<uint8_t> &p_model_buffer, float score_thresh = 0.25f, float nms_thresh = 0.3f);
        ~ORTYuNetDetector() = default;

        bool initialize();

        bool infer_from_tensor(
            const float *input_tensor_data,
            size_t input_tensor_count,
            int frame_w,
            int frame_h,
            float roll_deg,
            const std::vector<Anchor> &anchors,
            YuNetResult &out_result);
    };

} // namespace Gaze

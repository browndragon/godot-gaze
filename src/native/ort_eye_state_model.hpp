/**
 * @file ort_eye_state_model.hpp
 * @brief ONNX Runtime Eye Openness / Blink Classifier Implementation
 */
#pragma once

#include "gaze_model.hpp"
#include "../core/model_codecs.hpp"
#include <onnxruntime_cxx_api.h>
#include <memory>
#include <vector>
#include <string>

namespace Gaze
{
    class ORTEyeStateModel
    {
    private:
        std::string model_path;
        std::vector<uint8_t> model_buffer;
        bool load_from_buffer = false;

        Ort::SessionOptions session_options;
        std::unique_ptr<Ort::Session> session;
        Ort::MemoryInfo memory_info{nullptr};

        std::string input_name;
        std::string output_name;

        // Preallocated inference buffers to eliminate per-frame heap allocations
        std::vector<float> input_tensor_data;
        const std::vector<int64_t> input_shape = {1, 3, 32, 32};

    public:
        ORTEyeStateModel(const std::string &model_path);
        ORTEyeStateModel(const std::vector<uint8_t> &buffer);
        ~ORTEyeStateModel() = default;

        bool initialize();

        bool infer_raw_tensor(const float *input_tensor_3x32x32, float &out_openness);
        bool estimate_openness(const uint8_t *raw_crop_60_bgr, float &out_openness);
    };

} // namespace Gaze

/**
 * @file ort_landmark_model.hpp
 * @brief ONNX Runtime Intel ADAS 35-Point Facial Landmark Regressor Implementation
 */
#pragma once

#include "platform_ort.hpp"
#include <onnxruntime_cxx_api.h>
#include <memory>
#include <vector>
#include <string>

namespace Gaze
{
    class ORTLandmarkModel
    {
    private:
        std::string model_path;
        std::vector<uint8_t> model_buffer;
        bool load_from_buffer = false;

        std::unique_ptr<Ort::Session> session;
        Ort::MemoryInfo memory_info{nullptr};

        const std::vector<const char *> input_names = {"data"};
        const std::vector<const char *> output_names = {"align_fc3/sink_port_0"};

    public:
        ORTLandmarkModel(const std::string &model_path);
        ORTLandmarkModel(const std::vector<uint8_t> &buffer);
        ~ORTLandmarkModel() = default;

        bool initialize();

        bool infer_raw_tensor(
            const float *input_tensor_3x60x60,
            std::vector<float> &out_raw_landmarks);
    };

} // namespace Gaze

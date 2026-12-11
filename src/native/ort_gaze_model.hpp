#pragma once

#include "platform_ort.hpp"
#include "../core/gaze_frame_data.hpp"
#include "../core/model_codecs.hpp"
#include <onnxruntime_cxx_api.h>
#include <memory>
#include <vector>
#include <string>

namespace Gaze
{

    class ORTGazeModel
    {
    private:
        std::string model_path;
        std::vector<uint8_t> model_buffer;
        bool load_from_buffer = false;

        std::unique_ptr<Ort::Session> session;
        Ort::MemoryInfo memory_info{nullptr};

        const std::vector<const char *> input_names = {"left_eye_image", "right_eye_image", "head_pose_angles"};
        const std::vector<const char *> output_names = {"gaze_vector/sink_port_0"};

        const std::vector<int64_t> eye_shape = {1, 3, static_cast<int64_t>(EYE_CROP_SIZE), static_cast<int64_t>(EYE_CROP_SIZE)};
        const std::vector<int64_t> head_shape = {1, 3};

    public:
        ORTGazeModel(const std::string &gaze_ort_path);
        ORTGazeModel(const std::vector<uint8_t> &ort_buffer);
        ~ORTGazeModel() = default;

        bool initialize();

        bool infer_raw_tensors(
            const float *left_eye_3x60x60,
            const float *right_eye_3x60x60,
            const float *head_pose_angles_3,
            std::vector<float> &out_raw_gaze);
    };

} // namespace Gaze

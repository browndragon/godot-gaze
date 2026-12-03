#pragma once

#include "gaze_model.hpp"
#include "platform_ort.hpp"
#include "../core/model_codecs.hpp"
#include <onnxruntime_cxx_api.h>
#include <memory>
#include <vector>
#include <string>

namespace Gaze
{

    class ORTGazeModel : public GazeModel
    {
    private:
        std::string model_path;
        std::vector<uint8_t> model_buffer;
        bool load_from_buffer = false;

        std::unique_ptr<Ort::Session> session;
        Ort::MemoryInfo memory_info{nullptr};
        PipelineConfig config;

        const std::vector<const char *> input_names = {"left_eye_image", "right_eye_image", "head_pose_angles"};
        const std::vector<const char *> output_names = {"gaze_vector/sink_port_0"};

        std::vector<float> left_eye_tensor_data;
        std::vector<float> right_eye_tensor_data;
        std::vector<float> head_pose_tensor_data;
        const std::vector<int64_t> eye_shape = {1, 3, EyeCrops::EYE_CROP_WIDTH, EyeCrops::EYE_CROP_HEIGHT};
        const std::vector<int64_t> head_shape = {1, 3};

    public:
        static void preprocess_eye_crop(const uint8_t *raw_crop, float *out_buffer);

        ORTGazeModel(const std::string &gaze_ort_path);
        ORTGazeModel(const std::vector<uint8_t> &ort_buffer);
        virtual ~ORTGazeModel() = default;

        virtual bool initialize() override;

        bool infer_raw_tensors(
            const float *left_eye_3x60x60,
            const float *right_eye_3x60x60,
            const float *head_pose_angles_3,
            std::vector<float> &out_raw_gaze);

        virtual bool estimate_raw_gaze(const EyeCrops &crops, OpenVINOGazeVector3 &out_gaze_dir_openvino) override;
        virtual void set_config(const PipelineConfig &cfg) override { config = cfg; }
    };

} // namespace Gaze

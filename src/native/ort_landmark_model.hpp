/**
 * @file ort_landmark_model.hpp
 * @brief ONNX Runtime Intel ADAS 35-Point Facial Landmark Regressor Implementation
 */
#pragma once

#include "../core/camera_interface.hpp"
#include "../core/math_defs.hpp"
#include "../core/model_codecs.hpp"
#include "../core/opencv_space_conversions.hpp"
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

        Ort::SessionOptions session_options;
        std::unique_ptr<Ort::Session> session;
        Ort::MemoryInfo memory_info{nullptr};

        const std::vector<const char *> input_names = {"data"};
        const std::vector<const char *> output_names = {"align_fc3/sink_port_0"};

        // Preallocated zero-churn buffers
        std::vector<uint8_t> cached_crop_60;
        std::vector<float> cached_input_tensor;

    public:
        ORTLandmarkModel(const std::string &model_path);
        ORTLandmarkModel(const std::vector<uint8_t> &buffer);
        ~ORTLandmarkModel() = default;

        bool initialize();

        bool infer_raw_tensor(
            const float *input_tensor_3x60x60,
            std::vector<float> &out_raw_landmarks);

        bool extract_landmarks_norm(const uint8_t *raw_crop_bgr, std::vector<GodotCameraImageVector2> &out_landmarks_norm);
        bool extract_landmarks(const uint8_t *src_data, int img_w, int img_h, const GazeRect &face_bbox, std::vector<GodotCameraImageVector2> &out_landmarks_px, float roll_hint_rad = 0.0f);
        bool extract_landmarks(const uint8_t *src_data, int img_w, int img_h, const GazeRect &face_bbox, std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> &out_landmarks_px, float roll_hint_rad = 0.0f);
        bool extract_landmarks_working_space(const uint8_t *src_data, int img_w, int img_h, const GazeRect &working_face_bbox, std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> &out_landmarks_working_px, float roll_hint_rad);
    };

} // namespace Gaze

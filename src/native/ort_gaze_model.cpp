#include "ort_gaze_model.hpp"
#include "log.hpp"
#include "platform_ort.hpp"
#include <cstring>

namespace Gaze {

ORTGazeModel::ORTGazeModel(const std::string& gaze_ort_path)
    : model_path(gaze_ort_path),
      memory_info(Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeCPU)) {
}

ORTGazeModel::ORTGazeModel(const std::vector<uint8_t>& ort_buffer)
    : model_buffer(ort_buffer), load_from_buffer(true),
      memory_info(Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeCPU)) {
}

bool ORTGazeModel::initialize() {
    try {
        get_ort_env();
        Ort::SessionOptions session_options;
        session_options.SetIntraOpNumThreads(1);
        session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_BASIC);

        if (load_from_buffer) {
            log_info("ORTGazeModelInitAttemptBuffer", "size", (int)model_buffer.size());
            session = platform_create_ort_session(get_ort_env(), model_buffer, &session_options);
        } else {
            log_info("ORTGazeModelInitAttempt", "model_path", model_path);
            session = platform_create_ort_session(get_ort_env(), model_path, &session_options);
        }

        if (!session) {
            log_error("ORTGazeModelSessionNull");
            return false;
        }

        Ort::AllocatorWithDefaultOptions allocator;
        size_t num_input_nodes = session->GetInputCount();
        for (size_t i = 0; i < num_input_nodes; i++) {
            auto name = session->GetInputNameAllocated(i, allocator);
            log_info("ORTGazeModelInputNode", "index", (int)i, "name", name.get());
        }
        size_t num_output_nodes = session->GetOutputCount();
        for (size_t i = 0; i < num_output_nodes; i++) {
            auto name = session->GetOutputNameAllocated(i, allocator);
            log_info("ORTGazeModelOutputNode", "index", (int)i, "name", name.get());
        }
    } catch (const std::exception& e) {
        log_error("ORTGazeModelInitFailed", "what", e.what());
        session.reset();
        return false;
    } catch (...) {
        log_error("ORTGazeModelInitFailedUnknown");
        session.reset();
        return false;
    }
    left_eye_tensor_data.assign(EyeCrops::EYE_CROP_SIZE, 0.0f);
    right_eye_tensor_data.assign(EyeCrops::EYE_CROP_SIZE, 0.0f);
    head_pose_tensor_data.assign(3, 0.0f);
    log_info("ORTGazeModelInitSuccess");
    return true;
}

void ORTGazeModel::preprocess_eye_crop(const uint8_t* raw_crop_bgr, float* out_buffer) {
    gaze_preprocess_eye_crop(raw_crop_bgr, out_buffer);
}

bool ORTGazeModel::infer_raw_tensors(
    const float *left_eye_3x60x60,
    const float *right_eye_3x60x60,
    const float *head_pose_angles_3,
    std::vector<float> &out_raw_gaze) {
    out_raw_gaze.clear();
    if (!session || !left_eye_3x60x60 || !right_eye_3x60x60 || !head_pose_angles_3) {
        return false;
    }

    Ort::Value left_tensor = Ort::Value::CreateTensor<float>(
        memory_info, const_cast<float *>(left_eye_3x60x60), EyeCrops::EYE_CROP_SIZE,
        eye_shape.data(), eye_shape.size()
    );
    Ort::Value right_tensor = Ort::Value::CreateTensor<float>(
        memory_info, const_cast<float *>(right_eye_3x60x60), EyeCrops::EYE_CROP_SIZE,
        eye_shape.data(), eye_shape.size()
    );
    Ort::Value head_tensor = Ort::Value::CreateTensor<float>(
        memory_info, const_cast<float *>(head_pose_angles_3), 3,
        head_shape.data(), head_shape.size()
    );

    std::vector<Ort::Value> inputs;
    inputs.reserve(3);
    inputs.push_back(std::move(left_tensor));
    inputs.push_back(std::move(right_tensor));
    inputs.push_back(std::move(head_tensor));

    try {
        auto output_values = session->Run(
            Ort::RunOptions{nullptr},
            input_names.data(),
            inputs.data(),
            inputs.size(),
            output_names.data(),
            output_names.size()
        );

        if (output_values.empty()) return false;

        const float* out_data = output_values[0].GetTensorData<float>();
        const size_t num_elements = output_values[0].GetTensorTypeAndShapeInfo().GetElementCount();
        out_raw_gaze.assign(out_data, out_data + num_elements);
        return true;
    } catch (const std::exception& e) {
        log_error("ORTGazeModelForwardException", "what", e.what());
        return false;
    }
}

bool ORTGazeModel::estimate_raw_gaze(const EyeCrops& crops, OpenVINOGazeVector3& out_gaze_dir_openvino) {
    if (!session) return false;

    if (!gaze_prepare_inputs(crops, left_eye_tensor_data.data(), right_eye_tensor_data.data(), head_pose_tensor_data.data())) {
        return false;
    }

    std::vector<float> raw_out;
    if (!infer_raw_tensors(left_eye_tensor_data.data(), right_eye_tensor_data.data(), head_pose_tensor_data.data(), raw_out)) {
        return false;
    }

    return gaze_decode_output(raw_out.data(), raw_out.size(), out_gaze_dir_openvino);
}

} // namespace Gaze

#include "ort_gaze_model.hpp"
#include "ort_session_utils.hpp"
#include "log.hpp"
#include <cstring>

namespace Gaze {

ORTGazeModel::ORTGazeModel(const std::string& gaze_ort_path)
    : model_path(gaze_ort_path),
      memory_info(create_cpu_memory_info()) {
}

ORTGazeModel::ORTGazeModel(const std::vector<uint8_t>& ort_buffer)
    : model_buffer(ort_buffer), load_from_buffer(true),
      memory_info(create_cpu_memory_info()) {
}

bool ORTGazeModel::initialize() {
    try {
        session = init_ort_session_from_source(load_from_buffer, model_buffer, model_path, "ORTGazeModel");
        if (!session) {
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
    log_info("ORTGazeModelInitSuccess");
    return true;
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
        memory_info, const_cast<float *>(left_eye_3x60x60), EYE_CROP_BYTES,
        eye_shape.data(), eye_shape.size()
    );
    Ort::Value right_tensor = Ort::Value::CreateTensor<float>(
        memory_info, const_cast<float *>(right_eye_3x60x60), EYE_CROP_BYTES,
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

} // namespace Gaze

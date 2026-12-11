/**
 * @file ort_landmark_model.cpp
 * @brief ONNX Runtime Intel ADAS 35-Point Facial Landmark Regressor Implementation
 */
#include "ort_landmark_model.hpp"
#include "ort_session_utils.hpp"
#include "../core/log.hpp"
#include <vector>

namespace Gaze
{
    ORTLandmarkModel::ORTLandmarkModel(const std::string &p_model_path)
        : model_path(p_model_path), load_from_buffer(false), memory_info(create_cpu_memory_info())
    {
    }

    ORTLandmarkModel::ORTLandmarkModel(const std::vector<uint8_t> &buffer)
        : model_buffer(buffer), load_from_buffer(true), memory_info(create_cpu_memory_info())
    {
    }

    bool ORTLandmarkModel::initialize()
    {
        try
        {
            session = init_ort_session_from_source(load_from_buffer, model_buffer, model_path, "ORTLandmarkModel");
            if (!session)
            {
                return false;
            }

            log_info("ORTLandmarkModelInitSuccess");
            return true;
        }
        catch (const std::exception &e)
        {
            log_error("ORTLandmarkModelInitException", "what", e.what());
            session.reset();
            return false;
        }
    }

    bool ORTLandmarkModel::infer_raw_tensor(
        const float *input_tensor_3x60x60,
        std::vector<float> &out_raw_landmarks)
    {
        out_raw_landmarks.clear();
        if (!session || !input_tensor_3x60x60)
        {
            return false;
        }

        try
        {
            std::vector<int64_t> input_shape = {1, 3, 60, 60};
            Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
                memory_info, const_cast<float *>(input_tensor_3x60x60), 3 * 60 * 60,
                input_shape.data(), input_shape.size());

            auto output_tensors = session->Run(
                Ort::RunOptions{nullptr},
                input_names.data(), &input_tensor, 1,
                output_names.data(), output_names.size());

            if (output_tensors.empty())
            {
                return false;
            }

            const size_t element_count = output_tensors[0].GetTensorTypeAndShapeInfo().GetElementCount();
            const float *raw_output = output_tensors[0].GetTensorData<float>();
            out_raw_landmarks.assign(raw_output, raw_output + element_count);
            return true;
        }
        catch (const std::exception &e)
        {
            log_error("ORTLandmarkModelRunException", "what", e.what());
            return false;
        }
    }

} // namespace Gaze

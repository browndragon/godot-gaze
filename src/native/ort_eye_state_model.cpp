#include "ort_eye_state_model.hpp"
#include "ort_session_utils.hpp"
#include "../core/log.hpp"

namespace Gaze
{
    ORTEyeStateModel::ORTEyeStateModel(const std::string &p_model_path)
        : model_path(p_model_path), load_from_buffer(false), memory_info(create_cpu_memory_info())
    {
    }

    ORTEyeStateModel::ORTEyeStateModel(const std::vector<uint8_t> &buffer)
        : model_buffer(buffer), load_from_buffer(true), memory_info(create_cpu_memory_info())
    {
    }

    bool ORTEyeStateModel::initialize()
    {
        try
        {
            session = init_ort_session_from_source(load_from_buffer, model_buffer, model_path, "ORTEyeStateModel");
            if (!session)
            {
                return false;
            }

            Ort::AllocatorWithDefaultOptions allocator;
            auto in_name_alloc = session->GetInputNameAllocated(0, allocator);
            input_name = in_name_alloc.get();

            auto out_name_alloc = session->GetOutputNameAllocated(0, allocator);
            output_name = out_name_alloc.get();

            log_info("ORTEyeStateModelInitSuccess", "input", input_name.c_str(), "output", output_name.c_str());
            return true;
        }
        catch (const std::exception &e)
        {
            log_error("ORTEyeStateModelInitException", "what", e.what());
            return false;
        }
    }

    bool ORTEyeStateModel::infer_raw_tensor(const float *input_tensor_3x32x32, float &out_openness)
    {
        out_openness = 1.0f;
        if (!session || !input_tensor_3x32x32)
        {
            return false;
        }

        Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
            memory_info, const_cast<float *>(input_tensor_3x32x32), 3 * 32 * 32,
            input_shape.data(), input_shape.size());

        try
        {
            const char *input_names_ptr[] = {input_name.c_str()};
            const char *output_names_ptr[] = {output_name.c_str()};

            auto output_tensors = session->Run(
                Ort::RunOptions{nullptr},
                input_names_ptr,
                &input_tensor,
                1,
                output_names_ptr,
                1);

            if (output_tensors.empty())
            {
                return false;
            }

            const size_t element_count = output_tensors[0].GetTensorTypeAndShapeInfo().GetElementCount();
            const float *out_data = output_tensors[0].GetTensorData<float>();
            return eye_state_decode_output(out_data, element_count, out_openness);
        }
        catch (const std::exception &e)
        {
            log_error("ORTEyeStateModelInferenceException", "what", e.what());
            return false;
        }
    }

} // namespace Gaze

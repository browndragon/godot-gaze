#include "ort_eye_state_model.hpp"
#include "platform_ort.hpp"
#include "../core/log.hpp"

namespace Gaze
{
    ORTEyeStateModel::ORTEyeStateModel(const std::string &p_model_path)
        : model_path(p_model_path), load_from_buffer(false), memory_info(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault))
    {
    }

    ORTEyeStateModel::ORTEyeStateModel(const std::vector<uint8_t> &buffer)
        : model_buffer(buffer), load_from_buffer(true), memory_info(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault))
    {
    }

    bool ORTEyeStateModel::initialize()
    {
        try
        {
            session_options.SetIntraOpNumThreads(1);
            session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_BASIC);

            if (load_from_buffer)
            {
                if (model_buffer.empty())
                {
                    log_error("ORTEyeStateModelInitFailed", "reason", "Buffer is empty");
                    return false;
                }
                session = platform_create_ort_session(get_ort_env(), model_buffer, &session_options);
            }
            else
            {
                if (model_path.empty())
                {
                    log_error("ORTEyeStateModelInitFailed", "reason", "Model path is empty");
                    return false;
                }
                session = platform_create_ort_session(get_ort_env(), model_path, &session_options);
            }

            if (!session)
            {
                log_error("ORTEyeStateModelSessionNull");
                return false;
            }

            Ort::AllocatorWithDefaultOptions allocator;
            auto in_name_alloc = session->GetInputNameAllocated(0, allocator);
            input_name = in_name_alloc.get();

            auto out_name_alloc = session->GetOutputNameAllocated(0, allocator);
            output_name = out_name_alloc.get();

            input_tensor_data.assign(3 * 32 * 32, 0.0f);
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

    bool ORTEyeStateModel::estimate_openness(const uint8_t *raw_crop_60_bgr, float &out_openness)
    {
        out_openness = 1.0f;
        if (!session || !raw_crop_60_bgr)
        {
            return false;
        }

        eye_state_preprocess_32(raw_crop_60_bgr, input_tensor_data.data());
        return infer_raw_tensor(input_tensor_data.data(), out_openness);
    }

} // namespace Gaze

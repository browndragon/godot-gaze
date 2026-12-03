/**
 * @file ort_landmark_model.cpp
 * @brief ONNX Runtime Intel ADAS 35-Point Facial Landmark Regressor Implementation
 */
#include "ort_landmark_model.hpp"
#include "platform_ort.hpp"
#include "../core/log.hpp"
#include <vector>

namespace Gaze
{
    ORTLandmarkModel::ORTLandmarkModel(const std::string &p_model_path)
        : model_path(p_model_path), load_from_buffer(false), memory_info(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault))
    {
    }

    ORTLandmarkModel::ORTLandmarkModel(const std::vector<uint8_t> &buffer)
        : model_buffer(buffer), load_from_buffer(true), memory_info(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault))
    {
    }

    bool ORTLandmarkModel::initialize()
    {
        try
        {
            session_options.SetIntraOpNumThreads(1);
            session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_BASIC);

            if (load_from_buffer)
            {
                if (model_buffer.empty())
                {
                    log_error("ORTLandmarkModelInitFailed", "reason", "Buffer is empty");
                    return false;
                }
                session = platform_create_ort_session(get_ort_env(), model_buffer, &session_options);
            }
            else
            {
                if (model_path.empty())
                {
                    log_error("ORTLandmarkModelInitFailed", "reason", "Model path is empty");
                    return false;
                }
                session = platform_create_ort_session(get_ort_env(), model_path, &session_options);
            }

            if (!session)
            {
                log_error("ORTLandmarkModelSessionNull");
                return false;
            }

            log_info("ORTLandmarkModelInitSuccess");
            return true;
        }
        catch (const std::exception &e)
        {
            log_error("ORTLandmarkModelInitException", "what", e.what());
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

    bool ORTLandmarkModel::extract_landmarks_norm(const uint8_t *raw_crop_bgr, std::vector<GodotCameraImageVector2> &out_landmarks_norm)
    {
        out_landmarks_norm.clear();
        if (!session || !raw_crop_bgr)
        {
            return false;
        }

        if (cached_input_tensor.size() != 3 * 60 * 60)
        {
            cached_input_tensor.assign(3 * 60 * 60, 0.0f);
        }
        landmark_pack_bgr_nchw(raw_crop_bgr, cached_input_tensor.data());

        std::vector<float> raw_out;
        if (!infer_raw_tensor(cached_input_tensor.data(), raw_out))
        {
            return false;
        }

        std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> norm_pts;
        if (!landmark_decode_outputs(raw_out.data(), raw_out.size(), GazeRect(0.0f, 0.0f, 1.0f, 1.0f), 1, 1, 0.0f, norm_pts))
        {
            return false;
        }
        out_landmarks_norm.resize(norm_pts.size());
        for (size_t i = 0; i < norm_pts.size(); ++i)
        {
            out_landmarks_norm[i] = GodotCameraImageVector2(norm_pts[i].x, norm_pts[i].y);
        }
        return true;
    }

    bool ORTLandmarkModel::extract_landmarks(const uint8_t *src_data, int img_w, int img_h, const GazeRect &face_bbox, std::vector<GodotCameraImageVector2> &out_landmarks_px, float roll_hint_rad)
    {
        out_landmarks_px.clear();
        if (!session) return false;
        if (cached_input_tensor.size() != 3 * 60 * 60)
        {
            cached_input_tensor.assign(3 * 60 * 60, 0.0f);
        }

        GazeRect adj_box;
        if (!landmark_preprocess_camera_space(src_data, img_w, img_h, face_bbox, roll_hint_rad, cached_crop_60, cached_input_tensor.data(), adj_box))
        {
            return false;
        }

        std::vector<float> raw_out;
        if (!infer_raw_tensor(cached_input_tensor.data(), raw_out))
        {
            return false;
        }

        std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> temp_lm;
        if (!landmark_decode_outputs(raw_out.data(), raw_out.size(), adj_box, img_w, img_h, roll_hint_rad, temp_lm))
        {
            return false;
        }

        out_landmarks_px.resize(temp_lm.size());
        for (size_t i = 0; i < temp_lm.size(); ++i)
        {
            out_landmarks_px[i] = GodotCameraImageVector2(temp_lm[i].x, temp_lm[i].y);
        }
        return true;
    }

    bool ORTLandmarkModel::extract_landmarks(const uint8_t *src_data, int img_w, int img_h, const GazeRect &face_bbox, std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> &out_landmarks_px, float roll_hint_rad)
    {
        std::vector<GodotCameraImageVector2> temp_lm;
        if (!extract_landmarks(src_data, img_w, img_h, face_bbox, temp_lm, roll_hint_rad))
        {
            return false;
        }
        out_landmarks_px.resize(temp_lm.size());
        for (size_t i = 0; i < temp_lm.size(); ++i)
        {
            out_landmarks_px[i] = SpacedVector2<Space::GodotCameraWorkingImagePixels>(temp_lm[i].x, temp_lm[i].y);
        }
        return true;
    }

    bool ORTLandmarkModel::extract_landmarks_working_space(
        const uint8_t *src_data, int img_w, int img_h,
        const GazeRect &working_face_bbox,
        std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> &out_landmarks_working_px,
        float roll_hint_rad)
    {
        out_landmarks_working_px.clear();
        if (!session) return false;
        if (cached_input_tensor.size() != 3 * 60 * 60)
        {
            cached_input_tensor.assign(3 * 60 * 60, 0.0f);
        }

        GazeRect adj_box;
        if (!landmark_preprocess_working_space(src_data, img_w, img_h, working_face_bbox, roll_hint_rad, cached_crop_60, cached_input_tensor.data(), adj_box))
        {
            return false;
        }

        std::vector<float> raw_out;
        if (!infer_raw_tensor(cached_input_tensor.data(), raw_out))
        {
            return false;
        }

        return landmark_decode_outputs(raw_out.data(), raw_out.size(), adj_box, img_w, img_h, 0.0f, out_landmarks_working_px);
    }

} // namespace Gaze

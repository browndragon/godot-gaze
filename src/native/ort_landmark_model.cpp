/**
 * @file ort_landmark_model.cpp
 * @brief ONNX Runtime Intel ADAS 35-Point Facial Landmark Regressor Implementation
 */
#include "ort_landmark_model.hpp"
#include "platform_ort.hpp"
#include "../core/log.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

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

    void ORTLandmarkModel::preprocess_face_crop(const uint8_t *raw_crop_bgr, float *out_buffer)
    {
        // 60x60 BGR format [1, 3, 60, 60] with raw float pixel intensities [0.0, 255.0]
        constexpr int width = 60;
        constexpr int height = 60;
        constexpr int plane_size = width * height;

        float *b_plane = out_buffer;
        float *g_plane = out_buffer + plane_size;
        float *r_plane = out_buffer + 2 * plane_size;

        for (int i = 0; i < plane_size; ++i)
        {
            b_plane[i] = static_cast<float>(raw_crop_bgr[i * 3 + 0]);
            g_plane[i] = static_cast<float>(raw_crop_bgr[i * 3 + 1]);
            r_plane[i] = static_cast<float>(raw_crop_bgr[i * 3 + 2]);
        }
    }

    bool ORTLandmarkModel::extract_landmarks_norm(const uint8_t *raw_crop_bgr, std::vector<GodotCameraImageVector2> &out_landmarks_norm)
    {
        out_landmarks_norm.clear();
        if (!session || !raw_crop_bgr)
        {
            return false;
        }

        try
        {
            if (cached_input_tensor.size() != 3 * 60 * 60)
            {
                cached_input_tensor.assign(3 * 60 * 60, 0.0f);
            }
            preprocess_face_crop(raw_crop_bgr, cached_input_tensor.data());

            std::vector<int64_t> input_shape = {1, 3, 60, 60};
            Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
                memory_info, cached_input_tensor.data(), cached_input_tensor.size(),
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
            if (element_count < 70)
            {
                log_error("ORTLandmarkModelInvalidOutputShape", "element_count", static_cast<int>(element_count));
                return false;
            }

            const float *raw_output = output_tensors[0].GetTensorData<float>();
            for (int i = 0; i < 70; ++i)
            {
                if (!std::isfinite(raw_output[i]))
                {
                    log_error("ORTLandmarkModelNonFiniteOutput");
                    return false;
                }
            }
            out_landmarks_norm.resize(35);
            for (int i = 0; i < 35; ++i)
            {
                out_landmarks_norm[i] = GodotCameraImageVector2(raw_output[i * 2 + 0], raw_output[i * 2 + 1]);
            }

            return true;
        }
        catch (const std::exception &e)
        {
            log_error("ORTLandmarkModelRunException", "what", e.what());
            return false;
        }
    }

    static GazeRect adjust_bounding_box(const GazeRect &bbox)
    {
        float cx = bbox.x + bbox.width * 0.5f;
        float cy = bbox.y + bbox.height * 0.5f;
        float sz = std::max(bbox.width, bbox.height) * 1.15f;
        return GazeRect(cx - sz * 0.5f, cy - sz * 0.5f, sz, sz);
    }

    bool ORTLandmarkModel::extract_landmarks(const uint8_t *src_data, int img_w, int img_h, const GazeRect &face_bbox, std::vector<GodotCameraImageVector2> &out_landmarks_px, float roll_hint_rad)
    {
        out_landmarks_px.clear();
        if (!src_data || img_w <= 0 || img_h <= 0 || face_bbox.width < 20.0f || face_bbox.height < 20.0f)
        {
            return false;
        }

        float aspect_ratio = face_bbox.width / face_bbox.height;
        if (aspect_ratio < 0.3f || aspect_ratio > 3.0f)
        {
            return false;
        }

        GazeRect working_bbox = face_bbox;

        if (std::abs(roll_hint_rad) > 1e-4f)
        {
            float cx = face_bbox.x + face_bbox.width * 0.5f;
            float cy = face_bbox.y + face_bbox.height * 0.5f;
            GodotCameraImageVector2 rot_center = rotate_point_2d(GodotCameraImageVector2(cx, cy), -roll_hint_rad, img_w, img_h);
            working_bbox = GazeRect(rot_center.x - face_bbox.width * 0.5f, rot_center.y - face_bbox.height * 0.5f, face_bbox.width, face_bbox.height);
        }

        GazeRect adj_box = adjust_bounding_box(working_bbox);

        if (cached_crop_60.size() != 60 * 60 * 3)
        {
            cached_crop_60.assign(60 * 60 * 3, 0);
        }

        // Direct single-pass rotated sampling from src_data into 60x60 BGR (zero intermediate full-frame buffers)
        crop_and_resize_bgr_with_unroll(
            src_data, img_w, img_h,
            adj_box.x, adj_box.y, adj_box.width, adj_box.height,
            -roll_hint_rad,
            cached_crop_60.data(), 60, 60);

        std::vector<GodotCameraImageVector2> landmarks_norm;
        if (!extract_landmarks_norm(cached_crop_60.data(), landmarks_norm))
        {
            return false;
        }

        out_landmarks_px.resize(35);
        for (size_t i = 0; i < 35; ++i)
        {
            float px_x = adj_box.x + landmarks_norm[i].x * adj_box.width;
            float px_y = adj_box.y + landmarks_norm[i].y * adj_box.height;
            GodotCameraImageVector2 pt(px_x, px_y);
            if (std::abs(roll_hint_rad) > 1e-4f)
            {
                pt = rotate_point_2d(pt, roll_hint_rad, img_w, img_h);
            }
            out_landmarks_px[i] = pt;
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
        if (!src_data || img_w <= 0 || img_h <= 0 || working_face_bbox.width < 20.0f || working_face_bbox.height < 20.0f)
        {
            return false;
        }

        float aspect_ratio = working_face_bbox.width / working_face_bbox.height;
        if (aspect_ratio < 0.3f || aspect_ratio > 3.0f)
        {
            return false;
        }

        GazeRect adj_box = adjust_bounding_box(working_face_bbox);

        if (cached_crop_60.size() != 60 * 60 * 3)
        {
            cached_crop_60.assign(60 * 60 * 3, 0);
        }

        // Direct single-pass rotated sampling from src_data into 60x60 BGR
        crop_and_resize_bgr_with_unroll(
            src_data, img_w, img_h,
            adj_box.x, adj_box.y, adj_box.width, adj_box.height,
            roll_hint_rad,
            cached_crop_60.data(), 60, 60);

        std::vector<GodotCameraImageVector2> landmarks_norm;
        if (!extract_landmarks_norm(cached_crop_60.data(), landmarks_norm))
        {
            return false;
        }

        out_landmarks_working_px.resize(35);
        for (size_t i = 0; i < 35; ++i)
        {
            float px_x = adj_box.x + landmarks_norm[i].x * adj_box.width;
            float px_y = adj_box.y + landmarks_norm[i].y * adj_box.height;
            out_landmarks_working_px[i] = SpacedVector2<Space::GodotCameraWorkingImagePixels>(px_x, px_y);
        }

        return true;
    }

} // namespace Gaze

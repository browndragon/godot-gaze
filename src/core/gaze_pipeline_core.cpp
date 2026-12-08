#include "gaze_pipeline_core.hpp"
#include "face_model_geometry.hpp"
#include "sqpnp_solver.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Gaze
{

GazePipelineCore::GazePipelineCore()
    : yunet_anchors(yunet_generate_anchors(640, 640))
{
    landmark_input_tensor.assign(3 * 60 * 60, 0.0f);
    left_eye_32_tensor.assign(3 * 32 * 32, 0.0f);
    right_eye_32_tensor.assign(3 * 32 * 32, 0.0f);
    adas_left_eye_60_tensor.assign(3 * 60 * 60, 0.0f);
    adas_right_eye_60_tensor.assign(3 * 60 * 60, 0.0f);
}

void GazePipelineCore::configure_yunet(int width, int height, bool is_nhwc)
{
    if (width <= 0 || height <= 0)
    {
        return;
    }
    if (width != yunet_width || height != yunet_height || yunet_anchors.empty())
    {
        yunet_width = width;
        yunet_height = height;
        yunet_anchors = yunet_generate_anchors(width, height);
    }
    yunet_is_nhwc = is_nhwc;
}

void GazePipelineCore::reset_face_tracking()
{
    tracking_mode = PipelineTrackingMode::SEEKING;
    face_found = false;
    last_rvec = OpenCVCameraVector3(0.0, 0.0, 0.0);
    last_tvec = OpenCVCameraVector3(0.0, 0.0, 0.0);
    last_roll_hint_rad = 0.0f;
    roi_anchor_face = OpenCVFaceVector3(0.0, -12.0, 30.0);
    roi_phys_w_mm = 320.0f;
    roi_phys_h_mm = 480.0f;
}

void GazePipelineCore::reset_tracker()
{
    roll_filter.reset(0.0f);
    reset_face_tracking();
}

void GazePipelineCore::orient_sensor_frame(GazeFrameData *data)
{
    if (!data || data->camera_raw_bgr.empty() || data->camera_width <= 0 || data->camera_height <= 0)
    {
        return;
    }
    const int rot = normalize_orthogonal_roll_deg(data->camera_roll_deg);
    if (rot == 0)
    {
        return;
    }
    int out_w = data->camera_width;
    int out_h = data->camera_height;
    rotate_image_orthogonal_bgr(
        data->camera_raw_bgr.data(),
        data->camera_width,
        data->camera_height,
        data->internal_sensor_oriented_bgr,
        rot,
        out_w,
        out_h);
    data->camera_raw_bgr.swap(data->internal_sensor_oriented_bgr);
    data->camera_width = out_w;
    data->camera_height = out_h;
}

void GazePipelineCore::apply_roll_hint(GazeFrameData *data, Frame &working_frame)
{
    if (data->auto_roll_enabled)
    {
        if (std::abs(roll_filter.get_value()) < 1e-4f && std::abs(data->roll_hint_rad) > 1e-4f)
        {
            roll_filter.reset(data->roll_hint_rad);
        }
        data->roll_hint_rad = roll_filter.get_value();
    }

    Frame frame;
    frame.width = data->camera_width;
    frame.height = data->camera_height;
    frame.data = data->camera_raw_bgr.data();
    frame.timestamp = data->timestamp;

    if (tracking_mode == PipelineTrackingMode::TRACKING)
    {
        working_frame = frame;
        return;
    }

    const unsigned char *working_data = frame.data;
    if (std::abs(data->roll_hint_rad) > 1e-4f)
    {
        data->internal_rotated_frame_bgr.resize(static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height) * 3);
        rotate_image(frame.data, frame.width, frame.height, data->internal_rotated_frame_bgr.data(), +data->roll_hint_rad);
        working_data = data->internal_rotated_frame_bgr.data();
    }
    working_frame = frame;
    working_frame.data = const_cast<unsigned char *>(working_data);
}

bool GazePipelineCore::begin_frame(GazeFrameData *data, Frame &out_working_frame, bool &out_needs_yunet)
{
    out_needs_yunet = false;
    if (!data || data->camera_raw_bgr.empty() || data->camera_width <= 0 || data->camera_height <= 0)
    {
        return false;
    }

    orient_sensor_frame(data);

    if (data->camera_width != last_frame_w || data->camera_height != last_frame_h)
    {
        reset_face_tracking();
        last_frame_w = data->camera_width;
        last_frame_h = data->camera_height;
    }

    apply_roll_hint(data, out_working_frame);

    if (tracking_mode == PipelineTrackingMode::TRACKING && last_tvec.z > 50.0)
    {
        const double focal = (data->camera_focal_length_px > 0.0)
            ? data->camera_focal_length_px
            : calculate_default_focal_length(static_cast<double>(out_working_frame.width));
        const double cx = out_working_frame.width * 0.5;
        const double cy = out_working_frame.height * 0.5;

        auto R = rodrigues_to_basis<Space::OpenCVFaceModel, Space::OpenCVCamera>(last_rvec);
        OpenCVCameraVector3 p_cam = R.transform(roi_anchor_face) + last_tvec;

        const float d_roll = data->roll_hint_rad - last_roll_hint_rad;
        if (std::abs(d_roll) > 1e-4f)
        {
            const float cos_r = std::cos(d_roll);
            const float sin_r = std::sin(d_roll);
            const double rx = cos_r * p_cam.x - sin_r * p_cam.y;
            const double ry = sin_r * p_cam.x + cos_r * p_cam.y;
            p_cam.x = rx;
            p_cam.y = ry;
        }

        if (p_cam.z > 50.0)
        {
            const double u_c = (focal * p_cam.x / p_cam.z) + cx;
            const double v_c = (focal * p_cam.y / p_cam.z) + cy;
            const float box_w = static_cast<float>(roi_phys_w_mm * focal / p_cam.z);
            const float box_h = static_cast<float>(roi_phys_h_mm * focal / p_cam.z);

            data->face_bbox = GazeRect(
                static_cast<float>(u_c - box_w * 0.5),
                static_cast<float>(v_c - box_h * 0.5),
                box_w,
                box_h);
            data->face_detected = true;
            data->tracking_mode = PipelineTrackingMode::TRACKING;
            data->is_temporal_tracking = true;
            out_needs_yunet = false;
            return true;
        }

        reset_face_tracking();
    }

    data->tracking_mode = PipelineTrackingMode::SEEKING;
    data->is_temporal_tracking = false;
    out_needs_yunet = true;
    return yunet_preprocess_bgr(
        out_working_frame,
        yunet_width,
        yunet_height,
        yunet_is_nhwc,
        0.0f,
        yunet_scratch_bgr,
        yunet_input_tensor);
}

bool GazePipelineCore::apply_yunet_result(GazeFrameData *data, const YuNetResult &yunet_res, bool yunet_call_ok)
{
    if (!data)
    {
        return false;
    }
    data->face_detected = yunet_call_ok && yunet_res.face_detected;
    if (data->face_detected)
    {
        data->face_bbox = GazeRect(yunet_res.roi_x, yunet_res.roi_y, yunet_res.roi_w, yunet_res.roi_h);
        data->face_score = yunet_res.score;
    }
    else
    {
        data->face_score = 0.0f;
        reset_face_tracking();
    }
    return data->face_detected;
}

bool GazePipelineCore::prepare_landmarks(GazeFrameData *data, const Frame &working_frame, GazeRect &out_adj_box)
{
    if (!data || !data->face_detected)
    {
        if (data) data->has_landmarks_2d = false;
        return false;
    }

    if (landmark_input_tensor.size() != 3 * 60 * 60)
    {
        landmark_input_tensor.assign(3 * 60 * 60, 0.0f);
    }

    bool prep_ok = false;
    if (data->tracking_mode == PipelineTrackingMode::TRACKING)
    {
        prep_ok = landmark_preprocess_working_space(
            data->camera_raw_bgr.data(),
            data->camera_width,
            data->camera_height,
            data->face_bbox,
            data->roll_hint_rad,
            landmark_scratch_bgr,
            landmark_input_tensor.data(),
            out_adj_box);
    }
    else
    {
        prep_ok = landmark_preprocess_camera_space(
            working_frame.data,
            working_frame.width,
            working_frame.height,
            data->face_bbox,
            0.0f,
            landmark_scratch_bgr,
            landmark_input_tensor.data(),
            out_adj_box);
    }

    if (!prep_ok)
    {
        data->has_landmarks_2d = false;
        return false;
    }
    return true;
}

bool GazePipelineCore::solve_head_pose(
    GazeFrameData *data,
    const Frame &working_frame,
    OpenCVCameraVector3 &out_rvec,
    OpenCVCameraVector3 &out_tvec)
{
    if (!data->has_landmarks_2d || data->internal_landmarks_working_px.size() != 35)
    {
        return false;
    }

    const double focal = (data->camera_focal_length_px > 0.0)
        ? data->camera_focal_length_px
        : calculate_default_focal_length(static_cast<double>(working_frame.width));
    const double cx = working_frame.width * 0.5;
    const double cy = working_frame.height * 0.5;
    static const auto model_35pt = FaceModelGeometry::get_canonical_35pt_model_points();

    double squared_reproj_err = 0.0;
    const bool pnp_ok = SQPnPSolver::solve_rvec(
        model_35pt,
        data->internal_landmarks_working_px,
        focal,
        focal,
        cx,
        cy,
        out_rvec,
        out_tvec,
        &squared_reproj_err);
    if (!pnp_ok)
    {
        return false;
    }

    if (out_tvec.z < 100.0 || out_tvec.z > 2500.0)
    {
        return false;
    }

    data->landmark_rmse_px = static_cast<float>(std::sqrt(std::max(0.0, squared_reproj_err)));
    const float face_dim = std::max(data->face_bbox.width, data->face_bbox.height);
    const float normalized_rmse = (face_dim > 10.0f) ? (data->landmark_rmse_px / face_dim) : 0.06f;
    data->landmark_quality = std::clamp(1.0f - (normalized_rmse - 0.05f) / 0.15f, 0.0f, 1.0f);

    if (data->tracking_mode == PipelineTrackingMode::TRACKING)
    {
        data->face_score = data->landmark_quality;
        if (data->landmark_quality <= 0.0f)
        {
            reset_face_tracking();
            return false;
        }
    }

    data->head_transform = CoordinateConversions::opencv_pose_to_godot_camera_transform(out_tvec, out_rvec);
    data->head_translation = data->head_transform.origin;
    data->head_rotation = data->head_transform.basis.get_euler_rad();
    return true;
}

bool GazePipelineCore::finish_landmarks_and_solve_pose(
    GazeFrameData *data,
    Frame &working_frame,
    const GazeRect &adj_box,
    const float *lm_out,
    size_t lm_count,
    OpenCVCameraVector3 &out_rvec,
    OpenCVCameraVector3 &out_tvec,
    bool &out_retry_seeking)
{
    out_retry_seeking = false;
    if (!data)
    {
        return false;
    }

    const int img_w = (data->tracking_mode == PipelineTrackingMode::TRACKING) ? data->camera_width : working_frame.width;
    const int img_h = (data->tracking_mode == PipelineTrackingMode::TRACKING) ? data->camera_height : working_frame.height;

    const bool lm_ok = landmark_decode_outputs(
        lm_out,
        lm_count,
        adj_box,
        img_w,
        img_h,
        0.0f,
        data->internal_landmarks_working_px) && (data->internal_landmarks_working_px.size() == 35);
    data->has_landmarks_2d = lm_ok;

    bool pose_ok = false;
    if (lm_ok)
    {
        pose_ok = solve_head_pose(data, working_frame, out_rvec, out_tvec);
    }

    if (data->tracking_mode == PipelineTrackingMode::TRACKING && (!lm_ok || !pose_ok))
    {
        reset_face_tracking();
        if (std::abs(data->roll_hint_rad) > 1e-4f)
        {
            Frame raw_f;
            raw_f.width = data->camera_width;
            raw_f.height = data->camera_height;
            raw_f.data = data->camera_raw_bgr.data();
            raw_f.timestamp = data->timestamp;
            data->internal_rotated_frame_bgr.resize(static_cast<size_t>(raw_f.width) * static_cast<size_t>(raw_f.height) * 3);
            rotate_image(raw_f.data, raw_f.width, raw_f.height, data->internal_rotated_frame_bgr.data(), +data->roll_hint_rad);
            working_frame = raw_f;
            working_frame.data = data->internal_rotated_frame_bgr.data();
        }
        data->tracking_mode = PipelineTrackingMode::SEEKING;
        data->is_temporal_tracking = false;
        yunet_preprocess_bgr(
            working_frame,
            yunet_width,
            yunet_height,
            yunet_is_nhwc,
            0.0f,
            yunet_scratch_bgr,
            yunet_input_tensor);
        out_retry_seeking = true;
        return false;
    }

    return lm_ok && pose_ok;
}

void GazePipelineCore::extract_eye_crops(
    GazeFrameData *data,
    const Frame &working_frame,
    const OpenCVCameraVector3 &rvec,
    const OpenCVCameraVector3 &tvec)
{
    if (!data->has_landmarks_2d || data->internal_landmarks_working_px.size() != 35)
    {
        return;
    }

    const float r_cx = static_cast<float>((data->internal_landmarks_working_px[0].x + data->internal_landmarks_working_px[1].x) * 0.5);
    const float r_cy = static_cast<float>((data->internal_landmarks_working_px[0].y + data->internal_landmarks_working_px[1].y) * 0.5);
    const float r_dx = static_cast<float>(data->internal_landmarks_working_px[0].x - data->internal_landmarks_working_px[1].x);
    const float r_dy = static_cast<float>(data->internal_landmarks_working_px[0].y - data->internal_landmarks_working_px[1].y);
    const float r_w = std::sqrt(r_dx * r_dx + r_dy * r_dy);

    const float l_cx = static_cast<float>((data->internal_landmarks_working_px[2].x + data->internal_landmarks_working_px[3].x) * 0.5);
    const float l_cy = static_cast<float>((data->internal_landmarks_working_px[2].y + data->internal_landmarks_working_px[3].y) * 0.5);
    const float l_dx = static_cast<float>(data->internal_landmarks_working_px[2].x - data->internal_landmarks_working_px[3].x);
    const float l_dy = static_cast<float>(data->internal_landmarks_working_px[2].y - data->internal_landmarks_working_px[3].y);
    const float l_w = std::sqrt(l_dx * l_dx + l_dy * l_dy);

    const float r_box_sz = std::max(24.0f, r_w * 1.8f);
    const float l_box_sz = std::max(24.0f, l_w * 1.8f);
    data->right_eye_box_sz = r_box_sz;
    data->left_eye_box_sz = l_box_sz;
    data->eye_box_sz = std::max(r_box_sz, l_box_sz);

    data->eye_crops.face_detected = true;
    data->eye_crops.head_pose_translation = tvec;
    data->eye_crops.head_pose_rotation = rvec;

    SpacedBasis<Space::OpenCVFaceModel, Space::OpenCVCamera> head_rot =
        rodrigues_to_basis<Space::OpenCVFaceModel, Space::OpenCVCamera>(rvec);
    OpenCVCameraVector3 right_eye_cv = head_rot.transform(FaceModelGeometry::get_right_eye_origin_cv()) + tvec;
    OpenCVCameraVector3 left_eye_cv = head_rot.transform(FaceModelGeometry::get_left_eye_origin_cv()) + tvec;
    data->eye_crops.right_eye_center_cam = CoordinateConversions::to_godot_camera(right_eye_cv);
    data->eye_crops.left_eye_center_cam = CoordinateConversions::to_godot_camera(left_eye_cv);

    if (face_found)
    {
        crop_and_resize_bgr_with_unroll(
            data->camera_raw_bgr.data(), data->camera_width, data->camera_height,
            r_cx - r_box_sz * 0.5f, r_cy - r_box_sz * 0.5f, r_box_sz, r_box_sz,
            data->roll_hint_rad,
            data->eye_crops.right_eye_data, 60, 60);

        crop_and_resize_bgr_with_unroll(
            data->camera_raw_bgr.data(), data->camera_width, data->camera_height,
            l_cx - l_box_sz * 0.5f, l_cy - l_box_sz * 0.5f, l_box_sz, l_box_sz,
            data->roll_hint_rad,
            data->eye_crops.left_eye_data, 60, 60);
    }
    else
    {
        crop_and_resize_bgr(
            working_frame.data, working_frame.width, working_frame.height,
            r_cx - r_box_sz * 0.5f, r_cy - r_box_sz * 0.5f, r_box_sz, r_box_sz,
            data->eye_crops.right_eye_data, 60, 60);

        crop_and_resize_bgr(
            working_frame.data, working_frame.width, working_frame.height,
            l_cx - l_box_sz * 0.5f, l_cy - l_box_sz * 0.5f, l_box_sz, l_box_sz,
            data->eye_crops.left_eye_data, 60, 60);
    }

    data->has_debug_crops = false;
    if (data->capture_debug_outputs)
    {
        if (data->left_eye_buffer)
        {
            std::memcpy(data->left_eye_buffer, data->eye_crops.left_eye_data, EYE_CROP_SIZE * EYE_CROP_SIZE * 3);
            data->has_debug_crops = true;
        }
        if (data->right_eye_buffer)
        {
            std::memcpy(data->right_eye_buffer, data->eye_crops.right_eye_data, EYE_CROP_SIZE * EYE_CROP_SIZE * 3);
            data->has_debug_crops = true;
        }
        if (data->full_crop_buffer && data->full_crop_bytes >= 160 * 128 * 3)
        {
            crop_and_resize_bgr_to_rgb(
                data->camera_raw_bgr.data(), data->camera_width, data->camera_height,
                data->face_bbox.x, data->face_bbox.y, data->face_bbox.width, data->face_bbox.height,
                data->full_crop_buffer, 160, 128);
            data->has_debug_crops = true;
        }
    }
}

bool GazePipelineCore::prepare_eyes_and_gaze(
    GazeFrameData *data,
    const Frame &working_frame,
    const OpenCVCameraVector3 &rvec,
    const OpenCVCameraVector3 &tvec)
{
    if (!data || !data->has_landmarks_2d || data->internal_landmarks_working_px.size() != 35)
    {
        return false;
    }

    extract_eye_crops(data, working_frame, rvec, tvec);

    if (left_eye_32_tensor.size() != 3 * 32 * 32) left_eye_32_tensor.assign(3 * 32 * 32, 0.0f);
    if (right_eye_32_tensor.size() != 3 * 32 * 32) right_eye_32_tensor.assign(3 * 32 * 32, 0.0f);
    if (adas_left_eye_60_tensor.size() != 3 * 60 * 60) adas_left_eye_60_tensor.assign(3 * 60 * 60, 0.0f);
    if (adas_right_eye_60_tensor.size() != 3 * 60 * 60) adas_right_eye_60_tensor.assign(3 * 60 * 60, 0.0f);

    eye_state_preprocess_32(data->eye_crops.left_eye_data, left_eye_32_tensor.data());
    eye_state_preprocess_32(data->eye_crops.right_eye_data, right_eye_32_tensor.data());
    return gaze_prepare_inputs(
        data->eye_crops,
        adas_left_eye_60_tensor.data(),
        adas_right_eye_60_tensor.data(),
        head_pose_angles_deg);
}

void GazePipelineCore::unroll_to_canonical_godot_camera(GazeFrameData *data)
{
    if (!data->face_detected)
    {
        return;
    }

    data->head_transform = CoordinateConversions::godot_camera_hint_rolled_to_godot_camera(
        data->head_transform, -data->roll_hint_rad);
    data->head_translation = data->head_transform.origin;
    data->head_rotation = data->head_transform.basis.get_euler_rad();

    if (data->has_landmarks_2d && data->internal_landmarks_working_px.size() == 35)
    {
        for (size_t i = 0; i < 35; ++i)
        {
            SpacedVector2<Space::GodotCameraWorkingImagePixels> pt = data->internal_landmarks_working_px[i];
            if (std::abs(data->roll_hint_rad) > 1e-4f)
            {
                pt = rotate_point_2d(pt, -data->roll_hint_rad, data->camera_width, data->camera_height);
            }
            data->landmarks_2d_px[i * 2 + 0] = static_cast<float>(pt.x);
            data->landmarks_2d_px[i * 2 + 1] = static_cast<float>(pt.y);
        }
    }

    if (std::abs(data->roll_hint_rad) > 1e-4f)
    {
        const float cos_a = std::cos(-data->roll_hint_rad);
        const float sin_a = std::sin(-data->roll_hint_rad);
        SpacedBasis<Space::GodotCamera, Space::GodotCamera> R_roll(
            GodotCameraVector3(cos_a, -sin_a, 0.0),
            GodotCameraVector3(sin_a,  cos_a, 0.0),
            GodotCameraVector3( 0.0,   0.0, 1.0));
        if (data->gaze_success)
        {
            data->gaze_direction = R_roll.transform(data->gaze_direction).normalized();
            data->gaze_origin = R_roll.transform(data->gaze_origin);
        }
        data->eye_crops.left_eye_center_cam = R_roll.transform(data->eye_crops.left_eye_center_cam);
        data->eye_crops.right_eye_center_cam = R_roll.transform(data->eye_crops.right_eye_center_cam);
    }

    GodotCameraImageVector2 center_work(
        data->face_bbox.x + data->face_bbox.width * 0.5f,
        data->face_bbox.y + data->face_bbox.height * 0.5f);
    GodotCameraImageVector2 center_cam = center_work;
    if (std::abs(data->roll_hint_rad) > 1e-4f)
    {
        center_cam = rotate_point_2d(center_work, -data->roll_hint_rad, data->camera_width, data->camera_height);
    }
    data->face_bbox_cam = GazeRect(
        static_cast<float>(center_cam.x) - data->face_bbox.width * 0.5f,
        static_cast<float>(center_cam.y) - data->face_bbox.height * 0.5f,
        data->face_bbox.width,
        data->face_bbox.height);

    GodotCameraImageVector2 c_work[4] = {
        GodotCameraImageVector2(data->face_bbox.x, data->face_bbox.y),
        GodotCameraImageVector2(data->face_bbox.x + data->face_bbox.width, data->face_bbox.y),
        GodotCameraImageVector2(data->face_bbox.x + data->face_bbox.width, data->face_bbox.y + data->face_bbox.height),
        GodotCameraImageVector2(data->face_bbox.x, data->face_bbox.y + data->face_bbox.height)
    };
    for (int k = 0; k < 4; ++k)
    {
        GodotCameraImageVector2 pt_cam = c_work[k];
        if (std::abs(data->roll_hint_rad) > 1e-4f)
        {
            pt_cam = rotate_point_2d(pt_cam, -data->roll_hint_rad, data->camera_width, data->camera_height);
        }
        data->face_obb_cam_px[k * 2 + 0] = static_cast<float>(pt_cam.x);
        data->face_obb_cam_px[k * 2 + 1] = static_cast<float>(pt_cam.y);
    }
}

void GazePipelineCore::finish_frame(
    GazeFrameData *data,
    const Frame &working_frame,
    const OpenCVCameraVector3 &rvec,
    const OpenCVCameraVector3 &tvec,
    bool pose_succeeded,
    bool left_eye_ok,
    float left_open,
    bool right_eye_ok,
    float right_open,
    const float *gaze_out,
    size_t gaze_count)
{
    if (!data)
    {
        return;
    }

    if (pose_succeeded)
    {
        data->left_eye_openness = left_eye_ok ? left_open : 1.0f;
        data->right_eye_openness = right_eye_ok ? right_open : 1.0f;

        OpenVINOGazeVector3 raw_gaze_ov;
        if (gaze_decode_output(gaze_out, gaze_count, raw_gaze_ov))
        {
            data->gaze_success = true;
            data->gaze_direction = CoordinateConversions::to_godot_camera(raw_gaze_ov).normalized();
            data->gaze_origin = (data->eye_crops.right_eye_center_cam + data->eye_crops.left_eye_center_cam) * 0.5;
        }
        else
        {
            data->gaze_success = false;
        }

        unroll_to_canonical_godot_camera(data);
    }
    else
    {
        data->face_detected = false;
        data->gaze_success = false;
        data->face_score = 0.0f;
        data->has_debug_crops = false;
    }

    if (data->face_detected && data->has_landmarks_2d && data->internal_landmarks_working_px.size() == 35)
    {
        const double focal = (data->camera_focal_length_px > 0.0)
            ? data->camera_focal_length_px
            : calculate_default_focal_length(static_cast<double>(working_frame.width));
        const double cx = working_frame.width * 0.5;
        const double cy = working_frame.height * 0.5;

        if (data->tracking_mode == PipelineTrackingMode::SEEKING && tvec.z > 50.0)
        {
            const float cx_work = data->face_bbox.x + data->face_bbox.width * 0.5f;
            const float cy_work = data->face_bbox.y + data->face_bbox.height * 0.5f;
            const float w_work = data->face_bbox.width;
            const float h_work = data->face_bbox.height;

            auto R = rodrigues_to_basis<Space::OpenCVFaceModel, Space::OpenCVCamera>(rvec);
            OpenCVCameraVector3 p_centroid_cam = R.transform(OpenCVFaceVector3(0.0, 2.0, 40.0)) + tvec;
            const double z_face = p_centroid_cam.z;

            OpenCVCameraVector3 p_target_cam(
                (cx_work - cx) * z_face / focal,
                (cy_work - cy) * z_face / focal,
                z_face);
            roi_anchor_face = R.transposed().transform(p_target_cam - tvec);
            roi_phys_w_mm = static_cast<float>(w_work * z_face / focal);
            roi_phys_h_mm = static_cast<float>(h_work * z_face / focal);
        }

        last_rvec = rvec;
        last_tvec = tvec;
        last_roll_hint_rad = data->roll_hint_rad;
        tracking_mode = PipelineTrackingMode::TRACKING;
        face_found = true;
        data->is_temporal_tracking = true;
    }
    else
    {
        reset_face_tracking();
    }

    const float solved_roll = data->face_detected ? static_cast<float>(data->head_rotation.z) : 0.0f;
    const float conf = std::clamp((data->face_score - 0.20f) / 0.60f, 0.25f, 1.0f);
    roll_filter.update(data->face_detected, solved_roll, conf, data->timestamp);
}

void GazePipelineCore::finish_no_face(GazeFrameData *data)
{
    if (!data)
    {
        return;
    }
    data->face_detected = false;
    data->gaze_success = false;
    data->face_score = 0.0f;
    data->has_landmarks_2d = false;
    data->has_debug_crops = false;
    reset_face_tracking();
    roll_filter.update(false, 0.0f, 0.25f, data->timestamp);
}

} // namespace Gaze

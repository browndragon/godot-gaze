#include "model_codecs.hpp"
#include "log.hpp"
#include "raw_frame_sampler.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace Gaze
{

static std::vector<int> yunet_nms(
    const std::vector<GazeRect> &bboxes,
    const std::vector<float> &scores,
    float nms_thresh)
{
    std::vector<int> indices(scores.size());
    std::iota(indices.begin(), indices.end(), 0);
    std::sort(indices.begin(), indices.end(), [&scores](int a, int b) {
        return scores[a] > scores[b];
    });

    std::vector<int> keep;
    std::vector<bool> suppressed(scores.size(), false);

    for (size_t i = 0; i < indices.size(); ++i)
    {
        int idx = indices[i];
        if (suppressed[idx]) continue;
        keep.push_back(idx);

        const GazeRect &box_a = bboxes[idx];
        float area_a = box_a.area();

        for (size_t j = i + 1; j < indices.size(); ++j)
        {
            int next_idx = indices[j];
            if (suppressed[next_idx]) continue;

            const GazeRect &box_b = bboxes[next_idx];
            float inter_x0 = std::max(box_a.x, box_b.x);
            float inter_y0 = std::max(box_a.y, box_b.y);
            float inter_x1 = std::min(box_a.x + box_a.width, box_b.x + box_b.width);
            float inter_y1 = std::min(box_a.y + box_a.height, box_b.y + box_b.height);

            float inter_w = std::max(0.0f, inter_x1 - inter_x0);
            float inter_h = std::max(0.0f, inter_y1 - inter_y0);
            float inter_area = inter_w * inter_h;

            float union_area = area_a + box_b.area() - inter_area;
            float iou = (union_area > 0.0f) ? (inter_area / union_area) : 0.0f;

            if (iou > nms_thresh)
            {
                suppressed[next_idx] = true;
            }
        }
    }
    return keep;
}

std::vector<YuNetAnchor> yunet_generate_anchors(int width, int height)
{
    std::vector<YuNetAnchor> local_anchors;
    constexpr int strides[3] = {8, 16, 32};

    for (int stride : strides)
    {
        int feature_w = static_cast<int>(std::ceil(static_cast<float>(width) / stride));
        int feature_h = static_cast<int>(std::ceil(static_cast<float>(height) / stride));

        for (int i = 0; i < feature_h; ++i)
        {
            for (int j = 0; j < feature_w; ++j)
            {
                YuNetAnchor anchor;
                anchor.cx = static_cast<float>(j) * stride;
                anchor.cy = static_cast<float>(i) * stride;
                anchor.stride_x = static_cast<float>(stride);
                anchor.stride_y = static_cast<float>(stride);
                local_anchors.push_back(anchor);
            }
        }
    }
    return local_anchors;
}

bool yunet_preprocess_raw(
    const RawFrameView &view,
    double camera_roll_deg,
    double roll_unroll_rad,
    int model_w,
    int model_h,
    bool is_nhwc,
    std::vector<float> &out_tensor)
{
    if (!view.is_valid() || model_w <= 0 || model_h <= 0)
    {
        return false;
    }

    int width = 0;
    int height = 0;
    oriented_frame_size(view.width, view.height, camera_roll_deg, width, height);
    if (width < 10 || height < 10 || width > 4096 || height > 4096)
    {
        return false;
    }

    const int crop_size = std::min(width, height);
    const float crop_x0 = (width - crop_size) * 0.5f;
    const float crop_y0 = (height - crop_size) * 0.5f;

    out_tensor.resize(static_cast<size_t>(model_w) * static_cast<size_t>(model_h) * 3);
    return sample_raw_to_bgr_tensor_f32(
        view,
        camera_roll_deg,
        crop_x0,
        crop_y0,
        static_cast<float>(crop_size),
        static_cast<float>(crop_size),
        roll_unroll_rad,
        out_tensor.data(),
        model_w,
        model_h,
        is_nhwc);
}

bool yunet_preprocess_bgr(
    const Frame &frame,
    int model_w,
    int model_h,
    bool is_nhwc,
    float roll_deg,
    std::vector<uint8_t> &scratch_bgr,
    std::vector<float> &out_tensor)
{
    (void)scratch_bgr;
    const RawFrameView view = RawFrameView::from_bgr8(frame.data, frame.width, frame.height);
    const float roll_rad = roll_deg * static_cast<float>(DEG_TO_RAD);
    return yunet_preprocess_raw(view, 0.0, -roll_rad, model_w, model_h, is_nhwc, out_tensor);
}

bool yunet_decode_outputs(
    const float *const cls_ptrs[3],
    const float *const obj_ptrs[3],
    const float *const bbox_ptrs[3],
    const float *const kps_ptrs[3],
    const int num_anchors[3],
    const std::vector<YuNetAnchor> &anchors,
    int frame_w,
    int frame_h,
    int model_w,
    int model_h,
    float roll_deg,
    float score_thresh,
    float nms_thresh,
    YuNetResult &out_result)
{
    out_result = YuNetResult();
    if (!cls_ptrs || !obj_ptrs || !bbox_ptrs || !kps_ptrs || !num_anchors ||
        frame_w < 10 || frame_h < 10 || model_w <= 0 || model_h <= 0)
    {
        return false;
    }

    const int crop_size = std::min(frame_w, frame_h);
    const float crop_x0 = (frame_w - crop_size) * 0.5f;
    const float crop_y0 = (frame_h - crop_size) * 0.5f;
    const float scale = static_cast<float>(model_w) / static_cast<float>(crop_size);
    const float roll_rad = roll_deg * static_cast<float>(DEG_TO_RAD);

    std::vector<GazeRect> candidate_bboxes;
    std::vector<float> candidate_scores;
    std::vector<std::vector<GodotCameraImageVector2>> candidate_landmarks;

    int anchor_offset = 0;
    for (int s = 0; s < 3; ++s)
    {
        const int num_anchors_s = num_anchors[s];
        const float *cls_data = cls_ptrs[s];
        const float *obj_data = obj_ptrs[s];
        const float *bbox_data = bbox_ptrs[s];
        const float *kps_data = kps_ptrs[s];

        if (!cls_data || !obj_data || !bbox_data || !kps_data || num_anchors_s < 0)
        {
            return false;
        }

        for (int idx = 0; idx < num_anchors_s; ++idx)
        {
            const float score = cls_data[idx] * obj_data[idx];
            if (score > score_thresh)
            {
                const int global_idx = anchor_offset + idx;
                if (global_idx >= static_cast<int>(anchors.size())) continue;

                const auto &anc = anchors[global_idx];

                const float cx = bbox_data[idx * 4 + 0] * anc.stride_x + anc.cx;
                const float cy = bbox_data[idx * 4 + 1] * anc.stride_y + anc.cy;
                const float w = std::exp(bbox_data[idx * 4 + 2]) * anc.stride_x;
                const float h = std::exp(bbox_data[idx * 4 + 3]) * anc.stride_y;

                const float x_left = cx - w / 2.0f;
                const float y_top = cy - h / 2.0f;

                GodotCameraImageVector2 c1_crop(x_left / scale + crop_x0, y_top / scale + crop_y0);
                GodotCameraImageVector2 c2_crop((x_left + w) / scale + crop_x0, y_top / scale + crop_y0);
                GodotCameraImageVector2 c3_crop((x_left + w) / scale + crop_x0, (y_top + h) / scale + crop_y0);
                GodotCameraImageVector2 c4_crop(x_left / scale + crop_x0, (y_top + h) / scale + crop_y0);

                GodotCameraImageVector2 c1_orig = rotate_point_2d(c1_crop, roll_rad, frame_w, frame_h);
                GodotCameraImageVector2 c2_orig = rotate_point_2d(c2_crop, roll_rad, frame_w, frame_h);
                GodotCameraImageVector2 c3_orig = rotate_point_2d(c3_crop, roll_rad, frame_w, frame_h);
                GodotCameraImageVector2 c4_orig = rotate_point_2d(c4_crop, roll_rad, frame_w, frame_h);

                const float orig_xmin = std::min({static_cast<float>(c1_orig.x), static_cast<float>(c2_orig.x), static_cast<float>(c3_orig.x), static_cast<float>(c4_orig.x)});
                const float orig_ymin = std::min({static_cast<float>(c1_orig.y), static_cast<float>(c2_orig.y), static_cast<float>(c3_orig.y), static_cast<float>(c4_orig.y)});
                const float orig_xmax = std::max({static_cast<float>(c1_orig.x), static_cast<float>(c2_orig.x), static_cast<float>(c3_orig.x), static_cast<float>(c4_orig.x)});
                const float orig_ymax = std::max({static_cast<float>(c1_orig.y), static_cast<float>(c2_orig.y), static_cast<float>(c3_orig.y), static_cast<float>(c4_orig.y)});

                std::vector<GodotCameraImageVector2> ldm(5);
                for (int j = 0; j < 5; ++j)
                {
                    const float kx = kps_data[idx * 10 + j * 2 + 0] * anc.stride_x + anc.cx;
                    const float ky = kps_data[idx * 10 + j * 2 + 1] * anc.stride_y + anc.cy;

                    const float crop_kx = kx / scale + crop_x0;
                    const float crop_ky = ky / scale + crop_y0;

                    ldm[j] = rotate_point_2d(GodotCameraImageVector2(crop_kx, crop_ky), roll_rad, frame_w, frame_h);
                }

                candidate_bboxes.push_back(GazeRect(orig_xmin, orig_ymin, orig_xmax - orig_xmin, orig_ymax - orig_ymin));
                candidate_scores.push_back(score);
                candidate_landmarks.push_back(std::move(ldm));
            }
        }
        anchor_offset += num_anchors_s;
    }

    if (candidate_bboxes.empty())
    {
        return true;
    }

    std::vector<int> keep_indices = yunet_nms(candidate_bboxes, candidate_scores, nms_thresh);
    if (keep_indices.empty())
    {
        return true;
    }

    int best_idx = keep_indices[0];
    float best_score = candidate_scores[best_idx];
    for (size_t i = 1; i < keep_indices.size(); ++i)
    {
        const int idx = keep_indices[i];
        if (candidate_scores[idx] > best_score)
        {
            best_score = candidate_scores[idx];
            best_idx = idx;
        }
    }

    const GazeRect &best_box = candidate_bboxes[best_idx];
    const std::vector<GodotCameraImageVector2> &ldm = candidate_landmarks[best_idx];

    out_result.face_detected = true;
    out_result.score = best_score;
    out_result.roi_x = best_box.x;
    out_result.roi_y = best_box.y;
    out_result.roi_w = best_box.width;
    out_result.roi_h = best_box.height;

    out_result.right_eye_px = ldm[0];
    out_result.left_eye_px = ldm[1];
    out_result.nose_tip_px = ldm[2];
    out_result.mouth_right_px = ldm[3];
    out_result.mouth_left_px = ldm[4];
    return true;
}

GazeRect landmark_adjust_bbox(const GazeRect &bbox)
{
    const float cx = bbox.x + bbox.width * 0.5f;
    const float cy = bbox.y + bbox.height * 0.5f;
    const float sz = std::max(bbox.width, bbox.height) * 1.15f;
    return GazeRect(cx - sz * 0.5f, cy - sz * 0.5f, sz, sz);
}

void landmark_pack_bgr_nchw(const uint8_t *raw_crop_60_bgr, float *out_tensor_3x60x60)
{
    constexpr int width = 60;
    constexpr int height = 60;
    constexpr int plane_size = width * height;

    float *b_plane = out_tensor_3x60x60;
    float *g_plane = out_tensor_3x60x60 + plane_size;
    float *r_plane = out_tensor_3x60x60 + 2 * plane_size;

    for (int i = 0; i < plane_size; ++i)
    {
        b_plane[i] = static_cast<float>(raw_crop_60_bgr[i * 3 + 0]);
        g_plane[i] = static_cast<float>(raw_crop_60_bgr[i * 3 + 1]);
        r_plane[i] = static_cast<float>(raw_crop_60_bgr[i * 3 + 2]);
    }
}

static bool validate_face_crop_geometry(int img_w, int img_h, const GazeRect &bbox)
{
    if (img_w <= 0 || img_h <= 0 || bbox.width < 20.0f || bbox.height < 20.0f)
    {
        return false;
    }
    const float aspect_ratio = bbox.width / bbox.height;
    return aspect_ratio >= 0.3f && aspect_ratio <= 3.0f;
}

bool landmark_preprocess_raw(
    const RawFrameView &view,
    double camera_roll_deg,
    const GazeRect &working_face_bbox,
    double roll_unroll_rad,
    float *out_tensor_3x60x60,
    GazeRect &out_adj_box)
{
    int img_w = 0;
    int img_h = 0;
    oriented_frame_size(view.width, view.height, camera_roll_deg, img_w, img_h);
    if (!view.is_valid() || !out_tensor_3x60x60 || !validate_face_crop_geometry(img_w, img_h, working_face_bbox))
    {
        return false;
    }

    out_adj_box = landmark_adjust_bbox(working_face_bbox);
    return sample_raw_to_bgr_tensor_f32(
        view,
        camera_roll_deg,
        out_adj_box.x,
        out_adj_box.y,
        out_adj_box.width,
        out_adj_box.height,
        roll_unroll_rad,
        out_tensor_3x60x60,
        60,
        60,
        false);
}

bool landmark_preprocess_camera_space(
    const uint8_t *src_bgr,
    int img_w,
    int img_h,
    const GazeRect &face_bbox,
    float roll_hint_rad,
    std::vector<uint8_t> &scratch_crop_60,
    float *out_tensor_3x60x60,
    GazeRect &out_adj_box)
{
    if (!src_bgr || !out_tensor_3x60x60 || !validate_face_crop_geometry(img_w, img_h, face_bbox))
    {
        return false;
    }

    GazeRect working_bbox = face_bbox;
    if (std::abs(roll_hint_rad) > 1e-4f)
    {
        const float cx = face_bbox.x + face_bbox.width * 0.5f;
        const float cy = face_bbox.y + face_bbox.height * 0.5f;
        GodotCameraImageVector2 rot_center = rotate_point_2d(
            GodotCameraImageVector2(cx, cy), -roll_hint_rad, img_w, img_h);
        working_bbox = GazeRect(
            static_cast<float>(rot_center.x) - face_bbox.width * 0.5f,
            static_cast<float>(rot_center.y) - face_bbox.height * 0.5f,
            face_bbox.width,
            face_bbox.height);
    }

    out_adj_box = landmark_adjust_bbox(working_bbox);
    scratch_crop_60.resize(60 * 60 * 3);

    crop_and_resize_bgr_with_unroll(
        src_bgr, img_w, img_h,
        out_adj_box.x, out_adj_box.y, out_adj_box.width, out_adj_box.height,
        -roll_hint_rad,
        scratch_crop_60.data(), 60, 60);

    landmark_pack_bgr_nchw(scratch_crop_60.data(), out_tensor_3x60x60);
    return true;
}

bool landmark_preprocess_working_space(
    const uint8_t *src_bgr,
    int img_w,
    int img_h,
    const GazeRect &working_face_bbox,
    float roll_hint_rad,
    std::vector<uint8_t> &scratch_crop_60,
    float *out_tensor_3x60x60,
    GazeRect &out_adj_box)
{
    if (!src_bgr || !out_tensor_3x60x60 || !validate_face_crop_geometry(img_w, img_h, working_face_bbox))
    {
        return false;
    }

    out_adj_box = landmark_adjust_bbox(working_face_bbox);
    scratch_crop_60.resize(60 * 60 * 3);

    crop_and_resize_bgr_with_unroll(
        src_bgr, img_w, img_h,
        out_adj_box.x, out_adj_box.y, out_adj_box.width, out_adj_box.height,
        roll_hint_rad,
        scratch_crop_60.data(), 60, 60);

    landmark_pack_bgr_nchw(scratch_crop_60.data(), out_tensor_3x60x60);
    return true;
}

bool landmark_decode_outputs(
    const float *raw_output,
    size_t count,
    const GazeRect &adj_box,
    int img_w,
    int img_h,
    float unroll_rad,
    std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> &out_landmarks)
{
    out_landmarks.clear();
    if (!raw_output || count < 70)
    {
        if (raw_output != nullptr)
        {
            log_error("ORTLandmarkModelInvalidOutputShape", "element_count", static_cast<int>(count));
        }
        return false;
    }

    for (size_t i = 0; i < 70; ++i)
    {
        if (!std::isfinite(raw_output[i]))
        {
            log_error("ORTLandmarkModelNonFiniteOutput");
            return false;
        }
    }

    out_landmarks.resize(35);
    const bool apply_unroll = std::abs(unroll_rad) > 1e-4f;
    for (size_t i = 0; i < 35; ++i)
    {
        const float px_x = adj_box.x + raw_output[i * 2 + 0] * adj_box.width;
        const float px_y = adj_box.y + raw_output[i * 2 + 1] * adj_box.height;
        GodotCameraImageVector2 pt(px_x, px_y);
        if (apply_unroll)
        {
            pt = rotate_point_2d(pt, unroll_rad, img_w, img_h);
        }
        out_landmarks[i] = SpacedVector2<Space::GodotCameraWorkingImagePixels>(pt.x, pt.y);
    }
    return true;
}

void eye_state_preprocess_32(const uint8_t *raw_crop_60_bgr, float *out_tensor_3x32x32)
{
    constexpr int dst_w = 32;
    constexpr int dst_h = 32;
    constexpr int src_w = 60;
    constexpr int src_h = 60;
    constexpr int plane_size = dst_w * dst_h;

    float *b_plane = out_tensor_3x32x32;
    float *g_plane = out_tensor_3x32x32 + plane_size;
    float *r_plane = out_tensor_3x32x32 + 2 * plane_size;

    const float scale_x = static_cast<float>(src_w) / dst_w;
    const float scale_y = static_cast<float>(src_h) / dst_h;

    for (int y = 0; y < dst_h; ++y)
    {
        float src_y = (y + 0.5f) * scale_y - 0.5f;
        src_y = std::max(0.0f, std::min(src_y, static_cast<float>(src_h - 1)));
        const int y0 = static_cast<int>(std::floor(src_y));
        const int y1 = std::min(y0 + 1, src_h - 1);
        const float dy = src_y - y0;

        for (int x = 0; x < dst_w; ++x)
        {
            float src_x = (x + 0.5f) * scale_x - 0.5f;
            src_x = std::max(0.0f, std::min(src_x, static_cast<float>(src_w - 1)));
            const int x0 = static_cast<int>(std::floor(src_x));
            const int x1 = std::min(x0 + 1, src_w - 1);
            const float dx = src_x - x0;

            const int dst_idx = y * dst_w + x;
            for (int c = 0; c < 3; ++c)
            {
                const float p00 = raw_crop_60_bgr[(y0 * src_w + x0) * 3 + c];
                const float p10 = raw_crop_60_bgr[(y0 * src_w + x1) * 3 + c];
                const float p01 = raw_crop_60_bgr[(y1 * src_w + x0) * 3 + c];
                const float p11 = raw_crop_60_bgr[(y1 * src_w + x1) * 3 + c];

                const float val = (1.0f - dx) * (1.0f - dy) * p00 +
                                  dx * (1.0f - dy) * p10 +
                                  (1.0f - dx) * dy * p01 +
                                  dx * dy * p11;

                const float norm_val = (val - 127.0f) / 255.0f;
                if (c == 0) b_plane[dst_idx] = norm_val;
                else if (c == 1) g_plane[dst_idx] = norm_val;
                else if (c == 2) r_plane[dst_idx] = norm_val;
            }
        }
    }
}

bool eye_state_decode_output(const float *raw_output, size_t count, float &out_openness)
{
    out_openness = 1.0f;
    if (!raw_output || count < 2)
    {
        if (raw_output != nullptr)
        {
            log_error("ORTEyeStateModelInvalidOutputShape", "element_count", static_cast<int>(count));
        }
        return false;
    }

    const float open_score = raw_output[1];
    if (!std::isfinite(open_score))
    {
        log_error("ORTEyeStateModelNonFiniteOutput");
        return false;
    }
    out_openness = std::clamp(open_score, 0.0f, 1.0f);
    return true;
}

void gaze_preprocess_eye_crop(const uint8_t *raw_crop_60_bgr, float *out_tensor_3x60x60)
{
    constexpr int channel_size = EyeCrops::EYE_CROP_WIDTH * EyeCrops::EYE_CROP_HEIGHT;
    for (int i = 0; i < channel_size; ++i)
    {
        out_tensor_3x60x60[i] = static_cast<float>(raw_crop_60_bgr[3 * i + 0]);
        out_tensor_3x60x60[channel_size + i] = static_cast<float>(raw_crop_60_bgr[3 * i + 1]);
        out_tensor_3x60x60[2 * channel_size + i] = static_cast<float>(raw_crop_60_bgr[3 * i + 2]);
    }
}

bool gaze_compute_head_pose_angles_deg(const OpenCVCameraVector3 &head_rvec, float out_angles_deg[3])
{
    if (!out_angles_deg ||
        !std::isfinite(head_rvec.x) || !std::isfinite(head_rvec.y) || !std::isfinite(head_rvec.z))
    {
        return false;
    }
    SpacedVector3<Space::OpenCVCamera> openvino_angles =
        CoordinateConversions::opencv_head_pose_to_openvino_angles_deg(head_rvec);
    out_angles_deg[0] = static_cast<float>(openvino_angles.x);
    out_angles_deg[1] = static_cast<float>(openvino_angles.y);
    out_angles_deg[2] = static_cast<float>(openvino_angles.z);
    return true;
}

bool gaze_prepare_inputs(
    const EyeCrops &crops,
    float *out_left_eye_3x60x60,
    float *out_right_eye_3x60x60,
    float out_angles_deg[3])
{
    if (!out_left_eye_3x60x60 || !out_right_eye_3x60x60 || !out_angles_deg)
    {
        return false;
    }
    if (!gaze_compute_head_pose_angles_deg(crops.head_pose_rotation, out_angles_deg))
    {
        return false;
    }
    // ADAS "left_eye_image" = image-left (right_eye_data), "right_eye_image" = image-right (left_eye_data).
    gaze_preprocess_eye_crop(crops.right_eye_data, out_left_eye_3x60x60);
    gaze_preprocess_eye_crop(crops.left_eye_data, out_right_eye_3x60x60);
    return true;
}

bool gaze_decode_output(
    const float *raw_output,
    size_t count,
    OpenVINOGazeVector3 &out_gaze_dir_openvino)
{
    if (!raw_output)
    {
        return false;
    }
    if (count == 2)
    {
        if (!std::isfinite(raw_output[0]) || !std::isfinite(raw_output[1]))
        {
            return false;
        }
        const double pitch = raw_output[0];
        const double yaw = raw_output[1];
        const double cos_pitch = std::cos(pitch);
        const double dx = std::sin(yaw) * cos_pitch;
        const double dy = std::sin(pitch);
        const double dz = std::cos(yaw) * cos_pitch;
        out_gaze_dir_openvino = OpenVINOGazeVector3(dx, -dy, dz).normalized();
        return out_gaze_dir_openvino.is_finite();
    }
    if (count == 3)
    {
        if (!std::isfinite(raw_output[0]) || !std::isfinite(raw_output[1]) || !std::isfinite(raw_output[2]))
        {
            return false;
        }
        out_gaze_dir_openvino = OpenVINOGazeVector3(raw_output[0], raw_output[1], raw_output[2]).normalized();
        return out_gaze_dir_openvino.is_finite();
    }
    return false;
}

} // namespace Gaze

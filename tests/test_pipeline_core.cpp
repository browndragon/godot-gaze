/**
 * @file test_pipeline_core.cpp
 * @brief Unit tests for pure-C++ model_codecs and GazePipelineCore state machine.
 */

#include "doctest.h"
#include "model_codecs.hpp"
#include "raw_frame_sampler.hpp"
#include "gaze_pipeline_core.hpp"
#include "gaze_tracking_pipeline.hpp"
#include "face_model_geometry.hpp"
#include "test_utils.hpp"
#include <cmath>
#include <limits>
#include <vector>

using namespace Gaze;
using GazeTest::file_exists;
using GazeTest::load_test_image;
using GazeTest::TestImage;

static std::string find_core_model_path(const std::string &rel) {
    if (file_exists(rel)) return rel;
    std::string p1 = "../" + rel;
    if (file_exists(p1)) return p1;
    std::string p2 = "../../" + rel;
    if (file_exists(p2)) return p2;
    return rel;
}

TEST_CASE("ModelCodecs: YuNet Anchor Generation and Decoding") {
    std::vector<YuNetAnchor> anchors = yunet_generate_anchors(640, 640);
    // Stride 8 (80x80=6400) + Stride 16 (40x40=1600) + Stride 32 (20x20=400) = 8400
    REQUIRE(anchors.size() == 8400);
    CHECK(anchors[0].cx == doctest::Approx(0.0f));
    CHECK(anchors[0].cy == doctest::Approx(0.0f));
    CHECK(anchors[0].stride_x == doctest::Approx(8.0f));
    CHECK(anchors[8399].stride_x == doctest::Approx(32.0f));

    // Construct synthetic stride outputs for 1 detection at stride-8 anchor (20, 20) -> pixel (160, 160)
    std::vector<float> cls8(6400, 0.0f), obj8(6400, 0.0f), bbox8(6400 * 4, 0.0f), kps8(6400 * 10, 0.0f);
    std::vector<float> cls16(1600, 0.0f), obj16(1600, 0.0f), bbox16(1600 * 4, 0.0f), kps16(1600 * 10, 0.0f);
    std::vector<float> cls32(400, 0.0f), obj32(400, 0.0f), bbox32(400 * 4, 0.0f), kps32(400 * 10, 0.0f);

    const int anchor_idx = 20 * 80 + 20;
    cls8[anchor_idx] = 0.95f;
    obj8[anchor_idx] = 0.90f;
    bbox8[anchor_idx * 4 + 0] = 0.0f;
    bbox8[anchor_idx * 4 + 1] = 0.0f;
    bbox8[anchor_idx * 4 + 2] = std::log(10.0f); // w = 10 * 8 = 80px in 640x640 crop
    bbox8[anchor_idx * 4 + 3] = std::log(10.0f); // h = 10 * 8 = 80px in 640x640 crop
    for (int k = 0; k < 5; ++k) {
        kps8[anchor_idx * 10 + k * 2 + 0] = static_cast<float>(k - 2);
        kps8[anchor_idx * 10 + k * 2 + 1] = 0.0f;
    }

    const float *cls_ptrs[3] = {cls8.data(), cls16.data(), cls32.data()};
    const float *obj_ptrs[3] = {obj8.data(), obj16.data(), obj32.data()};
    const float *bbox_ptrs[3] = {bbox8.data(), bbox16.data(), bbox32.data()};
    const float *kps_ptrs[3] = {kps8.data(), kps16.data(), kps32.data()};
    const int counts[3] = {6400, 1600, 400};

    YuNetResult res;
    bool ok = yunet_decode_outputs(
        cls_ptrs, obj_ptrs, bbox_ptrs, kps_ptrs, counts, anchors,
        640, 640, 640, 0.0f, 0.25f, 0.3f, res
    );
    REQUIRE(ok == true);
    CHECK(res.face_detected == true);
    CHECK(res.score == doctest::Approx(0.95f * 0.90f));
    CHECK(res.roi_w == doctest::Approx(80.0f));
    CHECK(res.roi_h == doctest::Approx(80.0f));
    CHECK(res.nose_tip_px.x == doctest::Approx(160.0));
    CHECK(res.nose_tip_px.y == doctest::Approx(160.0));
}

TEST_CASE("ModelCodecs: EyeState Normalization, Finiteness, and Gaze Vector Decoding") {
    std::vector<uint8_t> solid_crop(60 * 60 * 3, 0);
    for (size_t i = 0; i < 60 * 60; ++i) {
        solid_crop[i * 3 + 0] = 0;   // B
        solid_crop[i * 3 + 1] = 127; // G
        solid_crop[i * 3 + 2] = 255; // R
    }
    std::vector<float> tensor_60(3 * 60 * 60, 0.0f);
    REQUIRE(sample_raw_to_bgr_tensor_f32(
        RawFrameView::from_bgr8(solid_crop.data(), 60, 60),
        0.0, 0.0f, 0.0f, 60.0f, 60.0f, 0.0, tensor_60.data(), 60, 60, false));
    std::vector<float> tensor(3 * 32 * 32, 0.0f);
    downsample_nchw_60_to_eye_state_32(tensor_60.data(), tensor.data());
    CHECK(tensor[0] == doctest::Approx(-127.0f / 255.0f).epsilon(1e-4));
    CHECK(tensor[1024] == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(tensor[2048] == doctest::Approx((255.0f - 127.0f) / 255.0f).epsilon(1e-4));

    float openness = -1.0f;
    float open_logits[2] = {0.1f, 0.92f};
    CHECK(eye_state_decode_output(open_logits, 2, openness) == true);
    CHECK(openness == doctest::Approx(0.92f));

    float nan_logits[2] = {0.5f, std::numeric_limits<float>::quiet_NaN()};
    CHECK(eye_state_decode_output(nan_logits, 2, openness) == false);

    float short_logits[1] = {0.5f};
    CHECK(eye_state_decode_output(short_logits, 1, openness) == false);

    float gaze_vec[3] = {0.3f, -0.4f, -0.5f};
    OpenVINOGazeVector3 dir;
    CHECK(gaze_decode_output(gaze_vec, 3, dir) == true);
    CHECK(dir.length() == doctest::Approx(1.0).epsilon(1e-5));
    CHECK(gaze_decode_output(gaze_vec, 1, dir) == false);
}

TEST_CASE("ModelCodecs: Landmark Validation and Coordinate Unmapping") {
    std::vector<float> lm_out(70, 0.5f);
    std::vector<SpacedVector2<Space::GodotCameraWorkingImagePixels>> out_pts;
    GazeRect adj(100.0f, 50.0f, 200.0f, 200.0f);
    REQUIRE(landmark_decode_outputs(lm_out.data(), lm_out.size(), adj, 640, 480, 0.0f, out_pts) == true);
    REQUIRE(out_pts.size() == 35);
    CHECK(out_pts[0].x == doctest::Approx(200.0));
    CHECK(out_pts[0].y == doctest::Approx(150.0));

    lm_out[17] = std::numeric_limits<float>::infinity();
    CHECK(landmark_decode_outputs(lm_out.data(), lm_out.size(), adj, 640, 480, 0.0f, out_pts) == false);
    CHECK(landmark_decode_outputs(lm_out.data(), 68, adj, 640, 480, 0.0f, out_pts) == false);
}

TEST_CASE("GazePipelineCore: Step State Machine SEEKING -> TRACKING -> Loss Recovery") {
    GazePipelineCore core;
    std::vector<uint8_t> frame1_bgr(640 * 480 * 3, 128);
    GazeFrameData frame1;
    frame1.set_cpu_frame(frame1_bgr.data(), 640, 480, PixelFormat::BGR8, 0.033);
    frame1.camera_focal_length_px = get_focal_length_px(640.0, DEFAULT_CAMERA_FOV_DEGREES);

    bool needs_yunet = false;
    REQUIRE(core.begin_frame(&frame1, needs_yunet) == true);
    CHECK(needs_yunet == true);
    CHECK(frame1.tracking_mode == PipelineTrackingMode::SEEKING);

    // Apply synthetic YuNet detection
    YuNetResult yres;
    yres.face_detected = true;
    yres.score = 0.92f;
    yres.roi_x = 220.0f;
    yres.roi_y = 140.0f;
    yres.roi_w = 200.0f;
    yres.roi_h = 200.0f;
    core.apply_yunet_result(&frame1, yres);

    GazeRect adj_box;
    REQUIRE(core.prepare_landmarks(&frame1, adj_box) == true);
    CHECK(core.get_landmark_input_tensor().size() == 3 * 60 * 60);

    // Generate clean 2D projections of the canonical 35pt model at (0, 0, 550mm)
    static const auto model_35 = FaceModelGeometry::get_canonical_35pt_model_points();
    double fx = frame1.camera_focal_length_px;
    double cx = 320.0;
    double cy = 240.0;
    std::vector<float> lm_norm(70, 0.0f);
    for (size_t i = 0; i < 35; ++i) {
        double u = fx * (model_35[i].x / (model_35[i].z + 550.0)) + cx;
        double v = fx * (model_35[i].y / (model_35[i].z + 550.0)) + cy;
        lm_norm[i * 2 + 0] = static_cast<float>((u - adj_box.x) / adj_box.width);
        lm_norm[i * 2 + 1] = static_cast<float>((v - adj_box.y) / adj_box.height);
    }

    OpenCVCameraVector3 rvec, tvec;
    bool retry_seeking = false;
    bool pose_ok = core.finish_landmarks_and_solve_pose(
        &frame1, adj_box, lm_norm.data(), lm_norm.size(), rvec, tvec, retry_seeking
    );
    REQUIRE(pose_ok == true);
    CHECK(retry_seeking == false);
    CHECK(tvec.z == doctest::Approx(550.0).epsilon(5.0));

    core.prepare_eyes_and_gaze(&frame1, rvec, tvec);
    float gaze_out[3] = {0.0f, 0.0f, -1.0f};
    core.finish_frame(&frame1, rvec, tvec, true, true, 0.90f, true, 0.85f, gaze_out, 3);
    CHECK(frame1.face_detected == true);
    CHECK(frame1.gaze_success == true);
    CHECK(core.get_tracking_mode() == PipelineTrackingMode::TRACKING);

    // Frame 2: should enter TRACKING mode without needing YuNet
    GazeFrameData frame2;
    frame2.set_cpu_frame(frame1_bgr.data(), 640, 480, PixelFormat::BGR8, 0.066);
    frame2.camera_focal_length_px = frame1.camera_focal_length_px;

    needs_yunet = true;
    REQUIRE(core.begin_frame(&frame2, needs_yunet) == true);
    CHECK(needs_yunet == false);
    CHECK(frame2.tracking_mode == PipelineTrackingMode::TRACKING);

    // Simulate landmark failure in TRACKING mode -> must request SEEKING retry
    GazeRect adj_box2;
    REQUIRE(core.prepare_landmarks(&frame2, adj_box2) == true);
    pose_ok = core.finish_landmarks_and_solve_pose(
        &frame2, adj_box2, nullptr, 0, rvec, tvec, retry_seeking
    );
    CHECK(pose_ok == false);
    CHECK(retry_seeking == true);
    CHECK(core.get_tracking_mode() == PipelineTrackingMode::SEEKING);

    // Finish as no-face after failed fallback
    core.finish_no_face(&frame2);
    CHECK(frame2.face_detected == false);
    CHECK(frame2.gaze_success == false);
}

TEST_CASE("GazePipelineCore: Gating Debug Preview and Eye/Face Crop Exports") {
    GazePipelineCore core;
    std::vector<uint8_t> solid_bgr(640 * 480 * 3, 180);
    GazeFrameData data;
    data.set_cpu_frame(solid_bgr.data(), 640, 480, PixelFormat::BGR8, 0.033);
    data.camera_focal_length_px = get_focal_length_px(640.0, DEFAULT_CAMERA_FOV_DEGREES);

    std::vector<uint8_t> left_buf(EYE_CROP_BYTES, 0x5A);
    std::vector<uint8_t> right_buf(EYE_CROP_BYTES, 0x5A);
    data.left_eye_buffer = left_buf.data();
    data.right_eye_buffer = right_buf.data();

    // 1. capture_debug_outputs == false -> preview & crop buffers untouched
    data.capture_debug_outputs = false;
    bool needs_yunet = false;
    REQUIRE(core.begin_frame(&data, needs_yunet) == true);
    CHECK(data.has_debug_preview == false);
    CHECK(data.debug_preview_rgb.empty());

    YuNetResult yres;
    yres.face_detected = true;
    yres.score = 0.92f;
    yres.roi_x = 220.0f;
    yres.roi_y = 140.0f;
    yres.roi_w = 200.0f;
    yres.roi_h = 200.0f;
    core.apply_yunet_result(&data, yres);

    GazeRect adj_box;
    REQUIRE(core.prepare_landmarks(&data, adj_box) == true);
    static const auto model_35 = FaceModelGeometry::get_canonical_35pt_model_points();
    double fx = data.camera_focal_length_px;
    std::vector<float> lm_norm(70, 0.0f);
    for (size_t i = 0; i < 35; ++i) {
        double u = fx * (model_35[i].x / (model_35[i].z + 550.0)) + 320.0;
        double v = fx * (model_35[i].y / (model_35[i].z + 550.0)) + 240.0;
        lm_norm[i * 2 + 0] = static_cast<float>((u - adj_box.x) / adj_box.width);
        lm_norm[i * 2 + 1] = static_cast<float>((v - adj_box.y) / adj_box.height);
    }
    OpenCVCameraVector3 rvec, tvec;
    bool retry_seeking = false;
    REQUIRE(core.finish_landmarks_and_solve_pose(&data, adj_box, lm_norm.data(), lm_norm.size(), rvec, tvec, retry_seeking) == true);

    REQUIRE(core.prepare_eyes_and_gaze(&data, rvec, tvec) == true);
    CHECK(data.has_debug_crops == false);
    CHECK(left_buf[0] == 0x5A);
    CHECK(right_buf[0] == 0x5A);

    // 2. capture_debug_outputs == true -> preview and crop buffers overwritten
    data.capture_debug_outputs = true;
    REQUIRE(core.begin_frame(&data, needs_yunet) == true);
    CHECK(data.has_debug_preview == true);
    CHECK(data.debug_preview_width == 320);
    CHECK(data.debug_preview_height == 240);
    REQUIRE(data.debug_preview_rgb.size() == 320 * 240 * 3);
    CHECK(data.debug_preview_rgb[0] == 180);

    core.apply_yunet_result(&data, yres);
    REQUIRE(core.prepare_landmarks(&data, adj_box) == true);
    REQUIRE(core.finish_landmarks_and_solve_pose(&data, adj_box, lm_norm.data(), lm_norm.size(), rvec, tvec, retry_seeking) == true);
    REQUIRE(core.prepare_eyes_and_gaze(&data, rvec, tvec) == true);
    CHECK(data.has_debug_crops == true);
    CHECK(left_buf[0] == 180);
    CHECK(right_buf[0] == 180);
}

TEST_CASE("GazeTrackingPipeline Integrated Sequential Multi-Frame Tracking Parity") {
    std::string yunet_path = find_core_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = find_core_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = find_core_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = find_core_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    REQUIRE(file_exists(yunet_path));
    REQUIRE(file_exists(gaze_path));
    REQUIRE(file_exists(eye_state_path));
    REQUIRE(file_exists(lm_path));

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage center_img = load_test_image("tests/resources/self_center.jpg");
    REQUIRE(center_img.valid());

    // Frame 1 (SEEKING)
    GazeFrameData d1;
    d1.set_cpu_frame(center_img.data.data(), center_img.width, center_img.height, PixelFormat::BGR8, 0.033);
    pipeline.process_frame_synchronous(&d1);
    REQUIRE(d1.face_detected == true);
    REQUIRE(d1.gaze_success == true);
    CHECK(d1.tracking_mode == PipelineTrackingMode::SEEKING);

    // Frame 2 (TRACKING reuse)
    GazeFrameData d2;
    d2.set_cpu_frame(center_img.data.data(), center_img.width, center_img.height, PixelFormat::BGR8, 0.066);
    pipeline.process_frame_synchronous(&d2);
    REQUIRE(d2.face_detected == true);
    REQUIRE(d2.gaze_success == true);
    CHECK(d2.tracking_mode == PipelineTrackingMode::TRACKING);
    CHECK((d2.gaze_direction - d1.gaze_direction).length() < 0.05);
}

TEST_CASE("GazePipelineCore: Debug Preview Preserves Camera Aspect Ratio Within Bounding Box") {
    GazePipelineCore core;
    PipelineConfig cfg;
    cfg.debug_preview_width = 320;
    cfg.debug_preview_height = 240;
    core.set_config(cfg);

    // 1. 16:9 (1280x720) fits inside 320x240 as 320x180 without horizontal squishing.
    constexpr int W16 = 1280;
    constexpr int H16 = 720;
    std::vector<uint8_t> bgr_16_9(static_cast<size_t>(W16) * H16 * 3, 20);
    // Draw a centered 200x200 bright square [540..739, 260..459] in the 1280x720 frame.
    for (int y = 260; y < 460; ++y) {
        for (int x = 540; x < 740; ++x) {
            const size_t idx = (static_cast<size_t>(y) * W16 + x) * 3;
            bgr_16_9[idx + 0] = 240;
            bgr_16_9[idx + 1] = 240;
            bgr_16_9[idx + 2] = 240;
        }
    }

    GazeFrameData d16;
    d16.set_cpu_frame(bgr_16_9.data(), W16, H16, PixelFormat::BGR8, 0.033);
    d16.capture_debug_outputs = true;
    bool needs_yunet = false;
    REQUIRE(core.begin_frame(&d16, needs_yunet) == true);
    CHECK(d16.has_debug_preview == true);
    CHECK(d16.debug_preview_width == 320);
    CHECK(d16.debug_preview_height == 180);
    REQUIRE(d16.debug_preview_rgb.size() == 320 * 180 * 3);

    int min_x = d16.debug_preview_width, max_x = -1;
    int min_y = d16.debug_preview_height, max_y = -1;
    for (int y = 0; y < d16.debug_preview_height; ++y) {
        for (int x = 0; x < d16.debug_preview_width; ++x) {
            const size_t idx = (static_cast<size_t>(y) * d16.debug_preview_width + x) * 3;
            if (d16.debug_preview_rgb[idx] > 180) {
                min_x = std::min(min_x, x);
                max_x = std::max(max_x, x);
                min_y = std::min(min_y, y);
                max_y = std::max(max_y, y);
            }
        }
    }
    const int box_w = max_x - min_x + 1;
    const int box_h = max_y - min_y + 1;
    CHECK(box_w == box_h);
    CHECK(box_w >= 48);
    CHECK(box_w <= 52);

    // 2. 9:16 portrait (1920x1080 rotated -90 -> 1080x1920) fits inside 320x240 as 135x240.
    std::vector<uint8_t> bgr_portrait(static_cast<size_t>(1920) * 1080 * 3, 40);
    GazeFrameData d9;
    d9.set_cpu_frame(bgr_portrait.data(), 1920, 1080, PixelFormat::BGR8, 0.066);
    d9.camera_roll_deg = -90.0;
    d9.capture_debug_outputs = true;
    REQUIRE(core.begin_frame(&d9, needs_yunet) == true);
    CHECK(d9.debug_preview_width == 135);
    CHECK(d9.debug_preview_height == 240);

    // 3. 4:3 (640x480) fits inside 320x240 as exact 320x240.
    std::vector<uint8_t> bgr_4_3(static_cast<size_t>(640) * 480 * 3, 40);
    GazeFrameData d4;
    d4.set_cpu_frame(bgr_4_3.data(), 640, 480, PixelFormat::BGR8, 0.099);
    d4.capture_debug_outputs = true;
    REQUIRE(core.begin_frame(&d4, needs_yunet) == true);
    CHECK(d4.debug_preview_width == 320);
    CHECK(d4.debug_preview_height == 240);
}

TEST_CASE("GazePipelineCore: Roll Hint Hysteresis Suppresses Small Jitter While Tracking Large Rolls") {
    PipelineConfig default_cfg;
    CHECK(default_cfg.roll_hint_hysteresis_deg == doctest::Approx(1.0f));
    CHECK(default_cfg.tracking_roi_lm_ratio_min == doctest::Approx(0.55f));
    CHECK(default_cfg.tracking_roi_lm_ratio_max == doctest::Approx(1.15f));

    auto make_projected_landmarks = [](double fx, double cx, double cy, const GazeRect &adj_box, double yaw_rad, double roll_rad, double tz_mm) {
        static const auto model_35 = FaceModelGeometry::get_canonical_35pt_model_points();
        const double cyaw = std::cos(yaw_rad), syaw = std::sin(yaw_rad);
        const double croll = std::cos(roll_rad), sroll = std::sin(roll_rad);
        std::vector<float> lm_norm(70, 0.0f);
        for (size_t i = 0; i < 35; ++i) {
            const auto &p = model_35[i];
            // Apply yaw about Y then roll about Z
            const double xy = cyaw * p.x + syaw * p.z;
            const double yy = p.y;
            const double zy = -syaw * p.x + cyaw * p.z;
            const double xr = croll * xy - sroll * yy;
            const double yr = sroll * xy + croll * yy;
            const double zr = zy + tz_mm;
            const double u = fx * (xr / zr) + cx;
            const double v = fx * (yr / zr) + cy;
            lm_norm[i * 2 + 0] = static_cast<float>((u - adj_box.x) / adj_box.width);
            lm_norm[i * 2 + 1] = static_cast<float>((v - adj_box.y) / adj_box.height);
        }
        return lm_norm;
    };

    auto run_step = [&](GazePipelineCore &core, std::vector<uint8_t> &bgr, double ts, double roll_rad) -> GazeFrameData {
        GazeFrameData d;
        d.set_cpu_frame(bgr.data(), 640, 480, PixelFormat::BGR8, ts);
        d.camera_focal_length_px = get_focal_length_px(640.0, DEFAULT_CAMERA_FOV_DEGREES);
        d.auto_roll_enabled = true;
        bool needs_yunet = false;
        REQUIRE(core.begin_frame(&d, needs_yunet) == true);
        if (needs_yunet) {
            YuNetResult yres;
            yres.face_detected = true;
            yres.score = 0.92f;
            yres.roi_x = 220.0f;
            yres.roi_y = 140.0f;
            yres.roi_w = 200.0f;
            yres.roi_h = 200.0f;
            core.apply_yunet_result(&d, yres);
        }
        GazeRect adj_box;
        REQUIRE(core.prepare_landmarks(&d, adj_box) == true);
        auto lm_norm = make_projected_landmarks(d.camera_focal_length_px, 320.0, 240.0, adj_box, 0.0, roll_rad, 550.0);
        OpenCVCameraVector3 rvec, tvec;
        bool retry_seeking = false;
        REQUIRE(core.finish_landmarks_and_solve_pose(&d, adj_box, lm_norm.data(), lm_norm.size(), rvec, tvec, retry_seeking) == true);
        core.prepare_eyes_and_gaze(&d, rvec, tvec);
        float gaze_out[3] = {0.0f, 0.0f, -1.0f};
        core.finish_frame(&d, rvec, tvec, true, true, 0.9f, true, 0.9f, gaze_out, 3);
        return d;
    };

    std::vector<uint8_t> bgr(640 * 480 * 3, 128);

    // 1. Default 1.0 deg hysteresis suppresses small 0.5 deg roll jitter
    {
        GazePipelineCore core;
        auto f0 = run_step(core, bgr, 0.033, 0.5 * DEG_TO_RAD);
        CHECK(std::abs(f0.roll_hint_rad) < 1e-4f);
        auto f1 = run_step(core, bgr, 0.066, 0.5 * DEG_TO_RAD);
        CHECK_MESSAGE(std::abs(f1.roll_hint_rad) < 1e-4f, "Expected 0.5 deg jitter to be suppressed by 1.0 deg hysteresis");

        // Large 20 deg roll passes hysteresis immediately
        run_step(core, bgr, 0.099, 20.0 * DEG_TO_RAD);
        auto f3 = run_step(core, bgr, 0.132, 20.0 * DEG_TO_RAD);
        CHECK_MESSAGE(std::abs(f3.roll_hint_rad * RAD_TO_DEG) > 10.0, "Expected 20 deg roll to update roll_hint_rad past hysteresis");
    }

    // 2. Hysteresis 0.0 disables deadzone and tracks small 0.5 deg roll immediately
    {
        GazePipelineCore core;
        PipelineConfig cfg;
        cfg.roll_hint_hysteresis_deg = 0.0f;
        core.set_config(cfg);
        run_step(core, bgr, 0.033, 0.5 * DEG_TO_RAD);
        auto f1 = run_step(core, bgr, 0.066, 0.5 * DEG_TO_RAD);
        CHECK_MESSAGE(std::abs(f1.roll_hint_rad * RAD_TO_DEG) > 0.2, "Expected 0.0 deg hysteresis to apply small roll immediately");
    }
}

TEST_CASE("GazePipelineCore: Geometric Safety Gates Reject Back-Facing Pose and Bad ROI Framing") {
    GazePipelineCore core;
    std::vector<uint8_t> bgr(640 * 480 * 3, 128);
    static const auto model_35 = FaceModelGeometry::get_canonical_35pt_model_points();

    auto project_lm = [&](double fx, const GazeRect &adj_box, double scale, double yaw_rad, double tz_mm) {
        const double cyaw = std::cos(yaw_rad), syaw = std::sin(yaw_rad);
        std::vector<float> lm_norm(70, 0.0f);
        for (size_t i = 0; i < 35; ++i) {
            const auto &p = model_35[i];
            const double xr = (cyaw * p.x + syaw * p.z) * scale;
            const double yr = p.y * scale;
            const double zr = (-syaw * p.x + cyaw * p.z) + tz_mm;
            const double u = fx * (xr / zr) + 320.0;
            const double v = fx * (yr / zr) + 240.0;
            lm_norm[i * 2 + 0] = static_cast<float>((u - adj_box.x) / adj_box.width);
            lm_norm[i * 2 + 1] = static_cast<float>((v - adj_box.y) / adj_box.height);
        }
        return lm_norm;
    };

    auto prime_tracking = [&]() {
        core.reset_tracker();
        GazeFrameData d0;
        d0.set_cpu_frame(bgr.data(), 640, 480, PixelFormat::BGR8, 0.033);
        d0.camera_focal_length_px = get_focal_length_px(640.0, DEFAULT_CAMERA_FOV_DEGREES);
        bool needs_yunet = false;
        REQUIRE(core.begin_frame(&d0, needs_yunet) == true);
        YuNetResult yres;
        yres.face_detected = true;
        yres.score = 0.92f;
        yres.roi_x = 220.0f;
        yres.roi_y = 140.0f;
        yres.roi_w = 200.0f;
        yres.roi_h = 200.0f;
        core.apply_yunet_result(&d0, yres);
        GazeRect adj0;
        REQUIRE(core.prepare_landmarks(&d0, adj0) == true);
        auto lm0 = project_lm(d0.camera_focal_length_px, adj0, 1.0, 0.0, 550.0);
        OpenCVCameraVector3 rvec, tvec;
        bool retry = false;
        REQUIRE(core.finish_landmarks_and_solve_pose(&d0, adj0, lm0.data(), lm0.size(), rvec, tvec, retry) == true);
        core.prepare_eyes_and_gaze(&d0, rvec, tvec);
        float gaze_out[3] = {0.0f, 0.0f, -1.0f};
        core.finish_frame(&d0, rvec, tvec, true, true, 0.9f, true, 0.9f, gaze_out, 3);
        REQUIRE(core.get_tracking_mode() == PipelineTrackingMode::TRACKING);
    };

    // 1. Shrunk landmarks (lm_ratio ~ 0.40 < 0.55) trigger SEEKING fallback
    {
        prime_tracking();
        GazeFrameData d1;
        d1.set_cpu_frame(bgr.data(), 640, 480, PixelFormat::BGR8, 0.066);
        d1.camera_focal_length_px = get_focal_length_px(640.0, DEFAULT_CAMERA_FOV_DEGREES);
        bool needs_yunet = true;
        REQUIRE(core.begin_frame(&d1, needs_yunet) == true);
        CHECK(needs_yunet == false);
        GazeRect adj1;
        REQUIRE(core.prepare_landmarks(&d1, adj1) == true);
        auto lm_small = project_lm(d1.camera_focal_length_px, adj1, 0.45, 0.0, 550.0);
        OpenCVCameraVector3 rvec, tvec;
        bool retry = false;
        CHECK(core.finish_landmarks_and_solve_pose(&d1, adj1, lm_small.data(), lm_small.size(), rvec, tvec, retry) == false);
        CHECK(retry == true);
        CHECK(core.get_tracking_mode() == PipelineTrackingMode::SEEKING);
    }

    // 2. Oversized landmarks (lm_ratio ~ 1.35 > 1.15) trigger SEEKING fallback
    {
        prime_tracking();
        GazeFrameData d1;
        d1.set_cpu_frame(bgr.data(), 640, 480, PixelFormat::BGR8, 0.066);
        d1.camera_focal_length_px = get_focal_length_px(640.0, DEFAULT_CAMERA_FOV_DEGREES);
        bool needs_yunet = true;
        REQUIRE(core.begin_frame(&d1, needs_yunet) == true);
        GazeRect adj1;
        REQUIRE(core.prepare_landmarks(&d1, adj1) == true);
        auto lm_big = project_lm(d1.camera_focal_length_px, adj1, 2.5, 0.0, 550.0);
        OpenCVCameraVector3 rvec, tvec;
        bool retry = false;
        CHECK(core.finish_landmarks_and_solve_pose(&d1, adj1, lm_big.data(), lm_big.size(), rvec, tvec, retry) == false);
        CHECK(retry == true);
        CHECK(core.get_tracking_mode() == PipelineTrackingMode::SEEKING);
    }

    // 3. Back-facing pose (head_fwd.z < 0.0) is rejected even in SEEKING mode
    {
        core.reset_tracker();
        GazeFrameData d0;
        d0.set_cpu_frame(bgr.data(), 640, 480, PixelFormat::BGR8, 0.033);
        d0.camera_focal_length_px = get_focal_length_px(640.0, DEFAULT_CAMERA_FOV_DEGREES);
        bool needs_yunet = false;
        REQUIRE(core.begin_frame(&d0, needs_yunet) == true);
        YuNetResult yres;
        yres.face_detected = true;
        yres.score = 0.92f;
        yres.roi_x = 220.0f;
        yres.roi_y = 140.0f;
        yres.roi_w = 200.0f;
        yres.roi_h = 200.0f;
        core.apply_yunet_result(&d0, yres);
        GazeRect adj0;
        REQUIRE(core.prepare_landmarks(&d0, adj0) == true);
        auto lm_back = project_lm(d0.camera_focal_length_px, adj0, 1.0, 150.0 * DEG_TO_RAD, 550.0);
        OpenCVCameraVector3 rvec, tvec;
        bool retry = false;
        CHECK(core.finish_landmarks_and_solve_pose(&d0, adj0, lm_back.data(), lm_back.size(), rvec, tvec, retry) == false);
    }
}

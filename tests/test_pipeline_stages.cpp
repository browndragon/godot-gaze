/**
 * @file test_pipeline_stages.cpp
 * @brief Stage-by-stage golden verification tests for GazeTrackingPipeline
 */

#include "doctest.h"
#include "gaze_tracking_pipeline.hpp"
#include "projection_engine.hpp"
#include "camera_placement.hpp"
#include "face_model_geometry.hpp"
#include "test_utils.hpp"
#include <iostream>
#include <cmath>
#include <thread>
#include <chrono>

using namespace Gaze;
using GazeTest::file_exists;
using GazeTest::load_test_image;
using GazeTest::TestImage;

static std::string get_model_path(const std::string& rel) {
    if (file_exists(rel)) return rel;
    std::string p1 = "../" + rel;
    if (file_exists(p1)) return p1;
    std::string p2 = "../../" + rel;
    if (file_exists(p2)) return p2;
    return rel;
}

TEST_CASE("Pipeline Stage-by-Stage Verification on Canonical Center Fixture") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    REQUIRE(file_exists(yunet_path));
    REQUIRE(file_exists(gaze_path));
    REQUIRE(file_exists(eye_state_path));
    REQUIRE(file_exists(lm_path));

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_center.jpg");
    REQUIRE(img.valid());

    std::vector<uint8_t> left_debug_buf(EYE_CROP_BYTES, 0);
    std::vector<uint8_t> right_debug_buf(EYE_CROP_BYTES, 0);
    GazeFrameData data;
    data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    data.roll_hint_rad = 0.0f;
    data.capture_debug_outputs = true;
    data.left_eye_buffer = left_debug_buf.data();
    data.right_eye_buffer = right_debug_buf.data();

    // Execute synchronous pipeline
    pipeline.process_frame_synchronous(&data);

    // Stage 1: Roll Un-Rotation
    CHECK(data.roll_hint_rad == 0.0f);

    // Stage 2: YuNet Face Detection
    CHECK(data.face_detected == true);
    CHECK(data.face_score >= 0.80f);
    CHECK(data.face_bbox.width > 150.0f);
    CHECK(data.face_bbox.height > 150.0f);
    CHECK(data.face_bbox.x > 100.0f);
    CHECK(data.face_bbox.y > 50.0f);

    // Stage 3: 35 Facial Landmarks
    CHECK(data.has_landmarks_2d == true);
    CHECK(data.internal_landmarks_working_px.size() == 35);
    // Landmarks inside bounding box
    for (const auto& lm : data.internal_landmarks_working_px) {
        CHECK(lm.x >= data.face_bbox.x - 20.0f);
        CHECK(lm.x <= data.face_bbox.x + data.face_bbox.width + 20.0f);
        CHECK(lm.y >= data.face_bbox.y - 20.0f);
        CHECK(lm.y <= data.face_bbox.y + data.face_bbox.height + 20.0f);
    }

    // Stage 4: SQPnP 3D Head Pose
    CHECK(data.head_translation.z < -300.0); // Facing camera ~350mm away in Godot camera space
    CHECK(data.head_translation.z > -500.0);
    CHECK(std::abs(data.head_rotation.z) < 10.0 * DEG_TO_RAD); // Upright roll < 10 deg

    // Stage 5: Dense Eye Crops & On-Demand Debug Eye Crops
    CHECK(data.face_detected == true);
    CHECK(data.has_debug_crops == true);
    CHECK(data.eye_box_sz >= 24.0f);
    // Non-trivial pixel buffer
    uint32_t l_sum = 0, r_sum = 0;
    for (size_t i = 0; i < EYE_CROP_BYTES; ++i) {
        l_sum += left_debug_buf[i];
        r_sum += right_debug_buf[i];
    }
    CHECK(l_sum > 10000);
    CHECK(r_sum > 10000);

    // Stage 7 & 8: GazeNet 3D Vector & Godot Camera Unroll
    CHECK(data.gaze_success == true);
    CHECK(data.gaze_direction.length() == doctest::Approx(1.0).epsilon(1e-3));
    // Gaze pointing forward from user towards screen (+Z in Godot Camera space)
    CHECK(data.gaze_direction.z > 0.5);

    // Stage 9: Screen Projection Integration
    ProjectionEngine proj;
    proj.set_screen_size_pixels(GodotDisplayVector2(1440, 900));
    proj.set_screen_size_mm(SpacedVector2<Space::GodotDisplayMm>(304.1, 212.4));
    proj.set_camera_placement(CameraPlacement(GodotCameraVector3(0, 0, 0)));

    GodotDisplayVector2 screen_px;
    bool proj_ok = proj.project_gaze(data.gaze_origin, data.gaze_direction, screen_px);
    CHECK(proj_ok == true);
    CHECK(screen_px.x >= 0.0);
    CHECK(screen_px.x <= 1440.0);
    CHECK(screen_px.y >= 0.0);
    CHECK(screen_px.y <= 900.0);
}

TEST_CASE("Pipeline Stage-by-Stage Verification on Wink Fixtures with Signal Separation") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    // 1. Both Open
    {
        pipeline.reset_tracker();
        TestImage img = load_test_image("tests/resources/eyes_both_open.jpg");
        REQUIRE(img.valid());
        GazeFrameData data;
        data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
        pipeline.process_frame_synchronous(&data);

        CHECK(data.face_detected == true);
        CHECK(data.left_eye_openness >= 0.70f);
        CHECK(data.right_eye_openness >= 0.70f);
    }

    // 2. Both Wink / Closed
    {
        pipeline.reset_tracker();
        TestImage img = load_test_image("tests/resources/eyes_both_wink.jpg");
        REQUIRE(img.valid());
        GazeFrameData data;
        data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
        pipeline.process_frame_synchronous(&data);

        CHECK(data.face_detected == true);
        CHECK(data.left_eye_openness <= 0.20f);
        CHECK(data.right_eye_openness <= 0.20f);
    }

    // 3. Left Wink (Anatomical Left Closed, Anatomical Right Open)
    {
        pipeline.reset_tracker();
        TestImage img = load_test_image("tests/resources/eyes_anatomical_left_wink.jpg");
        REQUIRE(img.valid());
        GazeFrameData data;
        data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
        pipeline.process_frame_synchronous(&data);

        CHECK(data.face_detected == true);
        CHECK(data.left_eye_openness <= 0.20f);
        CHECK(data.right_eye_openness >= 0.70f);
        // Signal Separation Delta >= 0.50
        CHECK((data.right_eye_openness - data.left_eye_openness) >= 0.50f);
    }

    // 4. Right Wink (Anatomical Right Closed, Anatomical Left Open)
    {
        pipeline.reset_tracker();
        TestImage img = load_test_image("tests/resources/eyes_anatomical_right_wink.jpg");
        REQUIRE(img.valid());
        GazeFrameData data;
        data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
        data.auto_roll_enabled = true;
        pipeline.process_frame_synchronous(&data);
        data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.033);
        pipeline.process_frame_synchronous(&data);

        CHECK(data.face_detected == true);
        CHECK(data.right_eye_openness <= 0.35f);
        CHECK(data.left_eye_openness >= 0.70f);
        // Signal Separation Delta >= 0.50
        CHECK((data.left_eye_openness - data.right_eye_openness) >= 0.50f);
    }
}

TEST_CASE("Pipeline Obscured Face Graceful Handling") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/eyes_anatomical_left_obscured.jpg");
    REQUIRE(img.valid());

    GazeFrameData data;
    data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    pipeline.process_frame_synchronous(&data);

    // Stage 2 detection fails gracefully
    CHECK(data.face_detected == false);
    CHECK(data.gaze_success == false);
}

TEST_CASE("Pipeline Stage 8: Eye Centers Invariant Under Head Roll") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    const std::vector<std::pair<std::string, float>> roll_fixtures = {
        {"tests/resources/self_roll_left.jpg", 0.785f},
        {"tests/resources/self_roll_right.jpg", -0.785f},
        {"tests/resources/self_yaw_left_roll_left.jpg", 0.785f}
    };

    for (const auto& fix : roll_fixtures) {
        pipeline.reset_tracker();
        TestImage img = load_test_image(fix.first);
        REQUIRE(img.valid());

        GazeFrameData data;
        data.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
        data.roll_hint_rad = fix.second;

        pipeline.process_frame_synchronous(&data);

        REQUIRE(data.face_detected == true);
        REQUIRE(data.gaze_success == true);

        // Invariant: Unrolled eye midpoint must match unrolled gaze origin in canonical GodotCamera space
        GodotCameraVector3 eye_mid = (data.left_eye_center_cam + data.right_eye_center_cam) * 0.5;
        CHECK(data.gaze_origin.x == doctest::Approx(eye_mid.x).epsilon(1e-3));
        CHECK(data.gaze_origin.y == doctest::Approx(eye_mid.y).epsilon(1e-3));
        CHECK(data.gaze_origin.z == doctest::Approx(eye_mid.z).epsilon(1e-3));
    }
}

TEST_CASE("Pipeline Auto-Roll Tracking with Sigmoidal Dropout Hold") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage roll_img = load_test_image("tests/resources/self_roll_left.jpg");
    REQUIRE(roll_img.valid());

    TestImage obs_img = load_test_image("tests/resources/eyes_anatomical_left_obscured.jpg");
    REQUIRE(obs_img.valid());

    // 1. Process rolled frame sequence with initial roll hint = 0.785 rad (~45 deg)
    double t = 1.0;
    for (int i = 0; i < 5; ++i) {
        GazeFrameData d;
        d.set_cpu_frame(roll_img.data.data(), roll_img.width, roll_img.height, PixelFormat::BGR8, t);
        d.auto_roll_enabled = true;
        d.roll_hint_rad = 0.785f;
        pipeline.process_frame_synchronous(&d);
        REQUIRE(d.face_detected == true);
        t += (1.0 / 60.0);
    }

    // 2. Feed an obscured frame at t = +16.6ms into dropout
    GazeFrameData d2;
    d2.set_cpu_frame(obs_img.data.data(), obs_img.width, obs_img.height, PixelFormat::BGR8, t);
    d2.auto_roll_enabled = true;

    pipeline.process_frame_synchronous(&d2);
    CHECK(d2.face_detected == false);
    // Roll hint applied in Stage 1 should be held by grace period (>= 0.70 rad)
    CHECK(d2.roll_hint_rad >= 0.70f);

    // 3. Reset pipeline tracker
    pipeline.reset_tracker();
    GazeFrameData d3;
    d3.set_cpu_frame(obs_img.data.data(), obs_img.width, obs_img.height, PixelFormat::BGR8, 2.0);
    d3.auto_roll_enabled = true;

    pipeline.process_frame_synchronous(&d3);
    CHECK(d3.roll_hint_rad == doctest::Approx(0.0f));
}

TEST_CASE("Pipeline Multi-Frame Landmark Tracking Stability") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_center.jpg");
    REQUIRE(img.valid());

    pipeline.reset_tracker();
    GazeFrameData d;
    d.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);

    // Frame 0: YuNet detection baseline
    pipeline.process_frame_synchronous(&d);
    REQUIRE(d.face_detected == true);
    REQUIRE(d.has_landmarks_2d == true);
    REQUIRE(d.internal_landmarks_working_px.size() == 35);
    float base_w = d.face_bbox.width;
    float base_h = d.face_bbox.height;
    double base_z = d.head_translation.z;

    std::vector<GodotCameraImageVector2> prev_lms(35);
    for (size_t i = 0; i < 35; ++i) {
        prev_lms[i] = GodotCameraImageVector2(d.internal_landmarks_working_px[i].x, d.internal_landmarks_working_px[i].y);
    }

    double final_frame_to_frame_delta = 0.0;

    // Run 30 consecutive hinted tracking frames
    for (int frame = 1; frame <= 30; ++frame) {
        d.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0 + frame * (1.0 / 60.0));
        pipeline.process_frame_synchronous(&d);

        CHECK_MESSAGE(d.face_detected == true, "Face tracking dropped on frame " << frame);
        CHECK_MESSAGE(d.has_landmarks_2d == true, "Landmarks lost on frame " << frame);
        CHECK_MESSAGE(d.internal_landmarks_working_px.size() == 35, "Incomplete landmarks on frame " << frame);

        // Bounding box size stability: must not shrink or explode
        CHECK(d.face_bbox.width >= base_w * 0.80f);
        CHECK(d.face_bbox.width <= base_w * 1.60f);
        CHECK(d.face_bbox.height >= base_h * 0.80f);
        CHECK(d.face_bbox.height <= base_h * 1.60f);

        // Head translation Z stability: webcam distance must remain stable (~400mm)
        CHECK(d.head_translation.z == doctest::Approx(base_z).epsilon(0.15));

        // Compute frame-to-frame delta
        double max_delta = 0.0;
        for (size_t i = 0; i < 35; ++i) {
            double dx = d.internal_landmarks_working_px[i].x - prev_lms[i].x;
            double dy = d.internal_landmarks_working_px[i].y - prev_lms[i].y;
            max_delta = std::max(max_delta, std::sqrt(dx * dx + dy * dy));
            prev_lms[i] = GodotCameraImageVector2(d.internal_landmarks_working_px[i].x, d.internal_landmarks_working_px[i].y);
        }
        if (frame >= 25) {
            final_frame_to_frame_delta = std::max(final_frame_to_frame_delta, max_delta);
        }
    }

    // Convergence check: frame-to-frame delta must settle under 3.0px across CPU SIMD backends
    CHECK(final_frame_to_frame_delta < 3.0);
}

TEST_CASE("Pipeline Multi-Frame Landmark Tracking With Dynamic Roll") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_roll_right.jpg");
    REQUIRE(img.valid());

    pipeline.reset_tracker();
    GazeFrameData d;
    d.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    d.auto_roll_enabled = true;
    d.roll_hint_rad = 0.0f;

    // Frame 0: Baseline YuNet discovery
    pipeline.process_frame_synchronous(&d);
    REQUIRE(d.face_detected == true);
    REQUIRE(d.has_landmarks_2d == true);
    float base_w = d.face_bbox.width;
    float base_h = d.face_bbox.height;

    // Track 15 successive frames with auto-roll enabled
    for (int frame = 1; frame <= 15; ++frame) {
        d.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0 + frame * (1.0 / 60.0));
        pipeline.process_frame_synchronous(&d);

        CHECK_MESSAGE(d.face_detected == true, "Face tracking dropped on frame " << frame);
        CHECK_MESSAGE(d.has_landmarks_2d == true, "Landmarks lost on frame " << frame);

        // Aspect and scale stability invariant: bounding box width and height must not collapse
        CHECK_MESSAGE(d.face_bbox.width >= base_w * 0.85f,
                      "Bbox width collapsed on frame " << frame << ": " << d.face_bbox.width << " < " << (base_w * 0.85f));
        CHECK_MESSAGE(d.face_bbox.height >= base_h * 0.85f,
                      "Bbox height collapsed on frame " << frame << ": " << d.face_bbox.height << " < " << (base_h * 0.85f));
    }
}

TEST_CASE("Pipeline Stage 5: Independent Eye Bounding Box Sizing on Yawed Fixture") {
    std::string yunet_path = "project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort";
    std::string lm_path = "project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort";
    std::string gaze_path = "project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort";
    std::string eye_state_path = "project/addons/godot-gaze/models/open_closed_eye.ort";

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_yaw_left_roll_left.jpg");
    REQUIRE(img.valid());

    pipeline.reset_tracker();
    GazeFrameData d;
    d.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    d.auto_roll_enabled = true;
    d.roll_hint_rad = 0.0f;

    pipeline.process_frame_synchronous(&d);
    REQUIRE(d.face_detected == true);
    REQUIRE(d.has_landmarks_2d == true);

    // Verify independent per-eye bounding box sizes
    CHECK(d.right_eye_box_sz >= 24.0f);
    CHECK(d.left_eye_box_sz >= 24.0f);
    // On yawed face, the two eyes undergo perspective foreshortening and have distinct widths (>= 5px difference)
    CHECK(std::abs(d.right_eye_box_sz - d.left_eye_box_sz) >= 5.0f);
    // eye_box_sz preserves the max for backward compatibility
    CHECK(d.eye_box_sz == std::max(d.right_eye_box_sz, d.left_eye_box_sz));
}

TEST_CASE("Pipeline YuNet-to-Landmark Handoff Continuity") {
    std::string yunet_path = "project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort";
    std::string lm_path = "project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort";
    std::string gaze_path = "project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort";
    std::string eye_state_path = "project/addons/godot-gaze/models/open_closed_eye.ort";

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_center.jpg");
    REQUIRE(img.valid());

    pipeline.reset_tracker();

    // Frame 0: Cold start / SEEKING mode using YuNet
    GazeFrameData d0;
    d0.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    d0.auto_roll_enabled = true;
    d0.roll_hint_rad = 0.0f;
    pipeline.process_frame_synchronous(&d0);

    REQUIRE(d0.face_detected == true);
    REQUIRE(d0.has_landmarks_2d == true);

    float pitch0 = static_cast<float>(d0.head_rotation.x);
    float yaw0   = static_cast<float>(d0.head_rotation.y);
    float roll0  = static_cast<float>(d0.head_rotation.z);
    GodotCameraVector3 t0 = d0.head_translation;
    float w0 = d0.face_bbox.width;
    float h0 = d0.face_bbox.height;
    float cx0 = d0.face_bbox.x + w0 * 0.5f;
    float cy0 = d0.face_bbox.y + h0 * 0.5f;

    // Frame 1: TRACKING mode using previous frame's face state
    GazeFrameData d1;
    d1.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.016);
    d1.auto_roll_enabled = true;
    d1.roll_hint_rad = 0.0f;
    pipeline.process_frame_synchronous(&d1);

    REQUIRE(d1.face_detected == true);
    REQUIRE(d1.has_landmarks_2d == true);

    float pitch1 = static_cast<float>(d1.head_rotation.x);
    float yaw1   = static_cast<float>(d1.head_rotation.y);
    float roll1  = static_cast<float>(d1.head_rotation.z);
    GodotCameraVector3 t1 = d1.head_translation;
    float w1 = d1.face_bbox.width;
    float h1 = d1.face_bbox.height;
    float cx1 = d1.face_bbox.x + w1 * 0.5f;
    float cy1 = d1.face_bbox.y + h1 * 0.5f;

    float d_pitch_deg = std::abs(pitch1 - pitch0) * (180.0f / 3.14159265f);
    float d_yaw_deg   = std::abs(yaw1 - yaw0) * (180.0f / 3.14159265f);
    float d_roll_deg  = std::abs(roll1 - roll0) * (180.0f / 3.14159265f);
    float dz_mm       = std::abs(static_cast<float>(t1.z - t0.z));
    float dw_ratio    = std::abs(w1 - w0) / w0;
    float dh_ratio    = std::abs(h1 - h0) / h0;
    float dc_px       = std::sqrt((cx1 - cx0) * (cx1 - cx0) + (cy1 - cy0) * (cy1 - cy0));

    std::cout << "\n=== EMPIRICAL HANDOFF CONTINUITY METRICS ===" << std::endl;
    std::cout << "Pitch Jump (deg) : " << d_pitch_deg << " (bound: <= 1.5 deg)" << std::endl;
    std::cout << "Yaw Jump (deg)   : " << d_yaw_deg << " (bound: <= 1.0 deg)" << std::endl;
    std::cout << "Roll Jump (deg)  : " << d_roll_deg << " (bound: <= 1.0 deg)" << std::endl;
    std::cout << "Depth Z Jump (mm): " << dz_mm << " (bound: <= 5.0 mm)" << std::endl;
    std::cout << "Width 0 vs 1     : " << w0 << " -> " << w1 << " (" << (dw_ratio * 100.0f) << "%)" << std::endl;
    std::cout << "Height 0 vs 1    : " << h0 << " -> " << h1 << " (" << (dh_ratio * 100.0f) << "%)" << std::endl;
    std::cout << "Center Shift (px): " << dc_px << " (bound: <= 5.0 px)" << std::endl;
    std::cout << "RMSE Frame 0 (px): " << d0.landmark_rmse_px << std::endl;
    std::cout << "RMSE Frame 1 (px): " << d1.landmark_rmse_px << std::endl;
    std::cout << "===========================================\n" << std::endl;

    // Strict signal continuity invariants:
    CHECK_MESSAGE(d_pitch_deg <= 1.5f, "Pitch jumped discontinuously across handoff: ", d_pitch_deg, " deg");
    CHECK_MESSAGE(dz_mm <= 5.0f, "Depth Z jumped discontinuously across handoff: ", dz_mm, " mm");
    CHECK_MESSAGE(dw_ratio <= 0.05f, "Crop width changed by >5% across handoff: ", (dw_ratio * 100.0f), "%");
    CHECK_MESSAGE(dh_ratio <= 0.05f, "Crop height changed by >5% across handoff: ", (dh_ratio * 100.0f), "%");
    CHECK_MESSAGE(dc_px <= 5.0f, "Crop center shifted by >5px across handoff: ", dc_px, " px");

    // Mode and quality verification:
    CHECK(d0.tracking_mode == PipelineTrackingMode::SEEKING);
    CHECK(d1.tracking_mode == PipelineTrackingMode::TRACKING);
    CHECK(d0.landmark_rmse_px > 0.0f);
    CHECK((d0.landmark_rmse_px / d0.face_bbox.height) <= 0.10f);
    CHECK(d0.landmark_quality >= 0.70f);
    CHECK(d1.landmark_rmse_px > 0.0f);
    CHECK((d1.landmark_rmse_px / d1.face_bbox.height) <= 0.10f);
    CHECK(d1.landmark_quality >= 0.70f);
    CHECK(d1.face_score == doctest::Approx(d1.landmark_quality));
}

TEST_CASE("Pipeline Multi-Frame Temporal Tracking Stability Under Combined Yaw and Roll") {
    std::string yunet_path = "project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort";
    std::string lm_path = "project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort";
    std::string gaze_path = "project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort";
    std::string eye_state_path = "project/addons/godot-gaze/models/open_closed_eye.ort";

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_yaw_left_roll_left.jpg");
    REQUIRE(img.valid());

    pipeline.reset_tracker();

    // Frame 0: Baseline YuNet discovery (SEEKING mode)
    GazeFrameData d0;
    d0.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    d0.auto_roll_enabled = true;
    d0.roll_hint_rad = 0.0f;
    pipeline.process_frame_synchronous(&d0);

    REQUIRE(d0.face_detected == true);
    REQUIRE(d0.has_landmarks_2d == true);
    REQUIRE(d0.tracking_mode == PipelineTrackingMode::SEEKING);

    float roll0_deg = static_cast<float>(d0.head_rotation.z * (180.0 / 3.141592653589793));
    CHECK(d0.landmark_quality >= 0.70f);
    CHECK(std::abs(roll0_deg - (-25.2f)) <= 2.0f);

    // Run 5 frames of temporal tracking
    GazeFrameData d1;
    d1.auto_roll_enabled = true;
    d1.roll_hint_rad = 0.0f;

    std::vector<float> prev_lm;

    for (int frame = 1; frame <= 5; ++frame) {
        d1.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0 + frame * 0.033);
        pipeline.process_frame_synchronous(&d1);

        REQUIRE(d1.face_detected == true);
        REQUIRE(d1.has_landmarks_2d == true);
        CHECK(d1.tracking_mode == PipelineTrackingMode::TRACKING);

        float roll_deg = static_cast<float>(d1.head_rotation.z * (180.0 / 3.141592653589793));

        if (frame > 1) {
            double frame_to_frame_shift = 0.0;
            size_t max_i = 0;
            for (size_t i = 0; i < 35; ++i) {
                float dx = d1.landmarks_2d_px[i * 2 + 0] - prev_lm[i * 2 + 0];
                float dy = d1.landmarks_2d_px[i * 2 + 1] - prev_lm[i * 2 + 1];
                double dist = std::sqrt(dx * dx + dy * dy);
                if (dist > frame_to_frame_shift) {
                    frame_to_frame_shift = dist;
                    max_i = i;
                }
            }
            CHECK_MESSAGE(frame_to_frame_shift <= 13.0, "Frame-to-frame landmark shift on frame ", frame, ": ", frame_to_frame_shift, " px");
        }

        prev_lm.assign(d1.landmarks_2d_px, d1.landmarks_2d_px + 70);

        // Solved roll remains stable around -28 deg (within 2 deg)
        CHECK_MESSAGE(std::abs(roll_deg - (-28.0f)) <= 2.0f, "Solved roll deviated on frame ", frame, ": ", roll_deg, " deg");

        // Quality and reprojection bounds
        CHECK(d1.landmark_quality >= 0.70f);
        CHECK((d1.landmark_rmse_px / d1.face_bbox.height) <= 0.10f);
    }
}

TEST_CASE("Pipeline Adaptive Landmark-Driven ROI Tracking on Rolled Face") {
    std::string yunet_path = "project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort";
    std::string lm_path = "project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort";
    std::string gaze_path = "project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort";
    std::string eye_state_path = "project/addons/godot-gaze/models/open_closed_eye.ort";

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_roll_left.jpg");
    REQUIRE(img.valid());

    pipeline.reset_tracker();

    // Frame 0: Baseline YuNet discovery (SEEKING mode)
    GazeFrameData d0;
    d0.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    d0.auto_roll_enabled = true;
    d0.roll_hint_rad = 0.0f;
    pipeline.process_frame_synchronous(&d0);

    REQUIRE(d0.face_detected == true);
    REQUIRE(d0.has_landmarks_2d == true);
    REQUIRE(d0.tracking_mode == PipelineTrackingMode::SEEKING);

    float roll0_rad = static_cast<float>(d0.head_rotation.z);
    CHECK(std::abs(roll0_rad - 0.825f) <= 0.15f); // ~ +47.2 deg (+/- 8.5 deg)

    // Run temporal tracking frame
    GazeFrameData d1;
    d1.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.033);
    d1.auto_roll_enabled = true;
    d1.roll_hint_rad = d0.roll_hint_rad;
    pipeline.process_frame_synchronous(&d1);

    REQUIRE(d1.face_detected == true);
    REQUIRE(d1.has_landmarks_2d == true);
    CHECK(d1.tracking_mode == PipelineTrackingMode::TRACKING);

    // Run second temporal tracking frame (Frame 2) to verify multi-frame temporal stability
    GazeFrameData d2;
    d2.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.066);
    d2.auto_roll_enabled = true;
    d2.roll_hint_rad = d1.roll_hint_rad;
    pipeline.process_frame_synchronous(&d2);

    REQUIRE(d2.face_detected == true);
    REQUIRE(d2.has_landmarks_2d == true);
    CHECK(d2.tracking_mode == PipelineTrackingMode::TRACKING);

    // 1. Assert temporal ROI stability across frames in TRACKING mode (zero drift on static image)
    float d_cx = std::abs((d2.face_bbox.x + d2.face_bbox.width * 0.5f) - (d1.face_bbox.x + d1.face_bbox.width * 0.5f));
    float d_cy = std::abs((d2.face_bbox.y + d2.face_bbox.height * 0.5f) - (d1.face_bbox.y + d1.face_bbox.height * 0.5f));
    CHECK_MESSAGE(d_cx <= 2.0f, "ROI center X drifted between tracking frames: ", d_cx, " px");
    CHECK_MESSAGE(d_cy <= 2.0f, "ROI center Y drifted between tracking frames: ", d_cy, " px");

    // 2. Assert frame-to-frame landmark stability in TRACKING mode
    double max_lm_shift = 0.0;
    for (size_t i = 0; i < 35; ++i) {
        float dx_lm = d2.internal_landmarks_working_px[i].x - d1.internal_landmarks_working_px[i].x;
        float dy_lm = d2.internal_landmarks_working_px[i].y - d1.internal_landmarks_working_px[i].y;
        double dist = std::sqrt(dx_lm * dx_lm + dy_lm * dy_lm);
        max_lm_shift = std::max(max_lm_shift, dist);
    }
    CHECK_MESSAGE(max_lm_shift <= 12.0, "Landmarks drifted between tracking frames: ", max_lm_shift, " px");

    // 3. Assert landmark quality and normalized RMSE on rolled face
    CHECK(d1.landmark_quality >= 0.70f);
    CHECK(d2.landmark_quality >= 0.70f);
    CHECK((d1.landmark_rmse_px / d1.face_bbox.height) <= 0.10f);
    CHECK((d2.landmark_rmse_px / d2.face_bbox.height) <= 0.10f);

    // 4. Assert Oriented Bounding Box (OBB) top edge has non-zero rotation matching head roll
    // Top edge vector: C1 - C0 = (face_obb_cam_px[2] - face_obb_cam_px[0], face_obb_cam_px[3] - face_obb_cam_px[1])
    float dx = d1.face_obb_cam_px[2] - d1.face_obb_cam_px[0];
    float dy = d1.face_obb_cam_px[3] - d1.face_obb_cam_px[1];
    float obb_roll = std::atan2(dy, dx);
    CHECK_MESSAGE(std::abs(obb_roll - (-roll0_rad)) <= 0.15f, "OBB angle ", obb_roll, " does not match roll ", -roll0_rad);
}

TEST_CASE("Pipeline Long-Horizon Temporal Tracking Stability (No Scale Drift Across 60 Frames)") {
    std::string yunet_path = "project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort";
    std::string lm_path = "project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort";
    std::string gaze_path = "project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort";
    std::string eye_state_path = "project/addons/godot-gaze/models/open_closed_eye.ort";

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage img = load_test_image("tests/resources/self_roll_left.jpg");
    REQUIRE(img.valid());

    pipeline.reset_tracker();

    // Frame 0: Baseline YuNet discovery (SEEKING mode)
    GazeFrameData d0;
    d0.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
    d0.auto_roll_enabled = true;
    d0.roll_hint_rad = 0.0f;
    pipeline.process_frame_synchronous(&d0);

    REQUIRE(d0.face_detected == true);
    REQUIRE(d0.has_landmarks_2d == true);
    REQUIRE(d0.tracking_mode == PipelineTrackingMode::SEEKING);

    float base_w = d0.face_bbox.width;
    float base_h = d0.face_bbox.height;
    double base_z = d0.head_translation.z;

    // Run 60 consecutive temporal tracking frames
    for (int f = 1; f <= 60; ++f) {
        GazeFrameData d_curr;
        d_curr.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0 + f * 0.033);
        d_curr.auto_roll_enabled = true;
        d_curr.roll_hint_rad = d0.roll_hint_rad;
        pipeline.process_frame_synchronous(&d_curr);

        REQUIRE(d_curr.face_detected == true);
        REQUIRE(d_curr.has_landmarks_2d == true);
        CHECK(d_curr.tracking_mode == PipelineTrackingMode::TRACKING);

        // Bounding box scale must remain within 5% of Frame 0 baseline
        float w_ratio = std::abs(d_curr.face_bbox.width - base_w) / base_w;
        float h_ratio = std::abs(d_curr.face_bbox.height - base_h) / base_h;
        CHECK_MESSAGE(w_ratio <= 0.05f, "Frame ", f, ": Bounding box width drifted by ", w_ratio * 100.0f, "% (cur: ", d_curr.face_bbox.width, " vs base: ", base_w, ")");
        CHECK_MESSAGE(h_ratio <= 0.05f, "Frame ", f, ": Bounding box height drifted by ", h_ratio * 100.0f, "% (cur: ", d_curr.face_bbox.height, " vs base: ", base_h, ")");

        // Head translation Z must not collapse or drift by more than 5%
        double z_ratio = std::abs(d_curr.head_translation.z - base_z) / std::abs(base_z);
        CHECK_MESSAGE(z_ratio <= 0.05, "Frame ", f, ": Head distance Z drifted by ", z_ratio * 100.0, "% (cur: ", d_curr.head_translation.z, " vs base: ", base_z, ")");
    }
}

TEST_CASE("Pipeline Fail-Fast Initialization Rejects Missing or Corrupt Landmark Model") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");

    REQUIRE(file_exists(yunet_path));
    REQUIRE(file_exists(gaze_path));
    REQUIRE(file_exists(eye_state_path));

    GazeTrackingPipeline pipeline;
    // Empty or nonexistent landmark model path must fail fast (no silent CWD fallback)
    CHECK(pipeline.initialize(yunet_path, gaze_path, eye_state_path, std::string("")) == false);
    CHECK(pipeline.is_initialized() == false);

    CHECK(pipeline.initialize(yunet_path, gaze_path, eye_state_path, std::string("nonexistent_landmark_model_5_1.ort")) == false);
    CHECK(pipeline.is_initialized() == false);

    // Corrupt landmark buffer must fail initialize() because landmark_ok is checked
    auto read_bytes = [](const std::string& path) -> std::vector<uint8_t> {
        std::ifstream f(path, std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    std::vector<uint8_t> yunet_buf = read_bytes(yunet_path);
    std::vector<uint8_t> gaze_buf = read_bytes(gaze_path);
    std::vector<uint8_t> eye_buf = read_bytes(eye_state_path);
    std::vector<uint8_t> corrupt_lm = {0x01, 0x02, 0x03, 0x04};

    CHECK(pipeline.initialize(yunet_buf, gaze_buf, eye_buf, corrupt_lm) == false);
    CHECK(pipeline.is_initialized() == false);
}

TEST_CASE("Pipeline Rapid Overwrite & Stop Never Leaks Pool Slots") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path) == true);

    TestImage img = load_test_image("tests/resources/self_center.jpg");
    REQUIRE(img.valid());

    pipeline.start();

    // Push multiple requests without draining results, inducing request/result mailbox overwrites
    for (int i = 0; i < 12; ++i) {
        GazeFrameData* req = pipeline.take_frame_slot();
        if (req) {
            req->set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0 + i * 0.016);
            pipeline.push_frame_request(req);
        }
        GazeFrameData* res = nullptr;
        if (i % 4 == 0 && pipeline.pop_result(&res)) {
            pipeline.release_frame_slot(res);
        }
    }

    pipeline.stop();
    pipeline.clear_work_queue();

    // All pool slots must be recoverable after stop + clear_work_queue
    std::vector<GazeFrameData*> checked_out;
    for (size_t i = 0; i < GazeTrackingPipeline::frame_pool_size(); ++i) {
        GazeFrameData* slot = pipeline.take_frame_slot();
        if (slot) {
            checked_out.push_back(slot);
        }
    }
    CHECK_MESSAGE(checked_out.size() == GazeTrackingPipeline::frame_pool_size(),
        "Expected all ", GazeTrackingPipeline::frame_pool_size(), " pool slots recoverable, got ", checked_out.size());
    for (GazeFrameData* slot : checked_out) {
        pipeline.release_frame_slot(slot);
    }
}

TEST_CASE("Orthogonal Camera Roll Normalization, Lossless BGR Rotation, Stage 0 Landscape E2E, and FaceModelGeometry") {
    // 1. normalize_orthogonal_roll_deg invariants
    CHECK(normalize_orthogonal_roll_deg(0.0) == 0);
    CHECK(normalize_orthogonal_roll_deg(90.0) == 90);
    CHECK(normalize_orthogonal_roll_deg(180.0) == 180);
    CHECK(normalize_orthogonal_roll_deg(-180.0) == 180);
    CHECK(normalize_orthogonal_roll_deg(-90.0) == 270);
    CHECK(normalize_orthogonal_roll_deg(270.0) == 270);
    CHECK(normalize_orthogonal_roll_deg(360.0) == 0);

    // 2. rotate_image_orthogonal_bgr exact pixel mapping and W <-> H swap (2x3 image)
    {
        // W=3, H=2: distinct RGB/BGR triples
        const std::vector<uint8_t> src = {
            1, 0, 0,   2, 0, 0,   3, 0, 0,
            4, 0, 0,   5, 0, 0,   6, 0, 0
        };
        std::vector<uint8_t> dst;
        int out_w = 0, out_h = 0;

        // 90 deg CW: out_w=2, out_h=3
        // (x=0,y=1)=4 -> (0,0); (x=0,y=0)=1 -> (1,0)
        rotate_image_orthogonal_bgr(src.data(), 3, 2, dst, 90, out_w, out_h);
        REQUIRE(out_w == 2);
        REQUIRE(out_h == 3);
        CHECK(dst[0] == 4); CHECK(dst[3] == 1);
        CHECK(dst[6] == 5); CHECK(dst[9] == 2);
        CHECK(dst[12] == 6); CHECK(dst[15] == 3);

        // -90 / 270 deg CCW: out_w=2, out_h=3
        // (x=2,y=0)=3 -> (0,0); (x=2,y=1)=6 -> (1,0)
        rotate_image_orthogonal_bgr(src.data(), 3, 2, dst, -90, out_w, out_h);
        REQUIRE(out_w == 2);
        REQUIRE(out_h == 3);
        CHECK(dst[0] == 3); CHECK(dst[3] == 6);
        CHECK(dst[6] == 2); CHECK(dst[9] == 5);
        CHECK(dst[12] == 1); CHECK(dst[15] == 4);

        // 180 deg: out_w=3, out_h=2
        rotate_image_orthogonal_bgr(src.data(), 3, 2, dst, 180, out_w, out_h);
        REQUIRE(out_w == 3);
        REQUIRE(out_h == 2);
        CHECK(dst[0] == 6); CHECK(dst[15] == 1);
    }

    // 3. FaceModelGeometry canonical consistency
    {
        auto pts35 = FaceModelGeometry::get_canonical_35pt_model_points();
        auto pts5 = FaceModelGeometry::get_5pt_model_points();
        REQUIRE(pts35.size() == 35);
        REQUIRE(pts5.size() == 5);
        CHECK(pts5[0] == pts35[5]);
        CHECK(pts5[1] == (pts35[0] + pts35[1]) * 0.5);
        CHECK(pts5[2] == (pts35[2] + pts35[3]) * 0.5);
        CHECK(pts5[3] == pts35[8]);
        CHECK(pts5[4] == pts35[9]);
        CHECK((FaceModelGeometry::get_left_eye_origin_cv().x - FaceModelGeometry::get_right_eye_origin_cv().x) == doctest::Approx(FaceModelGeometry::get_canonical_ipd_mm()));
    }

    // 4. Stage 0 E2E on raw unrotated landscape_center.jpg (1920x1080) with camera_roll_deg = -90.0
    {
        std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
        std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
        std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");
        std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");

        GazeTrackingPipeline pipeline;
        REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

        TestImage raw_landscape = load_test_image("tests/resources/landscape_center.jpg");
        REQUIRE(raw_landscape.valid());
        REQUIRE(raw_landscape.width == 1920);
        REQUIRE(raw_landscape.height == 1080);

        // Positive signal: camera_roll_deg = -90.0 swaps dimensions to 1080x1920 and detects upright face
        GazeFrameData d_rot;
        d_rot.set_cpu_frame(raw_landscape.data.data(), raw_landscape.width, raw_landscape.height, PixelFormat::BGR8, 1.0);
        d_rot.camera_roll_deg = -90.0;
        d_rot.camera_focal_length_px = get_focal_length_px(1920.0, 65.0);
        pipeline.process_frame_synchronous(&d_rot);

        CHECK(d_rot.face_detected == true);
        CHECK(d_rot.camera_width == 1080);
        CHECK(d_rot.camera_height == 1920);
        CHECK(std::abs(d_rot.head_rotation.z * RAD_TO_DEG) < 10.0);

        // Negative contrast: without camera_roll_deg (0.0), raw 1920x1080 either fails detection or is not upright
        pipeline.reset_tracker();
        GazeFrameData d_raw;
        d_raw.set_cpu_frame(raw_landscape.data.data(), raw_landscape.width, raw_landscape.height, PixelFormat::BGR8, 2.0);
        d_raw.camera_roll_deg = 0.0;
        d_raw.camera_focal_length_px = get_focal_length_px(1920.0, 65.0);
        pipeline.process_frame_synchronous(&d_raw);

        CHECK((!d_raw.face_detected || std::abs(d_raw.head_rotation.z * RAD_TO_DEG) > 45.0));
    }
}

TEST_CASE("GazeTrackingPipeline clear_work_queue invalidates in-flight stale requests") {
    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(
        get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort"),
        get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort"),
        get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort"),
        get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort")));

    TestImage left_img = load_test_image("tests/resources/self_left_left.jpg");
    REQUIRE(left_img.valid());

    pipeline.start();

    for (int iter = 0; iter < 5; ++iter) {
        GazeFrameData* stale = pipeline.take_frame_slot();
        REQUIRE(stale != nullptr);
        stale->set_cpu_frame(left_img.data.data(), left_img.width, left_img.height, PixelFormat::BGR8, 1.0);
        stale->camera_focal_length_px = get_focal_length_px((double)left_img.width, 65.0);
        pipeline.push_frame_request(stale);

        // Give worker thread time to pick up the request into process_frame_synchronous before clearing
        std::this_thread::sleep_for(std::chrono::milliseconds(1 + iter * 2));
        pipeline.clear_work_queue();

        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (pipeline.is_busy() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        GazeFrameData* popped = nullptr;
        CHECK_FALSE(pipeline.pop_result(&popped));
        if (popped) {
            pipeline.release_frame_slot(popped);
        }
    }

    // Confirm all 3 pool slots remain recoverable after epoch invalidation
    GazeFrameData* s0 = pipeline.take_frame_slot();
    GazeFrameData* s1 = pipeline.take_frame_slot();
    GazeFrameData* s2 = pipeline.take_frame_slot();
    REQUIRE(s0 != nullptr);
    REQUIRE(s1 != nullptr);
    REQUIRE(s2 != nullptr);
    pipeline.release_frame_slot(s0);
    pipeline.release_frame_slot(s1);
    pipeline.release_frame_slot(s2);

    pipeline.stop();
}

TEST_CASE("Pipeline Long-Horizon Stability on Extreme Yaw and Portrait Pitch Fixtures (60 Frames)") {
    std::string yunet_path = get_model_path("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string lm_path = get_model_path("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");
    std::string gaze_path = get_model_path("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = get_model_path("project/addons/godot-gaze/models/open_closed_eye.ort");

    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    struct CaseSpec {
        const char *path;
        double camera_roll_deg;
    };
    const std::vector<CaseSpec> cases = {
        {"tests/resources/self_right_right.jpg", 0.0},
        {"tests/resources/landscape_nosetop_eyesdown.jpg", -90.0},
    };

    for (const auto &spec : cases) {
        TestImage img = load_test_image(spec.path);
        REQUIRE(img.valid());
        pipeline.reset_tracker();

        GazeFrameData d0;
        d0.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0);
        d0.camera_roll_deg = spec.camera_roll_deg;
        d0.auto_roll_enabled = true;
        pipeline.process_frame_synchronous(&d0);

        REQUIRE(d0.face_detected == true);
        REQUIRE(d0.has_landmarks_2d == true);
        REQUIRE(d0.tracking_mode == PipelineTrackingMode::SEEKING);

        const float base_h = d0.face_bbox.height;
        const double base_z = d0.head_translation.z;
        const GodotCameraVector3 base_fwd = (-d0.head_transform.basis.z).normalized();

        double z_f10 = base_z;
        for (int f = 1; f <= 60; ++f) {
            GazeFrameData d_curr;
            d_curr.set_cpu_frame(img.data.data(), img.width, img.height, PixelFormat::BGR8, 1.0 + f * 0.033);
            d_curr.camera_roll_deg = spec.camera_roll_deg;
            d_curr.auto_roll_enabled = true;
            pipeline.process_frame_synchronous(&d_curr);

            REQUIRE(d_curr.face_detected == true);
            CHECK_MESSAGE(d_curr.tracking_mode == PipelineTrackingMode::TRACKING,
                          spec.path, " frame ", f, " fell back to SEEKING");

            const GodotCameraVector3 cur_fwd = (-d_curr.head_transform.basis.z).normalized();
            const double dot_val = std::clamp(base_fwd.dot(cur_fwd), -1.0, 1.0);
            const double ang_deg = std::acos(dot_val) * RAD_TO_DEG;
            CHECK_MESSAGE(ang_deg <= 5.0, spec.path, " frame ", f, ": head forward drifted ", ang_deg, " deg");

            const float h_ratio = std::abs(d_curr.face_bbox.height - base_h) / base_h;
            const double z_ratio = std::abs(d_curr.head_translation.z - base_z) / std::abs(base_z);
            CHECK_MESSAGE(h_ratio <= 0.08f, spec.path, " frame ", f, ": bbox height drifted ", h_ratio * 100.0f, "%");
            CHECK_MESSAGE(z_ratio <= 0.08, spec.path, " frame ", f, ": head Z drifted ", z_ratio * 100.0, "%");

            if (f == 10) {
                z_f10 = d_curr.head_translation.z;
            } else if (f == 60) {
                const double z_steady_ratio = std::abs(d_curr.head_translation.z - z_f10) / std::abs(z_f10);
                CHECK_MESSAGE(z_steady_ratio <= 0.02, spec.path, ": head Z failed steady-state convergence ", z_steady_ratio * 100.0, "%");
            }
        }
    }
}




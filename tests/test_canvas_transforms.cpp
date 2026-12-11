/**
 * @file test_canvas_transforms.cpp
 * @brief Unit tests for production ProjectionEngine and OneEuroFilter contracts.
 */

#include "doctest.h"
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/transform2d.hpp>
#include "one_euro_filter.hpp"
#include "projection_engine.hpp"
#include <cmath>

using namespace Gaze;

TEST_CASE("Mouse Emulation: 1-Euro Filter Noise Suppression and Saccade Responsiveness")
{
    double freq = 60.0;
    double min_cutoff = 0.1;
    double beta = 0.005;
    double d_cutoff = 1.0;

    OneEuroFilter filter_x(freq, min_cutoff, beta, d_cutoff);

    double true_fixation = 500.0;
    double raw_sq_diff_sum = 0.0;
    double filtered_sq_diff_sum = 0.0;
    int fixation_frames = 60;

    for (int i = 0; i < fixation_frames; ++i) {
        double t = i * (1.0 / freq);
        double noise = 15.0 * std::sin(i * 1.5);
        double raw_val = true_fixation + noise;
        double filtered_val = filter_x.filter(raw_val, t);

        if (i >= 10) {
            raw_sq_diff_sum += (raw_val - true_fixation) * (raw_val - true_fixation);
            filtered_sq_diff_sum += (filtered_val - true_fixation) * (filtered_val - true_fixation);
        }
    }

    double raw_variance = raw_sq_diff_sum / (fixation_frames - 10);
    double filtered_variance = filtered_sq_diff_sum / (fixation_frames - 10);
    double noise_reduction = 1.0 - (filtered_variance / raw_variance);
    CHECK(noise_reduction >= 0.80);

    double saccade_target = 900.0;
    double t_saccade = fixation_frames * (1.0 / freq);
    filter_x.filter(saccade_target, t_saccade);
    double jump_f2 = filter_x.filter(saccade_target, t_saccade + 1.0 / freq);

    double jump_progress = (jump_f2 - true_fixation) / (saccade_target - true_fixation);
    CHECK(jump_progress >= 0.65);
}

TEST_CASE("Canvas Transforms: GazeDisplayServer Logical Coordinate Contract and Closed-Loop Emulation")
{
    godot::Vector2 screen_size_lpix(1512.0, 982.0);
    godot::Vector2 screen_size_mm(301.2141, 195.6298);
    godot::Vector2 window_offset_lpix(468.0, 319.0);
    godot::Vector2 canvas_size(1152.0, 648.0);
    godot::Vector2 render_target_size(1152.0, 648.0);

    godot::Transform2D final_xform(
        godot::Vector2(render_target_size.x / canvas_size.x, 0.0),
        godot::Vector2(0.0, render_target_size.y / canvas_size.y),
        godot::Vector2(0.0, 0.0)
    );
    godot::Transform2D canvas_inv = final_xform.affine_inverse();

    godot::Vector2 mouse_screen_lpix(905.0, 564.0);
    godot::Vector2 mouse_win_lpix = mouse_screen_lpix - window_offset_lpix;
    godot::Vector2 mouse_canvas = canvas_inv.xform(mouse_win_lpix);
    CHECK(mouse_canvas.x == doctest::Approx(437.0));
    CHECK(mouse_canvas.y == doctest::Approx(245.0));

    double dx_mm = (mouse_screen_lpix.x / screen_size_lpix.x - 0.5) * screen_size_mm.x;
    double dy_mm = (mouse_screen_lpix.y / screen_size_lpix.y - 0.5) * screen_size_mm.y;
    Gaze::GodotCameraVector3 target_cam(-dx_mm, -dy_mm, 0.0);
    Gaze::GodotCameraVector3 eye_origin(0.0, 0.0, -500.0);
    Gaze::GodotCameraVector3 gaze_dir = (target_cam - eye_origin).normalized();

    Gaze::ProjectionEngine engine;
    engine.set_screen_size_pixels(Gaze::GodotDisplayVector2(screen_size_lpix.x, screen_size_lpix.y));
    engine.set_screen_size_mm(Gaze::SpacedVector2<Gaze::Space::GodotDisplayMm>(screen_size_mm.x, screen_size_mm.y));
    engine.set_camera_placement(Gaze::CameraPlacement(Gaze::GodotCameraVector3(0.0, 0.0, 0.0)));

    Gaze::GodotDisplayVector2 projected_screen_px;
    REQUIRE(engine.project_gaze(eye_origin, gaze_dir, projected_screen_px));
    Gaze::GodotDisplayVector2 projected_win_px(
        projected_screen_px.x - window_offset_lpix.x,
        projected_screen_px.y - window_offset_lpix.y
    );
    CHECK(projected_win_px.x == doctest::Approx(mouse_win_lpix.x).epsilon(0.001));
    CHECK(projected_win_px.y == doctest::Approx(mouse_win_lpix.y).epsilon(0.001));

    godot::Vector2 projected_canvas = canvas_inv.xform(godot::Vector2(projected_win_px.x, projected_win_px.y));
    CHECK((projected_canvas - mouse_canvas).length() < 1e-4);
}

TEST_CASE("ProjectionEngine: Unclamped Screen Pixel Projection Contract")
{
    Gaze::ProjectionEngine engine;
    engine.set_screen_size_pixels(Gaze::GodotDisplayVector2(1512.0, 982.0));
    engine.set_screen_size_mm(Gaze::SpacedVector2<Gaze::Space::GodotDisplayMm>(301.5, 188.5));
    engine.set_camera_placement(Gaze::CameraPlacement(Gaze::GodotCameraVector3(0.0, 0.0, 0.0)));

    Gaze::GodotCameraVector3 eye_origin(0.0, 0.0, -500.0);

    Gaze::GodotCameraVector3 center_dir(0.0, 0.0, 1.0);
    Gaze::GodotDisplayVector2 center_px;
    REQUIRE(engine.project_gaze(eye_origin, center_dir, center_px));
    CHECK(center_px.x == doctest::Approx(756.0));
    CHECK(center_px.y == doctest::Approx(491.0));

    Gaze::GodotCameraVector3 offscreen_target_cam(250.0, 0.0, 0.0);
    Gaze::GodotCameraVector3 offscreen_dir = (offscreen_target_cam - eye_origin).normalized();
    Gaze::GodotDisplayVector2 offscreen_px;
    REQUIRE(engine.project_gaze(eye_origin, offscreen_dir, offscreen_px));

    CHECK(offscreen_px.x < 0.0);
    CHECK(offscreen_px.x == doctest::Approx(-497.66).epsilon(0.02));
    CHECK(std::abs(0.0 - offscreen_px.x) >= 50.0);
}

TEST_CASE("Mouse Emulation: Physical mm 1-Euro Filter DPI Invariance")
{
    auto simulate_mm_domain = [](double pitch_mm_per_px) -> double {
        OneEuroFilter filt_mm(60.0, 0.1, 0.025, 1.0);
        double phys_w = 500.0;
        double out_mm = 0.0;
        for (int i = 0; i < 12; ++i) {
            double t = i / 60.0;
            double raw_mm = (i < 10) ? 0.0 : 200.0;
            double raw_px = (raw_mm + phys_w * 0.5) / pitch_mm_per_px;
            double roundtrip_mm = raw_px * pitch_mm_per_px - phys_w * 0.5;
            out_mm = filt_mm.filter(roundtrip_mm, t);
        }
        return out_mm;
    };

    double out_hidpi_mm = simulate_mm_domain(0.10);
    double out_lodpi_mm = simulate_mm_domain(0.25);
    CHECK(std::abs(out_hidpi_mm - out_lodpi_mm) <= 1e-4);

    auto simulate_broken_px_domain = [](double pitch_mm_per_px) -> double {
        OneEuroFilter filt_px(60.0, 0.1, 0.005, 1.0);
        double phys_w = 500.0;
        double out_mm = 0.0;
        for (int i = 0; i < 12; ++i) {
            double t = i / 60.0;
            double raw_mm = (i < 10) ? 0.0 : 200.0;
            double raw_px = (raw_mm + phys_w * 0.5) / pitch_mm_per_px;
            double smoothed_px = filt_px.filter(raw_px, t);
            out_mm = smoothed_px * pitch_mm_per_px - phys_w * 0.5;
        }
        return out_mm;
    };
    double broken_hidpi_mm = simulate_broken_px_domain(0.10);
    double broken_lodpi_mm = simulate_broken_px_domain(0.25);
    CHECK(std::abs(broken_hidpi_mm - broken_lodpi_mm) >= 0.50);
}

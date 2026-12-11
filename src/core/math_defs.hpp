/**
 * @file math_defs.hpp
 * @brief Zero-Dependency Image and Geometric Math utilities
 *
 * Implements lightweight image warping, cropping, bilinear resizing,
 * and pinhole camera geometric utilities.
 */
#pragma once

#include <cmath>
#include <type_traits>
#include <cstdint>
#include <algorithm>

namespace Gaze
{

    static constexpr double PI = 3.14159265358979323846;
    static constexpr double DEG_TO_RAD = PI / 180.0;
    static constexpr double RAD_TO_DEG = 180.0 / PI;

    // Default horizontal field of view in degrees (standard webcam HFOV).
    static constexpr double DEFAULT_CAMERA_FOV_DEGREES = 65.0;

    // Computes focal length in pixels from camera sensor width and horizontal field of view.
    inline double get_focal_length_px(double width_px, double fov_degrees)
    {
        return width_px / (2.0 * std::tan(fov_degrees * DEG_TO_RAD * 0.5));
    }

    // Computes focal length of a scaled image: f' = f_original * (new_dim / original_dim)
    inline double get_focal_length_under_scaling(double f_original, double original_dim, double new_dim)
    {
        if (original_dim <= 0.0) return 0.0;
        return f_original * (new_dim / original_dim);
    }

    // Computes the expected pixel width of a credit card on screen for a given HFOV and distance
    inline double get_card_width_px(double fov_degrees, double card_distance_mm, double frame_width, double card_width_mm = 85.603)
    {
        if (card_distance_mm <= 0.0) return 0.0;
        double fov_rad = fov_degrees * DEG_TO_RAD;
        double denom = 2.0 * card_distance_mm * std::tan(fov_rad * 0.5);
        if (denom <= 0.0) return 0.0;
        return (frame_width * card_width_mm) / denom;
    }

    // Converts Diagonal FOV to Horizontal FOV given current aspect ratio
    inline double diagonal_to_horizontal_fov(double diagonal_fov_degrees, double width, double height)
    {
        if (width <= 0.0 || height <= 0.0 || diagonal_fov_degrees <= 0.0) return 0.0;
        double diag_rad = diagonal_fov_degrees * DEG_TO_RAD;
        double diag_px = std::sqrt(width * width + height * height);
        double h_fov_rad = 2.0 * std::atan((width / diag_px) * std::tan(diag_rad * 0.5));
        return h_fov_rad * RAD_TO_DEG;
    }

    // Binary-compatible layout with Godot's Rect2 class.
    // Storing sequentially as x, y (position) and width, height (size) is binary identical 
    // to a struct of two Vector2 components, allowing direct memory mapping.
    struct GazeRect
    {
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;

        constexpr GazeRect() = default;
        constexpr GazeRect(float px, float py, float pw, float ph) : x(px), y(py), width(pw), height(ph) {}

        constexpr float area() const
        {
            return width * height;
        }
    };

    /**
     * @brief Normalizes fixed camera mounting roll (degrees) to nearest orthogonal CW quadrant: {0, 90, 180, 270}.
     * Convention (matching Godot Image::rotate_90):
     *   0           = upright
     *   90          = rotate raw sensor image 90 deg CW to align sensor-up with display-up
     *   180         = rotate raw sensor image 180 deg
     *   270 (or -90)= rotate raw sensor image 90 deg CCW to align sensor-up with display-up
     */
    inline int normalize_orthogonal_roll_deg(double roll_deg)
    {
        long long q = std::llround(roll_deg / 90.0) % 4;
        if (q < 0) q += 4;
        return static_cast<int>(q * 90);
    }

    static_assert(std::is_standard_layout<GazeRect>::value, "GazeRect must be standard-layout");
    static_assert(std::is_trivially_copyable<GazeRect>::value, "GazeRect must be trivially copyable");

} // namespace Gaze

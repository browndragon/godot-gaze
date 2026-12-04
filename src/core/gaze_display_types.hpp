#pragma once

#include <cstdint>

namespace Gaze {

/**
 * @struct GazeDisplayMetrics
 * @brief Represents physical dimensions (mm), resolution in Godot Window Pixels (win_px), and HiDPI scale factor of a display.
 */
struct GazeDisplayMetrics {
    double width_mm = 0.0;
    double height_mm = 0.0;
    int pixel_width = 0;
    int pixel_height = 0;
    double scale_factor = 1.0;
};

/**
 * @struct GazeWindowRect
 * @brief Represents position and dimensions of the drawable window client area in desktop Godot Window Pixels (win_px),
 *        excluding OS window borders, titlebars, or browser chrome.
 */
struct GazeWindowRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

/**
 * @struct GazeMousePoint
 * @brief Represents OS mouse cursor position in desktop Godot Window Pixels (win_px).
 */
struct GazeMousePoint {
    double x = 0.0;
    double y = 0.0;
    bool valid = false;
};

} // namespace Gaze

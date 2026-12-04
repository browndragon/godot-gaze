#pragma once

#include "gaze_display_types.hpp"

namespace Gaze {

/**
 * @brief Construct display metrics in Godot Window Pixels (win_px) and millimeters from per-axis DPI.
 *        Returns zero-initialized metrics if any input dimension, DPI, or scale factor is invalid.
 */
GazeDisplayMetrics metrics_from_dpi(
    int width_px,
    int height_px,
    double dpi_x,
    double dpi_y,
    double scale_factor
);

/**
 * @brief Convert UIKit screen/window bounds in points and scale factor into oriented backing pixels (win_px) and mm.
 *        Returns zero-initialized metrics if any input is non-finite or non-positive.
 */
GazeDisplayMetrics metrics_from_ios_points(
    double width_pt,
    double height_pt,
    double scale,
    double ppi
);

/**
 * @brief Convert a Cocoa bottom-left point-space rectangle into Godot global top-left desktop pixels (win_px).
 */
GazeWindowRect cocoa_rect_to_desktop_px(
    double x_pt,
    double y_pt,
    double w_pt,
    double h_pt,
    double primary_origin_x_pt,
    double primary_origin_y_pt,
    double primary_height_pt,
    double screen_scale
);

/**
 * @brief Convert a Cocoa bottom-left cursor location into Godot global top-left desktop pixels (win_px)
 *        using the backing scale factor of the screen containing the cursor.
 */
GazeMousePoint cocoa_point_to_desktop_px(
    double x_pt,
    double y_pt,
    double primary_origin_x_pt,
    double primary_origin_y_pt,
    double primary_height_pt,
    double cursor_screen_scale
);

} // namespace Gaze

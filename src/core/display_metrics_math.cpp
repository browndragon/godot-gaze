#include "display_metrics_math.hpp"

#include <cmath>

namespace Gaze {

namespace {

bool is_positive_finite(double value) {
    return std::isfinite(value) && value > 0.0;
}

} // namespace

GazeDisplayMetrics metrics_from_dpi(
    int width_px,
    int height_px,
    double dpi_x,
    double dpi_y,
    double scale_factor
) {
    if (width_px <= 0 || height_px <= 0 ||
        !is_positive_finite(dpi_x) || !is_positive_finite(dpi_y) ||
        !is_positive_finite(scale_factor)) {
        return GazeDisplayMetrics{};
    }

    constexpr double kMmPerInch = 25.4;
    GazeDisplayMetrics metrics;
    metrics.pixel_width = width_px;
    metrics.pixel_height = height_px;
    metrics.scale_factor = scale_factor;
    metrics.width_mm = (static_cast<double>(width_px) / dpi_x) * kMmPerInch;
    metrics.height_mm = (static_cast<double>(height_px) / dpi_y) * kMmPerInch;
    return metrics;
}

GazeDisplayMetrics metrics_from_ios_points(
    double width_pt,
    double height_pt,
    double scale,
    double ppi
) {
    if (!is_positive_finite(width_pt) || !is_positive_finite(height_pt) ||
        !is_positive_finite(scale) || !is_positive_finite(ppi)) {
        return GazeDisplayMetrics{};
    }

    int backing_w = static_cast<int>(std::round(width_pt * scale));
    int backing_h = static_cast<int>(std::round(height_pt * scale));
    return metrics_from_dpi(backing_w, backing_h, ppi, ppi, scale);
}

GazeWindowRect cocoa_rect_to_desktop_px(
    double x_pt,
    double y_pt,
    double w_pt,
    double h_pt,
    double primary_origin_x_pt,
    double primary_origin_y_pt,
    double primary_height_pt,
    double screen_scale
) {
    if (!std::isfinite(x_pt) || !std::isfinite(y_pt) ||
        !is_positive_finite(w_pt) || !is_positive_finite(h_pt) ||
        !std::isfinite(primary_origin_x_pt) || !std::isfinite(primary_origin_y_pt) ||
        !is_positive_finite(primary_height_pt) || !is_positive_finite(screen_scale)) {
        return GazeWindowRect{};
    }

    // Cocoa global origin is bottom-left of the primary screen; Godot desktop origin is top-left of primary.
    double primary_top_pt = primary_origin_y_pt + primary_height_pt;
    double rect_top_pt = y_pt + h_pt;

    GazeWindowRect rect;
    rect.x = static_cast<int>(std::round((x_pt - primary_origin_x_pt) * screen_scale));
    rect.y = static_cast<int>(std::round((primary_top_pt - rect_top_pt) * screen_scale));
    rect.width = static_cast<int>(std::round(w_pt * screen_scale));
    rect.height = static_cast<int>(std::round(h_pt * screen_scale));
    return rect;
}

GazeMousePoint cocoa_point_to_desktop_px(
    double x_pt,
    double y_pt,
    double primary_origin_x_pt,
    double primary_origin_y_pt,
    double primary_height_pt,
    double cursor_screen_scale
) {
    if (!std::isfinite(x_pt) || !std::isfinite(y_pt) ||
        !std::isfinite(primary_origin_x_pt) || !std::isfinite(primary_origin_y_pt) ||
        !is_positive_finite(primary_height_pt) || !is_positive_finite(cursor_screen_scale)) {
        return GazeMousePoint{0.0, 0.0, false};
    }

    double primary_top_pt = primary_origin_y_pt + primary_height_pt;
    GazeMousePoint pt;
    pt.x = (x_pt - primary_origin_x_pt) * cursor_screen_scale;
    pt.y = (primary_top_pt - y_pt) * cursor_screen_scale;
    pt.valid = true;
    return pt;
}

} // namespace Gaze

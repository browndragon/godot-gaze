#include "../godot/gaze_display_server.hpp"
#include "gaze_display_ios.hpp"

namespace godot {

Gaze::GazeDisplayMetrics GazeDisplayServer::query_display_metrics(int p_screen) const {
    Gaze::GazeDisplayMetrics metrics = Gaze::gaze_ios_get_display_metrics(p_screen);
    if (metrics.pixel_width > 0 && metrics.pixel_height > 0) {
        return metrics;
    }
    return default_display_metrics(p_screen);
}

Gaze::GazeWindowRect GazeDisplayServer::query_window_rect(int p_window) const {
    Gaze::GazeWindowRect rect = Gaze::gaze_ios_get_window_rect(p_window);
    if (rect.width > 0 && rect.height > 0) {
        return rect;
    }
    return default_window_rect(p_window);
}

Gaze::GazeMousePoint GazeDisplayServer::query_mouse_position() const {
    return Gaze::gaze_ios_get_mouse_position();
}

int64_t GazeDisplayServer::query_mouse_button_state() const {
    return Gaze::gaze_ios_get_mouse_button_state();
}

} // namespace godot

#include "../godot/gaze_display_server.hpp"
#include "gaze_display_macos.hpp"

namespace godot {

Gaze::GazeDisplayMetrics GazeDisplayServer::query_display_metrics(int p_screen) const {
    return Gaze::gaze_macos_get_display_metrics(p_screen);
}

Gaze::GazeWindowRect GazeDisplayServer::query_window_rect(int p_window) const {
    Gaze::GazeWindowRect rect = Gaze::gaze_macos_get_window_rect(p_window);
    if (rect.width > 0 && rect.height > 0) {
        return rect;
    }
    return default_window_rect(p_window);
}

Gaze::GazeMousePoint GazeDisplayServer::query_mouse_position() const {
    return Gaze::gaze_macos_get_mouse_position();
}

int64_t GazeDisplayServer::query_mouse_button_state() const {
    return Gaze::gaze_macos_get_mouse_button_state();
}

} // namespace godot

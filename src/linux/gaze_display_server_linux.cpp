#include "../godot/gaze_display_server.hpp"

namespace godot {

// Godot 4 DisplayServerX11 and DisplayServerWayland both derive screen DPI from hardware EDID
// and report window client rects and pointer coordinates directly in Godot Window Pixels (win_px).
Gaze::GazeDisplayMetrics GazeDisplayServer::query_display_metrics(int p_screen) const {
    return default_display_metrics(p_screen);
}

Gaze::GazeWindowRect GazeDisplayServer::query_window_rect(int p_window) const {
    return default_window_rect(p_window);
}

Gaze::GazeMousePoint GazeDisplayServer::query_mouse_position() const {
    return default_mouse_position();
}

int64_t GazeDisplayServer::query_mouse_button_state() const {
    return default_mouse_button_state();
}

} // namespace godot

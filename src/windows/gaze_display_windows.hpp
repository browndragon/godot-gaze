#pragma once

#include "../core/gaze_display_types.hpp"
#include <cstdint>

namespace Gaze {

GazeDisplayMetrics gaze_windows_get_display_metrics(int screen_index = 0);
GazeWindowRect gaze_windows_get_window_rect(int window_index = 0, uintptr_t native_hwnd = 0);
GazeMousePoint gaze_windows_get_mouse_position();
int64_t gaze_windows_get_mouse_button_state();

} // namespace Gaze

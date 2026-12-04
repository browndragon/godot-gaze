#pragma once

#include "../core/gaze_display_types.hpp"
#include <cstdint>
#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector3.hpp>
#include <godot_cpp/variant/rect2i.hpp>

namespace godot {

class CanvasItem;

/**
 * @class GazeDisplayServer
 * @brief Singleton query server providing physical display geometry, scale factors, and hardware camera offsets.
 *
 * All pixel-denominated methods operate in Godot Window Pixels (`win_px`) — the exact coordinate space
 * expected by `root->get_final_transform()` and mouse events on the active platform (native backing pixels
 * on macOS/Windows/Linux/Android/iOS, CSS pixels on Web).
 *
 * Platform-specific overrides are compiled statically via `src/<platform>/gaze_display_server_<platform>.cpp`,
 * defining the protected `query_*` methods below and forwarding uncustomized queries to `default_*`.
 */
class GazeDisplayServer : public Object {
    GDCLASS(GazeDisplayServer, Object);

private:
    static GazeDisplayServer *singleton;

protected:
    static void _bind_methods();

    // Shared Godot DisplayServer defaults (zero fake hardcoded resolutions).
    int resolve_screen_index(int p_screen) const;
    bool is_headless() const;
    uintptr_t native_window_handle(int p_window) const;
    Gaze::GazeDisplayMetrics default_display_metrics(int p_screen) const;
    Gaze::GazeWindowRect default_window_rect(int p_window) const;
    Gaze::GazeMousePoint default_mouse_position() const;
    int64_t default_mouse_button_state() const;

    // Implemented statically per target platform by src/<platform>/gaze_display_server_<platform>.cpp.
    Gaze::GazeDisplayMetrics query_display_metrics(int p_screen) const;
    Gaze::GazeWindowRect query_window_rect(int p_window) const;
    Gaze::GazeMousePoint query_mouse_position() const;
    int64_t query_mouse_button_state() const;

public:
    GazeDisplayServer();
    virtual ~GazeDisplayServer();

    /**
     * @brief Get the GazeDisplayServer global singleton instance.
     * @return Pointer to the singleton instance.
     */
    static GazeDisplayServer *get_singleton();

    /**
     * @brief Retrieve physical screen dimensions in millimeters.
     * @param p_screen Screen index (-1 for default/current screen).
     * @return Screen size Vector2(width_mm, height_mm).
     */
    virtual Vector2 get_screen_size_mm(int p_screen = -1) const;

    /**
     * @brief Retrieve screen dimensions in Godot Window Pixels (win_px).
     * @param p_screen Screen index (-1 for default/current screen).
     * @return Screen resolution Vector2(width_px, height_px).
     */
    virtual Vector2 get_screen_size_pixels(int p_screen = -1) const;

    /**
     * @brief Retrieve physical pixel pitch in millimeters per Godot Window Pixel (mm / win_px).
     * @param p_screen Screen index (-1 for default/current screen).
     * @return Vector2(pitch_x_mm, pitch_y_mm).
     */
    virtual Vector2 get_pixel_pitch_mm(int p_screen = -1) const;

    /**
     * @brief Retrieve screen HiDPI scale factor.
     * @param p_screen Screen index (-1 for default/current screen).
     * @return Scale factor double.
     */
    virtual double get_screen_scale(int p_screen = -1) const;

    /**
     * @brief Retrieve application window client rectangle in Godot Window Pixels (win_px),
     *        relative to desktop origin and excluding OS borders/titlebar/chrome.
     * @param p_window Window index.
     * @return Window Rect2i(x, y, width, height).
     */
    virtual Rect2i get_window_rect_pixels(int p_window = 0) const;

    /**
     * @brief Retrieve the default hardware camera placement offset for the display.
     * @param p_screen Screen index (-1 for default/current screen).
     * @return Camera offset Vector3 in millimeters.
     */
    virtual Vector3 get_default_camera_offset_mm(int p_screen = -1) const;

    /**
     * @brief Retrieve the current mouse cursor position in desktop Godot Window Pixels (win_px).
     * @return Screen mouse position Vector2(x, y).
     */
    virtual Vector2 mouse_get_position() const;

    /**
     * @brief Retrieve the current mouse cursor position relative to the application window client area in win_px.
     * @param p_window Window index.
     * @return Window mouse position Vector2(x, y).
     */
    virtual Vector2 get_window_mouse_position(int p_window = 0) const;

    /**
     * @brief Retrieve the bitmask of currently pressed mouse buttons directly from the OS/DisplayServer.
     * @return Bitmask of pressed mouse buttons.
     */
    virtual int64_t mouse_get_button_state() const;

    /**
     * @brief Dispatch emulated synthetic mouse motion to the engine input queue.
     * @param p_position Canonical canvas position.
     * @param p_relative Relative motion vector.
     * @param p_velocity Velocity vector.
     */
    virtual void parse_mouse_motion(const Vector2 &p_position, const Vector2 &p_relative, const Vector2 &p_velocity);

    /**
     * @brief Dispatch emulated synthetic mouse button event to the engine input queue.
     * @param p_button Mouse button index.
     * @param p_pressed True for press, false for release.
     * @param p_position Canvas position where the click occurred.
     */
    virtual void parse_mouse_button(int64_t p_button, bool p_pressed, const Vector2 &p_position);

    /**
     * @brief Transform a window-local coordinate in win_px to canonical viewport canvas space.
     * @param p_win_pos Window position in win_px.
     * @param p_local_to Optional target CanvasItem (null for root viewport canvas space).
     * @return Canonical canvas coordinate.
     */
    virtual Vector2 window_px_to_canvas(const Vector2 &p_win_pos, const CanvasItem *p_local_to = nullptr) const;
};

} // namespace godot

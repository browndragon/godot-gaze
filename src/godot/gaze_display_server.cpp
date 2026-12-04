#include "gaze_display_server.hpp"
#include "register_types.hpp"
#include "../core/display_metrics_math.hpp"
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/input.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/input_event_mouse_button.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/canvas_item.hpp>

namespace godot {

GazeDisplayServer *GazeDisplayServer::singleton = nullptr;

namespace {

DisplayServer *get_godot_display_server() {
    Engine *engine = Engine::get_singleton();
    if (engine && engine->has_singleton("DisplayServer")) {
        return DisplayServer::get_singleton();
    }
    return nullptr;
}

} // namespace

void GazeDisplayServer::_bind_methods() {
    ClassDB::bind_method(D_METHOD("get_screen_size_mm", "screen"), &GazeDisplayServer::get_screen_size_mm, DEFVAL(-1));
    ClassDB::bind_method(D_METHOD("get_screen_size_pixels", "screen"), &GazeDisplayServer::get_screen_size_pixels, DEFVAL(-1));
    ClassDB::bind_method(D_METHOD("get_pixel_pitch_mm", "screen"), &GazeDisplayServer::get_pixel_pitch_mm, DEFVAL(-1));
    ClassDB::bind_method(D_METHOD("get_screen_scale", "screen"), &GazeDisplayServer::get_screen_scale, DEFVAL(-1));
    ClassDB::bind_method(D_METHOD("get_window_rect_pixels", "window"), &GazeDisplayServer::get_window_rect_pixels, DEFVAL(0));
    ClassDB::bind_method(D_METHOD("get_default_camera_offset_mm", "screen"), &GazeDisplayServer::get_default_camera_offset_mm, DEFVAL(-1));
    ClassDB::bind_method(D_METHOD("mouse_get_position"), &GazeDisplayServer::mouse_get_position);
    ClassDB::bind_method(D_METHOD("get_window_mouse_position", "window"), &GazeDisplayServer::get_window_mouse_position, DEFVAL(0));
    ClassDB::bind_method(D_METHOD("mouse_get_button_state"), &GazeDisplayServer::mouse_get_button_state);
    ClassDB::bind_method(D_METHOD("parse_mouse_motion", "position", "relative", "velocity"), &GazeDisplayServer::parse_mouse_motion);
    ClassDB::bind_method(D_METHOD("parse_mouse_button", "button", "pressed", "position"), &GazeDisplayServer::parse_mouse_button);
    ClassDB::bind_method(D_METHOD("window_px_to_canvas", "win_pos", "local_to"), &GazeDisplayServer::window_px_to_canvas, DEFVAL(nullptr));
}

GazeDisplayServer *GazeDisplayServer::get_singleton() {
    if (!singleton) {
        setup_gaze_singletons();
    }
    Engine *engine = Engine::get_singleton();
    if (engine && engine->has_singleton("GazeDisplayServer")) {
        return Object::cast_to<GazeDisplayServer>(engine->get_singleton("GazeDisplayServer"));
    }
    return singleton;
}

GazeDisplayServer::GazeDisplayServer() {
    if (singleton == nullptr) {
        singleton = this;
    }
}

GazeDisplayServer::~GazeDisplayServer() {
    if (singleton == this) {
        singleton = nullptr;
    }
}

int GazeDisplayServer::resolve_screen_index(int p_screen) const {
    if (p_screen >= 0) {
        return p_screen;
    }
    DisplayServer *ds = get_godot_display_server();
    if (ds) {
        int cur = ds->window_get_current_screen();
        if (cur >= 0) {
            return cur;
        }
    }
    return 0;
}

bool GazeDisplayServer::is_headless() const {
    DisplayServer *ds = get_godot_display_server();
    return ds && ds->get_name() == "headless";
}

uintptr_t GazeDisplayServer::native_window_handle(int p_window) const {
    DisplayServer *ds = get_godot_display_server();
    if (!ds || ds->get_name() == "headless") {
        return 0;
    }
    int64_t handle = ds->window_get_native_handle(DisplayServer::WINDOW_HANDLE, p_window);
    return (handle != 0) ? static_cast<uintptr_t>(handle) : 0;
}

Gaze::GazeDisplayMetrics GazeDisplayServer::default_display_metrics(int p_screen) const {
    DisplayServer *ds = get_godot_display_server();
    if (!ds || ds->get_name() == "headless") {
        return Gaze::GazeDisplayMetrics{};
    }

    int screen_idx = resolve_screen_index(p_screen);
    Vector2i px = ds->screen_get_size(screen_idx);
    if (px.x <= 0 || px.y <= 0) {
        return Gaze::GazeDisplayMetrics{};
    }

    int dpi = ds->screen_get_dpi(screen_idx);
    double effective_dpi = (dpi > 0) ? static_cast<double>(dpi) : 96.0;
    double scale = ds->screen_get_scale(screen_idx);
    if (scale <= 0.0) {
        scale = 1.0;
    }

    return Gaze::metrics_from_dpi(px.x, px.y, effective_dpi, effective_dpi, scale);
}

Gaze::GazeWindowRect GazeDisplayServer::default_window_rect(int p_window) const {
    DisplayServer *ds = get_godot_display_server();
    if (!ds || ds->get_name() == "headless") {
        return Gaze::GazeWindowRect{};
    }
    Vector2i pos = ds->window_get_position(p_window);
    Vector2i sz = ds->window_get_size(p_window);
    if (sz.x <= 0 || sz.y <= 0) {
        return Gaze::GazeWindowRect{};
    }
    return Gaze::GazeWindowRect{pos.x, pos.y, sz.x, sz.y};
}

Gaze::GazeMousePoint GazeDisplayServer::default_mouse_position() const {
    DisplayServer *ds = get_godot_display_server();
    if (!ds || ds->get_name() == "headless") {
        return Gaze::GazeMousePoint{0.0, 0.0, false};
    }
    Vector2i p = ds->mouse_get_position();
    return Gaze::GazeMousePoint{static_cast<double>(p.x), static_cast<double>(p.y), true};
}

int64_t GazeDisplayServer::default_mouse_button_state() const {
    DisplayServer *ds = get_godot_display_server();
    if (!ds || ds->get_name() == "headless") {
        return 0;
    }
    return static_cast<int64_t>(ds->mouse_get_button_state());
}

Vector2 GazeDisplayServer::get_screen_size_mm(int p_screen) const {
    Gaze::GazeDisplayMetrics metrics = query_display_metrics(resolve_screen_index(p_screen));
    return Vector2(metrics.width_mm, metrics.height_mm);
}

Vector2 GazeDisplayServer::get_screen_size_pixels(int p_screen) const {
    int screen_idx = resolve_screen_index(p_screen);
    Gaze::GazeDisplayMetrics metrics = query_display_metrics(screen_idx);
    if (metrics.pixel_width > 0 && metrics.pixel_height > 0) {
        return Vector2(metrics.pixel_width, metrics.pixel_height);
    }

    DisplayServer *ds = get_godot_display_server();
    if (ds && ds->get_name() != "headless") {
        Vector2i sz = ds->screen_get_size(screen_idx);
        if (sz.x > 0 && sz.y > 0) {
            return Vector2(sz.x, sz.y);
        }
    }
    return Vector2(0.0, 0.0);
}

Vector2 GazeDisplayServer::get_pixel_pitch_mm(int p_screen) const {
    Vector2 mm = get_screen_size_mm(p_screen);
    Vector2 px = get_screen_size_pixels(p_screen);
    double pitch_x = (px.x > 0.0 && mm.x > 0.0) ? (mm.x / px.x) : 0.0;
    double pitch_y = (px.y > 0.0 && mm.y > 0.0) ? (mm.y / px.y) : 0.0;
    return Vector2(pitch_x, pitch_y);
}

double GazeDisplayServer::get_screen_scale(int p_screen) const {
    int screen_idx = resolve_screen_index(p_screen);
    Gaze::GazeDisplayMetrics metrics = query_display_metrics(screen_idx);
    if (metrics.scale_factor > 0.0) {
        return metrics.scale_factor;
    }

    DisplayServer *ds = get_godot_display_server();
    if (ds && ds->get_name() != "headless") {
        double scale = ds->screen_get_scale(screen_idx);
        if (scale > 0.0) {
            return scale;
        }
    }
    return 1.0;
}

Rect2i GazeDisplayServer::get_window_rect_pixels(int p_window) const {
    if (is_headless()) {
        Vector2 scr_sz = get_screen_size_pixels(0);
        return Rect2i(0, 0, (int)scr_sz.x, (int)scr_sz.y);
    }

    Gaze::GazeWindowRect rect = query_window_rect(p_window);
    if (rect.width > 0 && rect.height > 0) {
        return Rect2i(rect.x, rect.y, rect.width, rect.height);
    }

    Vector2 scr_sz = get_screen_size_pixels(0);
    return Rect2i(0, 0, (int)scr_sz.x, (int)scr_sz.y);
}

Vector3 GazeDisplayServer::get_default_camera_offset_mm(int p_screen) const {
    return Vector3(0.0, 0.0, 0.0);
}

Vector2 GazeDisplayServer::mouse_get_position() const {
    if (is_headless()) {
        return Vector2(0.0, 0.0);
    }
    Gaze::GazeMousePoint pt = query_mouse_position();
    if (pt.valid) {
        return Vector2(pt.x, pt.y);
    }
    return Vector2(0.0, 0.0);
}

Vector2 GazeDisplayServer::get_window_mouse_position(int p_window) const {
    Rect2i win_rect = get_window_rect_pixels(p_window);
    return mouse_get_position() - Vector2(win_rect.position.x, win_rect.position.y);
}

int64_t GazeDisplayServer::mouse_get_button_state() const {
    if (is_headless()) {
        return 0;
    }
    return query_mouse_button_state();
}

void GazeDisplayServer::parse_mouse_motion(const Vector2 &p_position, const Vector2 &p_relative, const Vector2 &p_velocity) {
    Input *input = Input::get_singleton();
    if (!input) return;
    Ref<InputEventMouseMotion> mm;
    mm.instantiate();
    mm->set_device(-1);
    mm->set_meta("synthetic_gaze", true);
    mm->set_position(p_position);
    mm->set_global_position(p_position);
    mm->set_relative(p_relative);
    mm->set_velocity(p_velocity);
    input->parse_input_event(mm);
}

void GazeDisplayServer::parse_mouse_button(int64_t p_button, bool p_pressed, const Vector2 &p_position) {
    Input *input = Input::get_singleton();
    if (!input) return;
    Ref<InputEventMouseButton> mb;
    mb.instantiate();
    mb->set_device(-1);
    mb->set_meta("synthetic_gaze", true);
    mb->set_button_index((MouseButton)p_button);
    mb->set_pressed(p_pressed);
    mb->set_position(p_position);
    mb->set_global_position(p_position);
    input->parse_input_event(mb);
}

Vector2 GazeDisplayServer::window_px_to_canvas(const Vector2 &p_win_pos, const CanvasItem *p_local_to) const {
    SceneTree *st = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
    Vector2 canvas_pos = p_win_pos;
    if (st && st->get_root()) {
        canvas_pos = st->get_root()->get_final_transform().affine_inverse().xform(p_win_pos);
    }
    if (p_local_to) {
        canvas_pos = p_local_to->get_global_transform_with_canvas().affine_inverse().xform(canvas_pos);
    }
    return canvas_pos;
}

} // namespace godot

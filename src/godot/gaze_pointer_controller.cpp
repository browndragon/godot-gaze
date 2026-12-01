#include "gaze_pointer_controller.hpp"
#include <godot_cpp/classes/input.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <algorithm>

namespace godot {

static Vector2 _screen_center_mm_to_window_px_ctrl(
    const Vector2 &p_mm_center,
    const Vector2 &p_win_pos,
    const Vector2 &p_pitch_mm,
    const Vector2 &p_phys_sz_mm
) {
    Vector2 screen_px(
        (p_mm_center.x + p_phys_sz_mm.x * 0.5f) / p_pitch_mm.x,
        (p_mm_center.y + p_phys_sz_mm.y * 0.5f) / p_pitch_mm.y
    );
    return screen_px - p_win_pos;
}

GazePointerController::GazePointerController() {
    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps) {
        if (ps->has_setting("gaze/pointing/emulate_gaze_from_mouse")) {
            emulate_gaze_from_mouse = ps->get_setting("gaze/pointing/emulate_gaze_from_mouse");
        }
        if (ps->has_setting("gaze/pointing/emulate_mouse_from_gaze")) {
            emulate_mouse_from_gaze = ps->get_setting("gaze/pointing/emulate_mouse_from_gaze");
        }
        if (ps->has_setting("gaze/pointing/default_clamping")) {
            default_clamping = ps->get_setting("gaze/pointing/default_clamping");
        }
        if (ps->has_setting("gaze/pointing/mouse_stillness_duration_sec")) {
            mouse_emulation.set_stillness_duration(ps->get_setting("gaze/pointing/mouse_stillness_duration_sec"));
        }
        if (ps->has_setting("gaze/pointing/mouse_stillness_threshold_px")) {
            mouse_emulation.set_stillness_threshold(ps->get_setting("gaze/pointing/mouse_stillness_threshold_px"));
        }
        if (ps->has_setting("gaze/pointing/mouse_emulation_transition_sec")) {
            mouse_emulation.set_transition_duration(ps->get_setting("gaze/pointing/mouse_emulation_transition_sec"));
        }
    }

    // Dedicated independent 1-Euro filter exclusively for mouse emulation in physical mm.
    // beta_mm = 0.025 s/mm matches 0.005 s/px at a 0.20 mm/px desktop reference display while remaining DPI-invariant.
    mouse_filter_x = std::make_unique<OneEuroFilter>(60.0, 0.1, 0.025, 1.0);
    mouse_filter_y = std::make_unique<OneEuroFilter>(60.0, 0.1, 0.025, 1.0);
}

void GazePointerController::set_emulate_gaze_from_mouse(bool p_enable) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    emulate_gaze_from_mouse = p_enable;
    if (!p_enable) {
        mouse_emulation.reset();
    }
}

bool GazePointerController::get_emulate_gaze_from_mouse() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return emulate_gaze_from_mouse;
}

bool GazePointerController::is_mouse_emulated() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return mouse_emulation.is_emulation_active();
}

void GazePointerController::set_emulate_mouse_from_gaze(bool p_enable) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    emulate_mouse_from_gaze = p_enable;
}

bool GazePointerController::get_emulate_mouse_from_gaze() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return emulate_mouse_from_gaze;
}

void GazePointerController::set_default_clamping(bool p_clamping) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    default_clamping = p_clamping;
}

bool GazePointerController::is_clamping_by_default() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return default_clamping;
}

bool GazePointerController::is_physical_mouse_still() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return mouse_emulation.is_physical_mouse_still();
}

bool GazePointerController::is_physical_mouse_active() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return mouse_emulation.is_physical_mouse_active();
}

void GazePointerController::set_mouse_stillness_duration(float p_sec) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    mouse_emulation.set_stillness_duration(p_sec);
}

float GazePointerController::get_mouse_stillness_duration() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return mouse_emulation.get_stillness_duration();
}

void GazePointerController::set_mouse_stillness_threshold_px(float p_px) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    mouse_emulation.set_stillness_threshold(p_px);
}

float GazePointerController::get_mouse_stillness_threshold_px() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return mouse_emulation.get_stillness_threshold();
}

void GazePointerController::set_mouse_emulation_transition_sec(float p_sec) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    mouse_emulation.set_transition_duration(p_sec);
}

float GazePointerController::get_mouse_emulation_transition_sec() const {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    return mouse_emulation.get_transition_duration();
}

void GazePointerController::update_arbitration(
    double p_delta_sec,
    bool p_camera_tracking_active,
    bool p_face_detected,
    GazeDisplayServer *p_gds
) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    mouse_emulation.update(
        p_delta_sec,
        p_camera_tracking_active,
        p_face_detected,
        emulate_gaze_from_mouse,
        emulate_mouse_from_gaze,
        p_gds
    );
}

void GazePointerController::notify_camera_event(const Ref<InputEventGazeBase> &p_cam_event, uint64_t p_face_detected_usec) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    last_camera_face_detected_usec = p_face_detected_usec;
    mouse_emulation.notify_camera_event(p_cam_event);
}

GazePointerController::PointerDispatchActions GazePointerController::process_camera_gaze_for_mouse(
    uint64_t p_now_usec,
    bool p_gaze_success,
    const Vector2 &p_raw_mm,
    const Ref<GazeDeviceProfile> &p_profile,
    GazeDisplayServer *p_gds,
    const Vector2 &p_canonical_viewport_size,
    float p_left_openness,
    float p_right_openness
) {
    PointerDispatchActions actions;
    std::lock_guard<std::mutex> lock(pointer_mutex);
    if (!emulate_mouse_from_gaze || !Input::get_singleton()) {
        return actions;
    }

    if (mouse_emulation.is_physical_mouse_still()) {
        double t_sec = static_cast<double>(p_now_usec) / 1000000.0;
        Vector2 pitch = p_profile.is_valid() ? p_profile->get_pixel_pitch_mm() : Vector2(0.25f, 0.25f);
        Vector2 phys_sz = p_profile.is_valid() ? p_profile->get_physical_size_mm() : Vector2(1920.0f * 0.25f, 1080.0f * 0.25f);
        bool valid_gaze_mm = p_gaze_success && p_raw_mm.is_finite() && pitch.x > 0.0f && pitch.y > 0.0f;

        if (valid_gaze_mm) {
            Vector2 win_pos = p_gds ? Vector2(p_gds->get_window_rect_pixels().position) : Vector2(0.0f, 0.0f);
            Vector2 win_size = p_gds ? Vector2(p_gds->get_window_rect_pixels().size) : Vector2(0.0f, 0.0f);
            if (win_size.x <= 0.0f || win_size.y <= 0.0f) {
                win_size = p_canonical_viewport_size;
            }

            auto mm_to_clamped_win_px = [&](const Vector2 &p_mm) -> Vector2 {
                Vector2 win_px = _screen_center_mm_to_window_px_ctrl(p_mm, win_pos, pitch, phys_sz);
                if (win_size.x > 0.0f && win_size.y > 0.0f) {
                    win_px.x = std::clamp(win_px.x, 0.0f, win_size.x - 1e-4f);
                    win_px.y = std::clamp(win_px.y, 0.0f, win_size.y - 1e-4f);
                }
                return win_px;
            };

            bool recentered_now = false;
            if (mouse_filter_recenter_needed) {
                if (mouse_filter_x) mouse_filter_x->reset();
                if (mouse_filter_y) mouse_filter_y->reset();
                mouse_filter_recenter_needed = false;
                last_emulated_mouse_pos = mm_to_clamped_win_px(p_raw_mm);
                recentered_now = true;
            }

            Vector2 smoothed_mm = p_raw_mm;
            if (mouse_filter_x && mouse_filter_y) {
                smoothed_mm = Vector2(
                    static_cast<float>(mouse_filter_x->filter(p_raw_mm.x, t_sec)),
                    static_cast<float>(mouse_filter_y->filter(p_raw_mm.y, t_sec))
                );
            }

            Vector2 final_mouse_pos = mm_to_clamped_win_px(smoothed_mm);
            if (recentered_now) {
                last_emulated_mouse_pos = final_mouse_pos;
            }
            Vector2 rel = final_mouse_pos - last_emulated_mouse_pos;
            last_emulated_mouse_pos = final_mouse_pos;
            float dt_event = (!recentered_now && last_emulated_mouse_time_usec > 0 && p_now_usec > last_emulated_mouse_time_usec)
                ? static_cast<float>(p_now_usec - last_emulated_mouse_time_usec) / 1000000.0f
                : 0.016667f;
            if (dt_event < 0.0001f) dt_event = 0.0001f;
            last_emulated_mouse_time_usec = p_now_usec;
            Vector2 vel = rel / dt_event;

            if (p_gds) {
                actions.send_motion = true;
                actions.motion_pos = final_mouse_pos;
                actions.motion_rel = rel;
                actions.motion_vel = vel;
            }
        } else {
            mouse_filter_recenter_needed = true;
        }

        if (p_gds) {
            Gaze::BlinkStateMachine::Action blink_act = blink_state_machine.update(
                true, p_left_openness, p_right_openness, false
            );
            if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_DOWN) {
                actions.send_button = true;
                actions.button_pressed = true;
                actions.button_pos = last_emulated_mouse_pos;
            } else if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
                actions.send_button = true;
                actions.button_pressed = false;
                actions.button_pos = last_emulated_mouse_pos;
            }
        }
    } else {
        Gaze::BlinkStateMachine::Action blink_act = blink_state_machine.update(
            true, p_left_openness, p_right_openness, true
        );
        if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
            actions.send_button = true;
            actions.button_pressed = false;
            actions.button_pos = last_emulated_mouse_pos;
        }
        mouse_filter_recenter_needed = true;
    }

    return actions;
}

GazePointerController::PointerDispatchActions GazePointerController::process_camera_no_face() {
    PointerDispatchActions actions;
    std::lock_guard<std::mutex> lock(pointer_mutex);
    Gaze::BlinkStateMachine::Action blink_act = blink_state_machine.update(
        false, 0.0f, 0.0f, mouse_emulation.is_physical_mouse_active()
    );
    if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
        actions.send_button = true;
        actions.button_pressed = false;
        actions.button_pos = last_emulated_mouse_pos;
    }
    return actions;
}

MouseGazeEmulation::EmulatedEventPayload GazePointerController::build_emulated_event_payload(
    GazeDisplayServer *p_gds,
    const Ref<GazeDeviceProfile> &p_profile
) {
    std::lock_guard<std::mutex> lock(pointer_mutex);
    if (!mouse_emulation.is_emulation_active()) {
        return MouseGazeEmulation::EmulatedEventPayload();
    }
    return mouse_emulation.compute_emulated_payload(p_gds, p_profile);
}

GazePointerController::PointerDispatchActions GazePointerController::stop_processing() {
    PointerDispatchActions actions;
    std::lock_guard<std::mutex> lock(pointer_mutex);
    last_camera_face_detected_usec = 0;
    last_emulated_mouse_time_usec = 0;
    Gaze::BlinkStateMachine::Action stop_act = Gaze::BlinkStateMachine::ACTION_NONE;
    blink_state_machine.reset(stop_act);
    if (stop_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
        actions.send_button = true;
        actions.button_pressed = false;
        actions.button_pos = last_emulated_mouse_pos;
    }
    return actions;
}

GazePointerController::PointerDispatchActions GazePointerController::reset() {
    PointerDispatchActions actions;
    std::lock_guard<std::mutex> lock(pointer_mutex);
    if (mouse_filter_x) mouse_filter_x->reset();
    if (mouse_filter_y) mouse_filter_y->reset();
    mouse_filter_recenter_needed = true;
    mouse_emulation.reset();
    Gaze::BlinkStateMachine::Action reset_act = Gaze::BlinkStateMachine::ACTION_NONE;
    blink_state_machine.reset(reset_act);
    if (reset_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
        actions.send_button = true;
        actions.button_pressed = false;
        actions.button_pos = last_emulated_mouse_pos;
    }
    last_emulated_mouse_pos = Vector2(0, 0);
    last_emulated_mouse_time_usec = 0;
    return actions;
}

} // namespace godot

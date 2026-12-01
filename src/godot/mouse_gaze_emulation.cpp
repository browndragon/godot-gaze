#include "mouse_gaze_emulation.hpp"
#include <godot_cpp/core/math.hpp>
#include <algorithm>

namespace godot {

MouseGazeEmulation::MouseGazeEmulation() {
    last_cam_head_xform = Transform3D(Basis(Vector3(-1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, -1)), Vector3(0, 0, -500.0f));
    last_cam_gaze_xform = Transform3D(Basis::looking_at(Vector3(0, 0, 1), Vector3(0, 1, 0)), Vector3(0, 0, -500.0f));
}

void MouseGazeEmulation::reset() {
    blend_progress = 0.0f;
    has_last_mouse_pos = false;
    has_last_window_state = false;
    has_camera_data = false;
    last_cam_gaze_pos = Vector2(NAN, NAN);
    arbitrator.reset();
}

void MouseGazeEmulation::notify_camera_event(const Ref<InputEventGazeBase>& p_cam_event) {
    if (p_cam_event.is_null()) return;
    InputEventGaze* gaze = Object::cast_to<InputEventGaze>(p_cam_event.ptr());
    if (gaze && gaze->is_face_tracked()) {
        last_cam_gaze_pos = gaze->get_eye_gaze(nullptr, InputEventGaze::CLAMPING_FREE);
        last_cam_head_xform = gaze->get_head_transform();
        last_cam_gaze_xform = gaze->get_eye_transform();
        last_cam_left_open = gaze->get_left_eye_openness();
        last_cam_right_open = gaze->get_right_eye_openness();
        has_camera_data = true;
    }
}

float MouseGazeEmulation::get_eased_blend_factor() const {
    float t = std::clamp(blend_progress, 0.0f, 1.0f);
    // Smoothstep: 3t^2 - 2t^3 (C1 continuous IN_OUT easing)
    return t * t * (3.0f - 2.0f * t);
}

void MouseGazeEmulation::update(
    double p_delta_sec,
    bool p_camera_tracking_active,
    bool p_face_detected,
    bool p_emulate_gaze_from_mouse,
    bool p_emulate_mouse_from_gaze,
    GazeDisplayServer* p_gds
) {
    if (!p_emulate_gaze_from_mouse && !p_emulate_mouse_from_gaze) {
        blend_progress = 0.0f;
        arbitrator.reset();
        return;
    }

    Vector2 screen_mouse_pos = p_gds ? p_gds->mouse_get_position() : Vector2(0, 0);
    Vector2 window_pos = p_gds ? Vector2(p_gds->get_window_rect_pixels().position) : Vector2(0, 0);
    Vector2 mouse_pos = screen_mouse_pos - window_pos;

    bool mouse_clicked = p_gds ? (p_gds->mouse_get_button_state() != 0) : false;

    uint64_t now_usec = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 0;

    arbitrator.update(
        p_delta_sec,
        now_usec,
        Gaze::MouseStillnessArbitrator::Point2D(screen_mouse_pos.x, screen_mouse_pos.y),
        mouse_clicked
    );

    last_mouse_pos = mouse_pos;
    last_screen_mouse_pos = screen_mouse_pos;
    last_window_pos = window_pos;
    has_last_mouse_pos = true;
    has_last_window_state = true;

    // G <- M blend progress update:
    if (!p_emulate_gaze_from_mouse) {
        blend_progress = 0.0f;
        return;
    }

    // Determine target blend weight (1.0 = mouse, 0.0 = camera)
    float target_blend = arbitrator.get_target_blend(p_camera_tracking_active, p_emulate_gaze_from_mouse);

    // Step blend_progress towards target_blend
    float step = (transition_duration_sec > 0.001f) ? ((float)p_delta_sec / transition_duration_sec) : 1.0f;
    if (blend_progress < target_blend) {
        blend_progress = std::min(target_blend, blend_progress + step);
    } else if (blend_progress > target_blend) {
        blend_progress = std::max(target_blend, blend_progress - step);
    }
}

MouseGazeEmulation::EmulatedEventPayload MouseGazeEmulation::compute_emulated_payload(
    GazeDisplayServer* p_gds,
    const Ref<GazeDeviceProfile>& p_profile
) const {
    EmulatedEventPayload out;
    Vector2 screen_mouse_pos = p_gds ? p_gds->mouse_get_position() : Vector2(0, 0);
    Vector2 window_pos = p_gds ? Vector2(p_gds->get_window_rect_pixels().position) : Vector2(0, 0);
    Vector2 mouse_pos = screen_mouse_pos - window_pos;

    Ref<GazeDeviceProfile> profile = p_profile;
    if (!profile.is_valid()) {
        profile = GazeDeviceProfile::create_system_guess();
    }

    // 3D camera target computed from SCREEN cursor position via canonical profile unprojection
    Vector3 target_cam = profile->unproject_px_to_cam_mm(screen_mouse_pos);
    Vector3 eye_origin_cam(0.0f, 0.0f, -500.0f);
    Vector3 gaze_dir_cam = (target_cam - eye_origin_cam).normalized();

    Transform3D mouse_head_xform(Basis(Vector3(-1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, -1)), eye_origin_cam);
    Transform3D mouse_gaze_xform(Basis::looking_at(gaze_dir_cam, Vector3(0, 1, 0)), eye_origin_cam);

    float ease_factor = get_eased_blend_factor();
    Vector2 mouse_canvas = p_gds ? p_gds->window_px_to_canvas(mouse_pos) : mouse_pos;

    out.canvas_pos = mouse_canvas;
    out.screen_pos = screen_mouse_pos;
    out.head_transform = mouse_head_xform;
    out.eye_transform = mouse_gaze_xform;
    out.left_openness = 1.0f;
    out.right_openness = 1.0f;

    if (has_camera_data) {
        if (last_cam_gaze_pos.is_finite()) {
            out.canvas_pos = last_cam_gaze_pos.lerp(mouse_canvas, ease_factor);
        }
        out.head_transform = last_cam_head_xform;
        out.left_openness = last_cam_left_open;
        out.right_openness = last_cam_right_open;

        Vector3 cam_eye_origin = last_cam_head_xform.origin;
        Vector3 cam_gaze_dir = (target_cam - cam_eye_origin).normalized();
        Transform3D target_mouse_gaze(Basis::looking_at(cam_gaze_dir, Vector3(0, 1, 0)), cam_eye_origin);
        out.eye_transform = last_cam_gaze_xform.interpolate_with(target_mouse_gaze, ease_factor);
    }

    out.now_usec = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 0;
    out.valid = true;
    return out;
}

} // namespace godot

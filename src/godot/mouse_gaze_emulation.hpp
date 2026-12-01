#ifndef GAZE_MOUSE_GAZE_EMULATION_HPP
#define GAZE_MOUSE_GAZE_EMULATION_HPP

#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/ref.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector3.hpp>
#include <godot_cpp/variant/transform3d.hpp>

#include "input_event_gaze.hpp"
#include "gaze_device_profile.hpp"
#include "gaze_display_server.hpp"
#include "../core/mouse_stillness_arbitrator.hpp"

namespace godot {

class MouseGazeEmulation {
public:
    struct EmulatedEventPayload {
        bool valid = false;
        uint64_t now_usec = 0;
        Vector2 canvas_pos;
        Vector2 screen_pos;
        float left_openness = 1.0f;
        float right_openness = 1.0f;
        Transform3D head_transform;
        Transform3D eye_transform;
    };

private:
    float transition_duration_sec = 0.3f;

    Gaze::MouseStillnessArbitrator arbitrator;

    float blend_progress = 0.0f; // 0.0 = pure camera gaze, 1.0 = pure mouse gaze

    Vector2 last_mouse_pos = Vector2(-9999.0, -9999.0);
    Vector2 last_screen_mouse_pos = Vector2(-9999.0, -9999.0);
    Vector2 last_window_pos = Vector2(-9999.0, -9999.0);
    bool has_last_mouse_pos = false;
    bool has_last_window_state = false;

    Vector2 last_cam_gaze_pos = Vector2(NAN, NAN);
    Transform3D last_cam_head_xform;
    Transform3D last_cam_gaze_xform;
    float last_cam_left_open = 1.0f;
    float last_cam_right_open = 1.0f;
    bool has_camera_data = false;

public:
    MouseGazeEmulation();
    ~MouseGazeEmulation() = default;

    void set_stillness_duration(float p_sec) {
        arbitrator.set_stillness_duration(p_sec);
    }
    float get_stillness_duration() const { return arbitrator.get_stillness_duration(); }

    void set_stillness_threshold(float p_px) {
        arbitrator.set_anchor_bubble_radius_px(p_px);
    }
    float get_stillness_threshold() const { return arbitrator.get_anchor_bubble_radius_px(); }

    void set_transition_duration(float p_sec) { transition_duration_sec = p_sec; }
    float get_transition_duration() const { return transition_duration_sec; }

    bool is_physical_mouse_still() const { return arbitrator.is_mouse_still(); }
    bool is_physical_mouse_active() const { return arbitrator.is_mouse_active(); }
    bool has_interacted() const { return arbitrator.has_interacted(); }
    float get_stillness_timer() const { return arbitrator.get_stillness_timer(); }

    void notify_camera_event(const Ref<InputEventGazeBase>& p_cam_event);

    void update(
        double p_delta_sec,
        bool p_camera_tracking_active,
        bool p_face_detected,
        bool p_emulate_gaze_from_mouse,
        bool p_emulate_mouse_from_gaze,
        GazeDisplayServer* p_gds
    );

    bool is_emulation_active() const {
        return blend_progress > 0.001f;
    }

    bool is_in_transition() const {
        return blend_progress > 0.0001f && blend_progress < 0.9999f;
    }

    float get_blend_progress() const { return blend_progress; }
    float get_eased_blend_factor() const;

    EmulatedEventPayload compute_emulated_payload(
        GazeDisplayServer* p_gds,
        const Ref<GazeDeviceProfile>& p_profile
    ) const;

    void reset();
};

} // namespace godot

#endif // GAZE_MOUSE_GAZE_EMULATION_HPP

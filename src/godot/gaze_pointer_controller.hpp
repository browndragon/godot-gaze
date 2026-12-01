#pragma once

#include <godot_cpp/variant/vector2.hpp>
#include "../core/blink_state_machine.hpp"
#include "gaze_device_profile.hpp"
#include "gaze_display_server.hpp"
#include "mouse_gaze_emulation.hpp"
#include "one_euro_filter.hpp"

#include <cstdint>
#include <memory>
#include <mutex>

namespace godot {

class GazePointerController {
public:
    struct PointerDispatchActions {
        bool send_motion = false;
        Vector2 motion_pos;
        Vector2 motion_rel;
        Vector2 motion_vel;

        bool send_button = false;
        bool button_pressed = false;
        Vector2 button_pos;
    };

private:
    mutable std::mutex pointer_mutex;

    MouseGazeEmulation mouse_emulation;
    bool emulate_gaze_from_mouse = true;
    bool emulate_mouse_from_gaze = true;
    bool default_clamping = true;

    bool mouse_filter_recenter_needed = true;
    std::unique_ptr<OneEuroFilter> mouse_filter_x;
    std::unique_ptr<OneEuroFilter> mouse_filter_y;
    Vector2 last_emulated_mouse_pos = Vector2(0, 0);
    uint64_t last_emulated_mouse_time_usec = 0;
    uint64_t last_camera_face_detected_usec = 0;
    Gaze::BlinkStateMachine blink_state_machine;

public:
    GazePointerController();
    ~GazePointerController() = default;

    GazePointerController(const GazePointerController &) = delete;
    GazePointerController &operator=(const GazePointerController &) = delete;

    void set_emulate_gaze_from_mouse(bool p_enable);
    bool get_emulate_gaze_from_mouse() const;
    bool is_mouse_emulated() const;

    void set_emulate_mouse_from_gaze(bool p_enable);
    bool get_emulate_mouse_from_gaze() const;

    void set_default_clamping(bool p_clamping);
    bool is_clamping_by_default() const;

    bool is_physical_mouse_still() const;
    bool is_physical_mouse_active() const;

    void set_mouse_stillness_duration(float p_sec);
    float get_mouse_stillness_duration() const;

    void set_mouse_stillness_threshold_px(float p_px);
    float get_mouse_stillness_threshold_px() const;

    void set_mouse_emulation_transition_sec(float p_sec);
    float get_mouse_emulation_transition_sec() const;

    void update_arbitration(
        double p_delta_sec,
        bool p_camera_tracking_active,
        bool p_face_detected,
        GazeDisplayServer *p_gds
    );

    void notify_camera_event(const Ref<InputEventGazeBase> &p_cam_event, uint64_t p_face_detected_usec);

    PointerDispatchActions process_camera_gaze_for_mouse(
        uint64_t p_now_usec,
        bool p_gaze_success,
        const Vector2 &p_raw_mm,
        const Ref<GazeDeviceProfile> &p_profile,
        GazeDisplayServer *p_gds,
        const Vector2 &p_canonical_viewport_size,
        float p_left_openness,
        float p_right_openness
    );

    PointerDispatchActions process_camera_no_face();

    MouseGazeEmulation::EmulatedEventPayload build_emulated_event_payload(
        GazeDisplayServer *p_gds,
        const Ref<GazeDeviceProfile> &p_profile
    );

    PointerDispatchActions stop_processing();
    PointerDispatchActions reset();
};

} // namespace godot

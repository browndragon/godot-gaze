#pragma once

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/canvas_item.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/rect2.hpp>
#include <godot_cpp/variant/rid.hpp>
#include <godot_cpp/variant/transform3d.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector3.hpp>

#include "../core/gaze_frame_data.hpp"
#include "../core/math_defs.hpp"
#include "gaze_device_profile.hpp"
#include "gaze_event_factory.hpp"
#include "input_event_gaze.hpp"
#include "smoother.hpp"

#include <cstdint>
#include <mutex>

namespace godot {

class GazeDisplayServer;

class GazeTrackingState {
public:
    struct CompletedFrameSnapshot {
        bool face_detected = false;
        bool gaze_success = false;
        Transform3D head_transform;
        Vector3 head_translation;
        Vector3 head_rotation;
        PackedVector2Array landmarks_2d;
        Rect2 face_bbox;
        PackedVector2Array face_obb_2d;
        bool is_temporal_tracking = false;
        float roll_hint_rad = 0.0f;
        float left_eye_openness = 0.0f;
        float right_eye_openness = 0.0f;
        Ref<Image> left_eye_crop;
        Ref<Image> right_eye_crop;
        Vector3 gaze_origin;
        Vector3 gaze_direction;
    };

private:
    mutable std::mutex mutex;

    Ref<GazeDeviceProfile> device_profile;
    RID vision_camera_rid;

    Transform3D head_relative_transform;
    bool face_detected = false;
    Gaze::GodotCameraVector3 head_pose_translation;
    Gaze::GodotCameraVector3 head_pose_rotation;
    PackedVector2Array landmarks_2d;
    Rect2 face_bbox;
    PackedVector2Array face_obb_2d;
    bool temporal_tracking = false;
    float roll_hint_rad = 0.0f;
    bool auto_roll_enabled = true;

    Transform3D eye_relative_transform;
    Vector3 gaze_origin_cam;
    Vector3 gaze_direction_cam;
    bool gaze_success = false;
    Ref<Smoother> screen_smoother;
    Array smoother_state;

    Vector2 latest_projected_gaze = Vector2(NAN, NAN);
    Vector2 latest_filtered_gaze = Vector2(NAN, NAN);
    Vector2 latest_projected_gaze_mm = Vector2(NAN, NAN);
    Vector2 latest_filtered_gaze_mm = Vector2(NAN, NAN);

    float left_eye_openness = 1.0f;
    float right_eye_openness = 1.0f;
    Ref<Image> left_eye_crop;
    Ref<Image> right_eye_crop;
    bool crop_requested = false;

    uint64_t current_frame_id = 0;
    uint64_t last_event_time_usec = 0;
    Vector2 last_gaze_pos = Vector2(0, 0);
    Vector2 last_screen_pos = Vector2(0, 0);
    Ref<InputEventGazeBase> most_recent_event;
    Ref<GazeEventFactory> event_factory;
    bool event_factory_checked = false;

    static Vector2 project_window_px_unlocked(
        const Ref<GazeDeviceProfile> &p_profile,
        GazeDisplayServer *p_gds,
        const Vector3 &p_origin_cam,
        const Vector3 &p_direction_cam
    );

public:
    GazeTrackingState();
    ~GazeTrackingState() = default;

    GazeTrackingState(const GazeTrackingState &) = delete;
    GazeTrackingState &operator=(const GazeTrackingState &) = delete;

    void reset();

    // Hardware profile & camera RID
    void set_device_profile(const Ref<GazeDeviceProfile> &p_profile);
    Ref<GazeDeviceProfile> get_device_profile() const;
    bool load_device_profile_from_settings();

    void set_camera_vision_rid(RID p_vision_camera);
    RID get_camera_vision_rid() const;

    // Face & head pose
    bool is_face_detected() const;
    Transform3D get_head_transform() const;
    Vector3 get_head_position() const;
    Vector3 get_head_rotation() const;
    Vector3 get_head_pose_euler_deg() const;
    void set_face_pose(Vector3 p_translation, Vector3 p_rotation, bool p_detected);
    void set_face_transform(const Transform3D &p_transform, const Vector3 &p_rotation, bool p_detected);

    PackedVector2Array get_face_landmarks_2d() const;
    void set_face_landmarks_2d(const PackedVector2Array &p_landmarks);
    Rect2 get_face_bbox() const;
    void set_face_bbox(const Rect2 &p_bbox);
    PackedVector2Array get_face_obb_2d() const;
    void set_face_obb_2d(const PackedVector2Array &p_obb);
    bool is_temporal_tracking() const;
    void set_is_temporal_tracking(bool p_temporal);

    void set_roll_hint(float p_roll_hint_rad);
    float get_roll_hint() const;
    void set_auto_roll_enabled(bool p_enabled);
    bool is_auto_roll_enabled() const;
    void get_roll_settings(bool &r_auto_roll_enabled, float &r_roll_hint_rad) const;

    // Eye & gaze
    bool is_gaze_detected() const;
    Vector3 get_gaze_origin() const;
    Vector3 get_gaze_direction() const;
    void set_gaze(Vector3 p_origin_cam, Vector3 p_direction_cam);
    Vector2 get_gaze_screen_px(bool p_smoothed) const;
    Vector2 get_gaze_screen_mm(bool p_smoothed) const;

    float get_left_eye_openness() const;
    float get_right_eye_openness() const;
    void set_eye_openness(float p_left, float p_right);

    void set_smoother(const Ref<Smoother> &p_smoother);
    Ref<Smoother> get_smoother() const;

    void set_crop_requested(bool p_requested);
    bool is_crop_requested() const;
    Array get_eye_crops() const;
    void set_eye_crops(const Ref<Image> &p_left_crop, const Ref<Image> &p_right_crop);

    // Projection
    Vector3 project_ray_to_camera_plane(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const;
    Vector2 project_ray_to_canvas(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam, const CanvasItem *p_local_to) const;
    Vector2 project_ray_to_viewport(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const;

    // Frame completion & event state
    void apply_completed_frame(const CompletedFrameSnapshot &p_snap);
    void set_most_recent_event(const Ref<InputEventGazeBase> &p_event);
    Ref<InputEventGazeBase> get_most_recent_event() const;

    void set_event_factory(const Ref<GazeEventFactory> &p_factory);
    void ensure_event_factory_loaded();
    Ref<GazeEventFactory> get_event_factory();

    Ref<InputEventGaze> create_default_event();
    Ref<InputEventGazeMissing> create_default_missing_event(int p_reason);

    uint64_t get_last_event_time_usec() const;
    void commit_synthesized_event_meta(
        uint64_t p_now_usec,
        const Vector2 &p_canvas_pos,
        const Vector2 &p_screen_pos,
        uint64_t &r_frame_id
    );
};

} // namespace godot

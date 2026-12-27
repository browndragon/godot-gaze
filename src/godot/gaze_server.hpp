#pragma once

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/rid.hpp>
#include <godot_cpp/variant/transform3d.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector3.hpp>
#include <godot_cpp/variant/rect2.hpp>

#include "../core/camera_permission.hpp"
#include "gaze_device_profile.hpp"
#include "gaze_event_factory.hpp"
#include "gaze_frame.hpp"
#include "gaze_pipeline_config.hpp"
#include "input_event_gaze.hpp"
#include "smoother.hpp"

#include <memory>

namespace godot {

class CanvasItem;
class GazePipelineRunner;
class GazePointerController;
class GazeTrackingState;

class GazeServer : public Object {
    GDCLASS(GazeServer, Object);

private:
    static GazeServer *singleton;

    std::unique_ptr<GazeTrackingState> tracking_state;
    std::unique_ptr<GazePipelineRunner> pipeline_runner;
    std::unique_ptr<GazePointerController> pointer_controller;

    void disconnect_process_if_connected();

protected:
    static void _bind_methods();

public:
    enum CameraPermissionStatus {
        CAMERA_PERMISSION_UNKNOWN = static_cast<int>(Gaze::CameraPermissionStatus::UNKNOWN),
        CAMERA_PERMISSION_PROMPTING = static_cast<int>(Gaze::CameraPermissionStatus::PROMPTING),
        CAMERA_PERMISSION_GRANTED = static_cast<int>(Gaze::CameraPermissionStatus::GRANTED),
        CAMERA_PERMISSION_DENIED = static_cast<int>(Gaze::CameraPermissionStatus::DENIED),
        CAMERA_PERMISSION_RESTRICTED = static_cast<int>(Gaze::CameraPermissionStatus::RESTRICTED),
        CAMERA_PERMISSION_TIMED_OUT = static_cast<int>(Gaze::CameraPermissionStatus::TIMED_OUT),
    };

    static GazeServer *get_singleton();

    GazeServer();
    virtual ~GazeServer();

    // --- High-Level Lifecycle & Processing ---
    bool start_tracking();
    void stop_tracking(bool p_immediate = false);
    void _deferred_stop_check();
    bool is_tracking_active() const;
    Ref<InputEventGazeBase> get_most_recent_event() const;

    void ensure_process_connected();
    void trigger_process();
    bool start_processing();
    void stop_processing();
    void reset();
    int get_active_tracker_count() const;

    // --- Hardware Profile & Configuration ---
    void set_device_profile(const Ref<GazeDeviceProfile> &p_profile);
    Ref<GazeDeviceProfile> get_device_profile() const;
    bool load_device_profile_from_settings();

    void set_camera_vision_rid(RID p_vision_camera);
    RID get_camera_vision_rid() const;

    void set_pipeline_config(const Ref<GazePipelineConfig> &p_config);
    Ref<GazePipelineConfig> get_pipeline_config() const;

    // --- Face & Head Pose Tracking ---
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

    /** @brief Sets auto-roll hint hysteresis deadzone in degrees (0.0 disables hysteresis). */
    void set_roll_hint_hysteresis_deg(float p_deg);
    /** @brief Returns auto-roll hint hysteresis deadzone in degrees. */
    float get_roll_hint_hysteresis_deg() const;

    /** @brief Sets minimum acceptable landmark-span / face-bbox ratio during temporal TRACKING. */
    void set_tracking_roi_lm_ratio_min(float p_min);
    /** @brief Returns minimum acceptable landmark-span / face-bbox ratio during temporal TRACKING. */
    float get_tracking_roi_lm_ratio_min() const;

    /** @brief Sets maximum acceptable landmark-span / face-bbox ratio during temporal TRACKING. */
    void set_tracking_roi_lm_ratio_max(float p_max);
    /** @brief Returns maximum acceptable landmark-span / face-bbox ratio during temporal TRACKING. */
    float get_tracking_roi_lm_ratio_max() const;

    // --- Eye & Gaze Tracking ---
    bool is_gaze_detected() const;
    Vector3 get_gaze_origin() const;
    Vector3 get_gaze_direction() const;
    void set_gaze(Vector3 p_origin_cam, Vector3 p_direction_cam);

    Vector2 get_gaze_screen_px(bool p_smoothed = true) const;
    Vector2 get_gaze_screen_mm(bool p_smoothed = true) const;

    float get_left_eye_openness() const;
    float get_right_eye_openness() const;
    void set_eye_openness(float p_left, float p_right);

    void set_smoother(const Ref<Smoother> &p_smoother);
    Ref<Smoother> get_smoother() const;

    Array get_eye_crops();
    void set_eye_crops(const Ref<Image> &p_left_crop, const Ref<Image> &p_right_crop);

    Ref<Texture2D> get_camera_texture();
    Vector2i get_camera_size() const;
    void set_debug_outputs_requested(bool p_requested);
    bool is_debug_outputs_requested() const;

    // --- Telemetry & Diagnostics ---
    Dictionary get_pipeline_stage_timings() const;

    // --- Ray Projection Math ---
    /**
     * @brief Projects a 3D ray in Godot camera space onto the camera plane (Z = 0 plane in camera space).
     *
     * @param p_origin_cam Ray origin in camera space (millimeters).
     * @param p_direction_cam Unit ray direction in camera space.
     * @return Vector3 Intersection point on camera plane, or (NAN, NAN, NAN) if parallel or behind the camera.
     */
    Vector3 project_ray_to_camera_plane(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const;

    /**
     * @brief Projects a 3D ray in Godot camera space onto the physical display surface and transforms the hit position
     *        into canonical 2D Viewport Canvas space (or relative to a specified CanvasItem).
     *
     * Automatically accounts for physical camera offsets, screen size and pitch from the active GazeDeviceProfile,
     * the current window position on screen, and display DPI scaling.
     *
     * @param p_origin_cam Ray origin in camera space (millimeters).
     * @param p_direction_cam Unit ray direction in camera space.
     * @param p_local_to Optional CanvasItem (Node2D or Control). If null (default), returns position in canonical
     *                   root Viewport Canvas coordinates. If specified, transforms the point into the local space of that CanvasItem.
     * @return Vector2 Intersection point in canvas space or local coordinates, or (NAN, NAN) if no intersection.
     */
    Vector2 project_ray_to_canvas(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam, const CanvasItem *p_local_to = nullptr) const;

    /**
     * @brief Projects a 3D ray in Godot camera space onto the physical display surface and returns window-relative logical points.
     *
     * Returns coordinates in unscaled window points before Viewport canvas transformation.
     *
     * @param p_origin_cam Ray origin in camera space (millimeters).
     * @param p_direction_cam Unit ray direction in camera space.
     * @return Vector2 Intersection point in window logical points, or (NAN, NAN) if no intersection.
     */
    Vector2 project_ray_to_viewport(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const;

    // --- Event Factory ---
    /**
     * @brief Overrides the event factory used to instantiate InputEventGaze and InputEventGazeMissing events.
     * @param p_factory Custom GazeEventFactory instance or null to restore default factory.
     */
    void set_event_factory(const Ref<GazeEventFactory> &p_factory);

    /**
     * @brief Retrieves the active GazeEventFactory instance.
     * @return Ref<GazeEventFactory> The current event factory.
     */
    Ref<GazeEventFactory> get_event_factory();

    /**
     * @brief Instantiates a default InputEventGaze populated with the latest tracking frame data.
     * @return Ref<InputEventGaze> Newly created gaze event.
     */
    Ref<InputEventGaze> create_default_event();

    /**
     * @brief Instantiates an InputEventGazeMissing event indicating tracking loss.
     * @param p_reason MissingReason enum indicating why tracking was lost.
     * @return Ref<InputEventGazeMissing> Newly created missing gaze event.
     */
    Ref<InputEventGazeMissing> create_default_missing_event(int p_reason);

    // --- Emulation Settings ---
    /**
     * @brief Enables or disables mouse-to-gaze input emulation.
     *
     * When enabled, mouse cursor movement and clicks synthesize InputEventGaze events
     * during development or when camera tracking is absent/occluded.
     *
     * @param p_enable True to enable mouse emulation.
     */
    void set_emulate_gaze_from_mouse(bool p_enable);

    /**
     * @brief Checks if mouse-to-gaze input emulation is currently enabled.
     * @return bool True if enabled.
     */
    bool get_emulate_gaze_from_mouse() const;

    /**
     * @brief Checks if mouse emulation is currently driving gaze input.
     * @return bool True if mouse emulation is active.
     */
    bool is_mouse_emulated() const;

    /**
     * @brief Enables or disables gaze-to-mouse emulation (driving the OS/window mouse cursor from eye gaze).
     * @param p_enable True to enable.
     */
    void set_emulate_mouse_from_gaze(bool p_enable);

    /**
     * @brief Checks if gaze-to-mouse emulation is currently enabled.
     * @return bool True if enabled.
     */
    bool get_emulate_mouse_from_gaze() const;

    /**
     * @brief Sets whether viewport boundary clamping is enabled by default for gaze projection and mouse emulation.
     * @param p_clamping True to clamp coordinates to the viewport bounds.
     */
    void set_default_clamping(bool p_clamping);

    /**
     * @brief Checks whether viewport boundary clamping is enabled by default.
     * @return bool True if clamping by default.
     */
    bool is_clamping_by_default() const;

    /**
     * @brief Checks whether the physical hardware mouse is currently still (allowing gaze-to-mouse emulation).
     * @return bool True if physical mouse is still.
     */
    bool is_physical_mouse_still() const;

    /**
     * @brief Checks whether the physical hardware mouse is currently active (suppressing gaze-to-mouse emulation).
     * @return bool True if physical mouse is actively moving or clicked.
     */
    bool is_physical_mouse_active() const;

    /**
     * @brief Sets the stillness duration required before control transitions back to gaze.
     * @param p_sec Duration in seconds.
     */
    void set_mouse_stillness_duration(float p_sec);

    /**
     * @brief Gets the stillness duration required before control transitions back to gaze.
     * @return float Duration in seconds.
     */
    float get_mouse_stillness_duration() const;

    /**
     * @brief Sets the physical mouse stillness motion threshold in pixels.
     * @param p_px Threshold radius in pixels.
     */
    void set_mouse_stillness_threshold_px(float p_px);

    /**
     * @brief Gets the physical mouse stillness motion threshold in pixels.
     * @return float Threshold radius in pixels.
     */
    float get_mouse_stillness_threshold_px() const;

    /**
     * @brief Retrieves the canonical active viewport size in pixels (accounting for window/display server).
     * @return Vector2 Viewport size in pixels.
     */
    Vector2 get_canonical_viewport_size() const;

    /**
     * @brief Sets the transition blend duration in seconds between mouse emulation and camera tracking.
     * @param p_sec Transition duration in seconds.
     */
    void set_mouse_emulation_transition_sec(float p_sec);

    /**
     * @brief Retrieves the transition blend duration in seconds.
     * @return float Transition duration in seconds.
     */
    float get_mouse_emulation_transition_sec() const;

    void set_verbosity(int level);
    int get_verbosity() const;

    /** @brief Returns the active camera permission status. */
    CameraPermissionStatus get_camera_permission_status() const;
    void _on_vision_camera_permission_changed(int p_status);

    static constexpr int DEVICE_ID_GAZE_SYNTHETIC = -1;
    static bool is_synthetic_mouse_event(const Ref<InputEvent> &p_event);

    static String get_build_info();
};

} // namespace godot

VARIANT_ENUM_CAST(godot::GazeServer::CameraPermissionStatus);

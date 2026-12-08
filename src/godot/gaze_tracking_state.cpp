#include "gaze_tracking_state.hpp"
#include "gaze_display_server.hpp"
#include "one_euro_smoother.hpp"
#include "../core/projection_engine.hpp"
#include "log.hpp"

#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/resource_loader.hpp>
#include <godot_cpp/classes/time.hpp>
#include <cmath>

namespace godot {

static Vector2 _window_px_to_screen_center_mm_state(
    const Vector2 &p_win_px,
    const Vector2 &p_win_pos,
    const Vector2 &p_pitch_mm,
    const Vector2 &p_phys_sz_mm
) {
    Vector2 screen_px = p_win_px + p_win_pos;
    return Vector2(
        screen_px.x * p_pitch_mm.x - p_phys_sz_mm.x * 0.5f,
        screen_px.y * p_pitch_mm.y - p_phys_sz_mm.y * 0.5f
    );
}

Vector2 GazeTrackingState::project_window_px_unlocked(
    const Ref<GazeDeviceProfile> &p_profile,
    GazeDisplayServer *p_gds,
    const Vector3 &p_origin_cam,
    const Vector3 &p_direction_cam
) {
    if (p_profile.is_null()) {
        return Vector2(NAN, NAN);
    }
    Vector2 screen_px = p_profile->project_gaze_screen_px(p_origin_cam, p_direction_cam);
    if (!screen_px.is_finite()) {
        return Vector2(NAN, NAN);
    }
    Vector2 win_pos = p_gds ? Vector2(p_gds->get_window_rect_pixels().position) : Vector2(0.0f, 0.0f);
    return screen_px - win_pos;
}

GazeTrackingState::GazeTrackingState() {
    device_profile = GazeDeviceProfile::create_system_guess();

    double sm_min_cutoff = OneEuroSmoother::DEFAULT_MIN_CUTOFF;
    double sm_beta = OneEuroSmoother::DEFAULT_BETA;
    double sm_d_cutoff = OneEuroSmoother::DEFAULT_D_CUTOFF;

    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps) {
        if (ps->has_setting("gaze/pointing/smoother_min_cutoff")) {
            sm_min_cutoff = ps->get_setting("gaze/pointing/smoother_min_cutoff");
        }
        if (ps->has_setting("gaze/pointing/smoother_beta")) {
            sm_beta = ps->get_setting("gaze/pointing/smoother_beta");
        }
        if (ps->has_setting("gaze/pointing/smoother_d_cutoff")) {
            sm_d_cutoff = ps->get_setting("gaze/pointing/smoother_d_cutoff");
        }
    }

    Ref<OneEuroSmoother> sm;
    sm.instantiate();
    sm->set_min_cutoff(sm_min_cutoff);
    sm->set_beta(sm_beta);
    sm->set_d_cutoff(sm_d_cutoff);
    screen_smoother = sm;
    smoother_state = sm->_smoother_init();

    Ref<GazeServerEventFactory> def_factory;
    def_factory.instantiate();
    event_factory = def_factory;
}

void GazeTrackingState::reset() {
    Ref<Smoother> smoother_copy;
    {
        std::lock_guard<std::mutex> lock(mutex);
        camera_size = Vector2i(0, 0);
        head_relative_transform = Transform3D();
        face_detected = false;
        head_pose_translation = Gaze::GodotCameraVector3();
        head_pose_rotation = Gaze::GodotCameraVector3();
        landmarks_2d.clear();
        face_bbox = Rect2();
        face_obb_2d.clear();
        temporal_tracking = false;
        roll_hint_rad = 0.0f;
        auto_roll_enabled = true;

        eye_relative_transform = Transform3D();
        gaze_origin_cam = Vector3();
        gaze_direction_cam = Vector3();
        gaze_success = false;
        latest_projected_gaze = Vector2(NAN, NAN);
        latest_filtered_gaze = Vector2(NAN, NAN);
        latest_projected_gaze_mm = Vector2(NAN, NAN);
        latest_filtered_gaze_mm = Vector2(NAN, NAN);
        left_eye_openness = 1.0f;
        right_eye_openness = 1.0f;
        left_eye_crop.unref();
        right_eye_crop.unref();
        smoother_copy = screen_smoother;
        if (smoother_copy.is_null()) {
            smoother_state.clear();
        }
    }

    if (smoother_copy.is_valid()) {
        Array new_state = smoother_copy->_smoother_init();
        std::lock_guard<std::mutex> lock(mutex);
        if (screen_smoother == smoother_copy) {
            smoother_state = new_state;
        }
    }
}

void GazeTrackingState::set_device_profile(const Ref<GazeDeviceProfile> &p_profile) {
    std::lock_guard<std::mutex> lock(mutex);
    device_profile = p_profile;
}

Ref<GazeDeviceProfile> GazeTrackingState::get_device_profile() const {
    std::lock_guard<std::mutex> lock(mutex);
    return device_profile;
}

bool GazeTrackingState::load_device_profile_from_settings() {
    String path = "user://calibrations/device_profile.tres";
    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps && ps->has_setting("gaze/calibration/device_profile_path")) {
        String setting_path = ps->get_setting("gaze/calibration/device_profile_path");
        if (!setting_path.is_empty()) {
            path = setting_path;
        }
    }

    if (!FileAccess::file_exists(path)) {
        std::lock_guard<std::mutex> lock(mutex);
        if (device_profile.is_null()) {
            device_profile = GazeDeviceProfile::create_system_guess();
        }
        return false;
    }

    ResourceLoader *rl = ResourceLoader::get_singleton();
    if (!rl) {
        ERR_PRINT("GazeServer: ResourceLoader unavailable while loading device profile from " + path);
        return false;
    }

    Ref<Resource> res = rl->load(path, "", ResourceLoader::CACHE_MODE_REPLACE);
    Ref<GazeDeviceProfile> loaded = res;
    bool valid = loaded.is_valid();
    if (valid) {
        Vector2 pitch = loaded->get_pixel_pitch_mm();
        Vector2i sz = loaded->get_logical_size_px();
        double hfov = loaded->get_camera_hfov_deg();
        Vector3 off = loaded->get_camera_offset_mm();
        double roll = loaded->get_camera_roll_deg();
        valid = std::isfinite(pitch.x) && std::isfinite(pitch.y) &&
                pitch.x > 0.0f && pitch.y > 0.0f &&
                sz.x > 0 && sz.y > 0 &&
                std::isfinite(hfov) && hfov > 0.0 && hfov < 180.0 &&
                std::isfinite(off.x) && std::isfinite(off.y) && std::isfinite(off.z) &&
                std::isfinite(roll);
    }

    if (!valid) {
        ERR_PRINT("GazeServer: Invalid or corrupt GazeDeviceProfile at " + path + "; keeping fallback profile.");
        std::lock_guard<std::mutex> lock(mutex);
        if (device_profile.is_null()) {
            device_profile = GazeDeviceProfile::create_system_guess();
        }
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex);
    device_profile = loaded;
    return true;
}

void GazeTrackingState::set_camera_vision_rid(RID p_vision_camera) {
    std::lock_guard<std::mutex> lock(mutex);
    vision_camera_rid = p_vision_camera;
}

RID GazeTrackingState::get_camera_vision_rid() const {
    std::lock_guard<std::mutex> lock(mutex);
    return vision_camera_rid;
}

Vector2i GazeTrackingState::get_camera_size() const {
    std::lock_guard<std::mutex> lock(mutex);
    return camera_size;
}

bool GazeTrackingState::is_face_detected() const {
    std::lock_guard<std::mutex> lock(mutex);
    return face_detected;
}

Transform3D GazeTrackingState::get_head_transform() const {
    std::lock_guard<std::mutex> lock(mutex);
    return head_relative_transform;
}

Vector3 GazeTrackingState::get_head_position() const {
    std::lock_guard<std::mutex> lock(mutex);
    return Vector3(head_pose_translation.x, head_pose_translation.y, head_pose_translation.z);
}

Vector3 GazeTrackingState::get_head_rotation() const {
    std::lock_guard<std::mutex> lock(mutex);
    return Vector3(head_pose_rotation.x, head_pose_rotation.y, head_pose_rotation.z);
}

Vector3 GazeTrackingState::get_head_pose_euler_deg() const {
    std::lock_guard<std::mutex> lock(mutex);
    return Vector3(
        Math::rad_to_deg(head_pose_rotation.x),
        Math::rad_to_deg(head_pose_rotation.y),
        Math::rad_to_deg(head_pose_rotation.z)
    );
}

void GazeTrackingState::set_face_pose(Vector3 p_translation, Vector3 p_rotation, bool p_detected) {
    std::lock_guard<std::mutex> lock(mutex);
    face_detected = p_detected;
    head_pose_translation = Gaze::GodotCameraVector3(p_translation.x, p_translation.y, p_translation.z);
    head_pose_rotation = Gaze::GodotCameraVector3(p_rotation.x, p_rotation.y, p_rotation.z);
    if (p_detected) {
        Basis b = Basis::from_euler(p_rotation);
        head_relative_transform = Transform3D(b, p_translation);
    } else {
        head_relative_transform = Transform3D();
        face_bbox = Rect2();
        face_obb_2d = PackedVector2Array();
        temporal_tracking = false;
    }
}

void GazeTrackingState::set_face_transform(const Transform3D &p_transform, const Vector3 &p_rotation, bool p_detected) {
    std::lock_guard<std::mutex> lock(mutex);
    face_detected = p_detected;
    head_pose_translation = Gaze::GodotCameraVector3(p_transform.origin.x, p_transform.origin.y, p_transform.origin.z);
    head_pose_rotation = Gaze::GodotCameraVector3(p_rotation.x, p_rotation.y, p_rotation.z);
    head_relative_transform = p_detected ? p_transform : Transform3D();
    if (!p_detected) {
        face_bbox = Rect2();
        face_obb_2d = PackedVector2Array();
        temporal_tracking = false;
    }
}

PackedVector2Array GazeTrackingState::get_face_landmarks_2d() const {
    std::lock_guard<std::mutex> lock(mutex);
    return landmarks_2d;
}

void GazeTrackingState::set_face_landmarks_2d(const PackedVector2Array &p_landmarks) {
    std::lock_guard<std::mutex> lock(mutex);
    landmarks_2d = p_landmarks;
}

Rect2 GazeTrackingState::get_face_bbox() const {
    std::lock_guard<std::mutex> lock(mutex);
    return face_bbox;
}

void GazeTrackingState::set_face_bbox(const Rect2 &p_bbox) {
    std::lock_guard<std::mutex> lock(mutex);
    face_bbox = p_bbox;
}

PackedVector2Array GazeTrackingState::get_face_obb_2d() const {
    std::lock_guard<std::mutex> lock(mutex);
    return face_obb_2d;
}

void GazeTrackingState::set_face_obb_2d(const PackedVector2Array &p_obb) {
    std::lock_guard<std::mutex> lock(mutex);
    face_obb_2d = p_obb;
}

bool GazeTrackingState::is_temporal_tracking() const {
    std::lock_guard<std::mutex> lock(mutex);
    return temporal_tracking;
}

void GazeTrackingState::set_is_temporal_tracking(bool p_temporal) {
    std::lock_guard<std::mutex> lock(mutex);
    temporal_tracking = p_temporal;
}

void GazeTrackingState::set_roll_hint(float p_roll_hint_rad) {
    std::lock_guard<std::mutex> lock(mutex);
    roll_hint_rad = p_roll_hint_rad;
    auto_roll_enabled = false;
}

float GazeTrackingState::get_roll_hint() const {
    std::lock_guard<std::mutex> lock(mutex);
    return roll_hint_rad;
}

void GazeTrackingState::set_auto_roll_enabled(bool p_enabled) {
    std::lock_guard<std::mutex> lock(mutex);
    auto_roll_enabled = p_enabled;
}

bool GazeTrackingState::is_auto_roll_enabled() const {
    std::lock_guard<std::mutex> lock(mutex);
    return auto_roll_enabled;
}

void GazeTrackingState::get_roll_settings(bool &r_auto_roll_enabled, float &r_roll_hint_rad) const {
    std::lock_guard<std::mutex> lock(mutex);
    r_auto_roll_enabled = auto_roll_enabled;
    r_roll_hint_rad = roll_hint_rad;
}

bool GazeTrackingState::is_gaze_detected() const {
    std::lock_guard<std::mutex> lock(mutex);
    return face_detected && (gaze_direction_cam.length_squared() > 0.001f);
}

Vector3 GazeTrackingState::get_gaze_origin() const {
    std::lock_guard<std::mutex> lock(mutex);
    return gaze_origin_cam;
}

Vector3 GazeTrackingState::get_gaze_direction() const {
    std::lock_guard<std::mutex> lock(mutex);
    return gaze_direction_cam;
}

void GazeTrackingState::set_gaze(Vector3 p_origin_cam, Vector3 p_direction_cam) {
    Ref<GazeDeviceProfile> profile_copy;
    Ref<Smoother> smoother_copy;
    Array smoother_state_copy;
    {
        std::lock_guard<std::mutex> lock(mutex);
        gaze_origin_cam = p_origin_cam;
        gaze_direction_cam = p_direction_cam;
        gaze_success = (p_direction_cam.length_squared() > 0.001f);
        profile_copy = device_profile;
        smoother_copy = screen_smoother;
        smoother_state_copy = smoother_state;
    }

    GazeDisplayServer *gds = GazeDisplayServer::get_singleton();
    Vector2 px = project_window_px_unlocked(profile_copy, gds, p_origin_cam, p_direction_cam);
    if (!px.is_finite()) {
        std::lock_guard<std::mutex> lock(mutex);
        latest_projected_gaze = Vector2(NAN, NAN);
        latest_filtered_gaze = Vector2(NAN, NAN);
        latest_projected_gaze_mm = Vector2(NAN, NAN);
        latest_filtered_gaze_mm = Vector2(NAN, NAN);
        return;
    }

    Vector2 win_pos = gds ? Vector2(gds->get_window_rect_pixels().position) : Vector2(0.0f, 0.0f);
    Vector2 pitch = profile_copy.is_valid() ? profile_copy->get_pixel_pitch_mm() : Vector2(0.25f, 0.25f);
    Vector2 phys_sz = profile_copy.is_valid() ? profile_copy->get_physical_size_mm() : Vector2(1920.0f * 0.25f, 1080.0f * 0.25f);

    Vector2 pos_mm_center = _window_px_to_screen_center_mm_state(px, win_pos, pitch, phys_sz);
    Vector2 filtered_px = px;
    Vector2 filtered_mm = pos_mm_center;

    if (smoother_copy.is_valid()) {
        if (smoother_state_copy.is_empty()) {
            smoother_state_copy = smoother_copy->_smoother_init();
        }
        double tstamp = Time::get_singleton()
            ? static_cast<double>(Time::get_singleton()->get_ticks_usec()) / 1000000.0
            : 0.0;
        filtered_px = smoother_copy->_smoother_next(smoother_state_copy, tstamp, px);
        filtered_mm = _window_px_to_screen_center_mm_state(filtered_px, win_pos, pitch, phys_sz);
    }

    std::lock_guard<std::mutex> lock(mutex);
    latest_projected_gaze = px;
    latest_projected_gaze_mm = pos_mm_center;
    latest_filtered_gaze = filtered_px;
    latest_filtered_gaze_mm = filtered_mm;
    if (smoother_copy.is_valid() && screen_smoother == smoother_copy) {
        smoother_state = smoother_state_copy;
    }
}

Vector2 GazeTrackingState::get_gaze_screen_px(bool p_smoothed) const {
    std::lock_guard<std::mutex> lock(mutex);
    return p_smoothed ? latest_filtered_gaze : latest_projected_gaze;
}

Vector2 GazeTrackingState::get_gaze_screen_mm(bool p_smoothed) const {
    std::lock_guard<std::mutex> lock(mutex);
    return p_smoothed ? latest_filtered_gaze_mm : latest_projected_gaze_mm;
}

float GazeTrackingState::get_left_eye_openness() const {
    std::lock_guard<std::mutex> lock(mutex);
    return left_eye_openness;
}

float GazeTrackingState::get_right_eye_openness() const {
    std::lock_guard<std::mutex> lock(mutex);
    return right_eye_openness;
}

void GazeTrackingState::set_eye_openness(float p_left, float p_right) {
    std::lock_guard<std::mutex> lock(mutex);
    left_eye_openness = p_left;
    right_eye_openness = p_right;
}

void GazeTrackingState::set_smoother(const Ref<Smoother> &p_smoother) {
    Array init_state;
    if (p_smoother.is_valid()) {
        init_state = p_smoother->_smoother_init();
    }
    std::lock_guard<std::mutex> lock(mutex);
    screen_smoother = p_smoother;
    if (screen_smoother.is_valid()) {
        smoother_state = init_state;
    } else {
        smoother_state.clear();
    }
}

Ref<Smoother> GazeTrackingState::get_smoother() const {
    std::lock_guard<std::mutex> lock(mutex);
    return screen_smoother;
}

Array GazeTrackingState::get_eye_crops() const {
    std::lock_guard<std::mutex> lock(mutex);
    Array crops;
    crops.push_back(left_eye_crop);
    crops.push_back(right_eye_crop);
    return crops;
}

void GazeTrackingState::set_eye_crops(const Ref<Image> &p_left_crop, const Ref<Image> &p_right_crop) {
    std::lock_guard<std::mutex> lock(mutex);
    left_eye_crop = p_left_crop;
    right_eye_crop = p_right_crop;
}

Vector3 GazeTrackingState::project_ray_to_camera_plane(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const {
    Gaze::GodotCameraVector3 origin(p_origin_cam.x, p_origin_cam.y, p_origin_cam.z);
    Gaze::GodotCameraVector3 direction(p_direction_cam.x, p_direction_cam.y, p_direction_cam.z);
    Gaze::GodotCameraVector3 pt = Gaze::project_ray_to_camera_plane(origin, direction);
    if (!pt.is_finite()) {
        return Vector3(NAN, NAN, NAN);
    }
    return Vector3(pt.x, pt.y, pt.z);
}

Vector2 GazeTrackingState::project_ray_to_viewport(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const {
    Ref<GazeDeviceProfile> profile_copy;
    {
        std::lock_guard<std::mutex> lock(mutex);
        profile_copy = device_profile;
    }
    return project_window_px_unlocked(profile_copy, GazeDisplayServer::get_singleton(), p_origin_cam, p_direction_cam);
}

Vector2 GazeTrackingState::project_ray_to_canvas(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam, const CanvasItem *p_local_to) const {
    Vector2 win_pos = project_ray_to_viewport(p_origin_cam, p_direction_cam);
    if (!win_pos.is_finite()) {
        return Vector2(NAN, NAN);
    }
    GazeDisplayServer *gds = GazeDisplayServer::get_singleton();
    if (gds) {
        return gds->window_px_to_canvas(win_pos, p_local_to);
    }
    return win_pos;
}

void GazeTrackingState::apply_completed_frame(const CompletedFrameSnapshot &p_snap) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (p_snap.camera_size.x > 0 && p_snap.camera_size.y > 0) {
            camera_size = p_snap.camera_size;
        }
        if (p_snap.face_detected) {
            face_detected = true;
            head_pose_translation = Gaze::GodotCameraVector3(
                p_snap.head_translation.x,
                p_snap.head_translation.y,
                p_snap.head_translation.z
            );
            head_pose_rotation = Gaze::GodotCameraVector3(
                p_snap.head_rotation.x,
                p_snap.head_rotation.y,
                p_snap.head_rotation.z
            );
            head_relative_transform = p_snap.head_transform;
            landmarks_2d = p_snap.landmarks_2d;
            face_bbox = p_snap.face_bbox;
            face_obb_2d = p_snap.face_obb_2d;
            if (auto_roll_enabled) {
                roll_hint_rad = p_snap.roll_hint_rad;
            }
            temporal_tracking = p_snap.is_temporal_tracking;
            left_eye_openness = p_snap.left_eye_openness;
            right_eye_openness = p_snap.right_eye_openness;
            left_eye_crop = p_snap.left_eye_crop;
            right_eye_crop = p_snap.right_eye_crop;
            if (!p_snap.gaze_success) {
                gaze_origin_cam = Vector3();
                gaze_direction_cam = Vector3();
                gaze_success = false;
                latest_projected_gaze = Vector2(NAN, NAN);
                latest_filtered_gaze = Vector2(NAN, NAN);
                latest_projected_gaze_mm = Vector2(NAN, NAN);
                latest_filtered_gaze_mm = Vector2(NAN, NAN);
            }
        } else {
            face_detected = false;
            head_pose_translation = Gaze::GodotCameraVector3();
            head_pose_rotation = Gaze::GodotCameraVector3();
            head_relative_transform = Transform3D();
            landmarks_2d.clear();
            face_bbox = Rect2();
            face_obb_2d.clear();
            temporal_tracking = false;
            left_eye_openness = 0.0f;
            right_eye_openness = 0.0f;
            left_eye_crop.unref();
            right_eye_crop.unref();
            gaze_origin_cam = Vector3();
            gaze_direction_cam = Vector3();
            gaze_success = false;
            latest_projected_gaze = Vector2(NAN, NAN);
            latest_filtered_gaze = Vector2(NAN, NAN);
            latest_projected_gaze_mm = Vector2(NAN, NAN);
            latest_filtered_gaze_mm = Vector2(NAN, NAN);
        }
    }

    if (p_snap.face_detected && p_snap.gaze_success) {
        set_gaze(p_snap.gaze_origin, p_snap.gaze_direction);
    }
}

void GazeTrackingState::set_most_recent_event(const Ref<InputEventGazeBase> &p_event) {
    std::lock_guard<std::mutex> lock(mutex);
    most_recent_event = p_event;
}

Ref<InputEventGazeBase> GazeTrackingState::get_most_recent_event() const {
    std::lock_guard<std::mutex> lock(mutex);
    return most_recent_event;
}

void GazeTrackingState::set_event_factory(const Ref<GazeEventFactory> &p_factory) {
    Ref<GazeEventFactory> target = p_factory;
    if (target.is_null()) {
        Ref<GazeServerEventFactory> def_factory;
        def_factory.instantiate();
        target = def_factory;
    }
    std::lock_guard<std::mutex> lock(mutex);
    event_factory = target;
    event_factory_checked = true;
}

void GazeTrackingState::ensure_event_factory_loaded() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (event_factory_checked) {
            return;
        }
        if (event_factory.is_valid() && Object::cast_to<GazeServerEventFactory>(event_factory.ptr()) == nullptr) {
            event_factory_checked = true;
            return;
        }
    }

    Ref<GazeEventFactory> loaded_factory;
    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps && ps->has_setting("gaze/events/event_factory_path")) {
        String factory_path = ps->get_setting("gaze/events/event_factory_path");
        if (!factory_path.is_empty()) {
            ResourceLoader *rl = ResourceLoader::get_singleton();
            if (rl) {
                Ref<Resource> res = rl->load(factory_path);
                if (res.is_valid()) {
                    GazeEventFactory *fact = Object::cast_to<GazeEventFactory>(res.ptr());
                    if (fact) {
                        loaded_factory = fact;
                    }
                }
            }
        }
    }

    if (loaded_factory.is_null()) {
        Ref<GazeServerEventFactory> def_factory;
        def_factory.instantiate();
        loaded_factory = def_factory;
    }

    std::lock_guard<std::mutex> lock(mutex);
    if (!event_factory_checked) {
        if (loaded_factory.is_valid() && (event_factory.is_null() || Object::cast_to<GazeServerEventFactory>(loaded_factory.ptr()) == nullptr)) {
            event_factory = loaded_factory;
        } else if (event_factory.is_null()) {
            event_factory = loaded_factory;
        }
        event_factory_checked = true;
    }
}

Ref<GazeEventFactory> GazeTrackingState::get_event_factory() {
    ensure_event_factory_loaded();
    std::lock_guard<std::mutex> lock(mutex);
    return event_factory;
}

Ref<InputEventGaze> GazeTrackingState::create_default_event() {
    ensure_event_factory_loaded();

    uint64_t now_usec = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 0;
    uint64_t frame_id = 0;
    float l_open = 1.0f;
    float r_open = 1.0f;
    Vector2 local_win_px;
    Transform3D head_xform;
    Vector3 gaze_o(0, 0, 0);
    Vector3 gaze_d(0, 0, -1);
    bool gaze_ok = false;
    Ref<GazeDeviceProfile> profile_copy;

    {
        std::lock_guard<std::mutex> lock(mutex);
        frame_id = ++current_frame_id;
        l_open = left_eye_openness;
        r_open = right_eye_openness;
        local_win_px = latest_filtered_gaze;
        head_xform = head_relative_transform;
        gaze_ok = gaze_success || (face_detected && gaze_direction_cam.length_squared() > 0.001f);
        if (gaze_ok) {
            gaze_o = gaze_origin_cam;
            gaze_d = gaze_direction_cam;
        }
        profile_copy = device_profile;
    }

    GazeDisplayServer *gds = GazeDisplayServer::get_singleton();
    Vector2 win_pos = gds ? Vector2(gds->get_window_rect_pixels().position) : Vector2(0, 0);
    Vector2 screen_pos = local_win_px.is_finite() ? (local_win_px + win_pos) : Vector2(NAN, NAN);
    Vector2 local_canvas = local_win_px;
    if (gds && local_win_px.is_finite()) {
        local_canvas = gds->window_px_to_canvas(local_win_px);
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (local_canvas.is_finite()) {
            last_gaze_pos = local_canvas;
            last_screen_pos = screen_pos;
        }
        last_event_time_usec = now_usec;
    }

    Ref<InputEventGaze> event;
    event.instantiate();
    event->set_frame_id(frame_id);
    event->set_timestamp_usec(now_usec);
    event->set_left_eye_openness(l_open);
    event->set_right_eye_openness(r_open);
    event->set_eye_gaze(local_canvas);

    if (!head_xform.basis.is_rotation()) {
        head_xform.basis = Basis();
    }
    event->set_head_transform(head_xform);

    Vector3 norm_gaze_dir = gaze_d.is_normalized() ? gaze_d : gaze_d.normalized();
    if (norm_gaze_dir.length_squared() < 1e-4) {
        norm_gaze_dir = Vector3(0, 0, -1);
    }
    Basis gaze_basis = Basis::looking_at(norm_gaze_dir, Vector3(0, 1, 0));
    if (!gaze_basis.is_rotation()) {
        gaze_basis = Basis();
    }
    event->set_eye_transform(Transform3D(gaze_basis, gaze_o));

    Vector3 nose_orig = head_xform.origin;
    Vector3 nose_fwd = -head_xform.basis.get_column(2);
    if (nose_fwd.length_squared() < 1e-4) {
        nose_fwd = Vector3(0, 0, 1);
    } else {
        nose_fwd = nose_fwd.normalized();
    }
    Vector2 nose_win_px = project_window_px_unlocked(profile_copy, gds, nose_orig, nose_fwd);
    Vector2 nose_canvas = Vector2(NAN, NAN);
    if (nose_win_px.is_finite()) {
        nose_canvas = gds ? gds->window_px_to_canvas(nose_win_px) : nose_win_px;
    }
    event->set_nose_gaze(nose_canvas);

    return event;
}

Ref<InputEventGazeMissing> GazeTrackingState::create_default_missing_event(int p_reason) {
    uint64_t now_usec = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 0;
    uint64_t frame_id = 0;
    float l_open = 0.0f;
    float r_open = 0.0f;
    {
        std::lock_guard<std::mutex> lock(mutex);
        frame_id = ++current_frame_id;
        l_open = left_eye_openness;
        r_open = right_eye_openness;
    }

    Ref<InputEventGazeMissing> event;
    event.instantiate();
    event->set_frame_id(frame_id);
    event->set_timestamp_usec(now_usec);
    event->set_reason(static_cast<InputEventGazeMissing::MissingReason>(p_reason));
    event->set_left_eye_openness(l_open);
    event->set_right_eye_openness(r_open);
    return event;
}

uint64_t GazeTrackingState::get_last_event_time_usec() const {
    std::lock_guard<std::mutex> lock(mutex);
    return last_event_time_usec;
}

void GazeTrackingState::commit_synthesized_event_meta(
    uint64_t p_now_usec,
    const Vector2 &p_canvas_pos,
    const Vector2 &p_screen_pos,
    uint64_t &r_frame_id
) {
    std::lock_guard<std::mutex> lock(mutex);
    r_frame_id = ++current_frame_id;
    last_event_time_usec = p_now_usec;
    last_gaze_pos = p_canvas_pos;
    last_screen_pos = p_screen_pos;
}

} // namespace godot

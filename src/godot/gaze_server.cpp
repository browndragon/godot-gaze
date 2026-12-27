#include "gaze_server.hpp"
#include "gaze_display_server.hpp"
#include "gaze_pipeline_runner.hpp"
#include "gaze_pointer_controller.hpp"
#include "gaze_tracking_state.hpp"
#include "gaze_version.hpp"
#include "log.hpp"
#include "register_types.hpp"
#include "vision_server.hpp"

#include <godot_cpp/classes/canvas_item.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/input.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <cmath>

namespace godot {

GazeServer *GazeServer::singleton = nullptr;

static Ref<InputEventGazeBase> _invoke_event_factory_gaze(const Ref<GazeEventFactory> &p_factory) {
    if (p_factory.is_null()) {
        return Ref<InputEventGazeBase>();
    }
    if (p_factory->get_script().get_type() != Variant::NIL) {
        return p_factory->call("create_gaze_event");
    }
    return p_factory->create_gaze_event();
}

static Ref<InputEventGazeBase> _invoke_event_factory_missing(const Ref<GazeEventFactory> &p_factory, int p_reason) {
    if (p_factory.is_null()) {
        return Ref<InputEventGazeBase>();
    }
    if (p_factory->get_script().get_type() != Variant::NIL) {
        return p_factory->call("create_missing_event", p_reason);
    }
    return p_factory->create_missing_event(p_reason);
}

static void _populate_gaze_frame(GazeFrame *p_frame, const Gaze::GazeFrameData *p_data, PackedVector2Array &r_landmarks, Rect2 &r_face_bbox, PackedVector2Array &r_face_obb) {
    p_frame->set_camera_size(Vector2i(p_data->camera_width, p_data->camera_height));
    p_frame->set_face_detected(p_data->face_detected);
    p_frame->set_gaze_success(p_data->gaze_success);

    r_face_bbox = Rect2(
        p_data->face_bbox_cam.x,
        p_data->face_bbox_cam.y,
        p_data->face_bbox_cam.width,
        p_data->face_bbox_cam.height
    );
    p_frame->set_face_bbox(r_face_bbox);

    r_face_obb.resize(4);
    for (int k = 0; k < 4; ++k) {
        r_face_obb[k] = Vector2(p_data->face_obb_cam_px[k * 2 + 0], p_data->face_obb_cam_px[k * 2 + 1]);
    }
    p_frame->set_face_obb(r_face_obb);
    p_frame->set_is_temporal_tracking(p_data->tracking_mode == Gaze::PipelineTrackingMode::TRACKING);
    p_frame->set_left_eye_openness(p_data->left_eye_openness);
    p_frame->set_right_eye_openness(p_data->right_eye_openness);
    p_frame->set_timestamp(p_data->timestamp);

    Vector3 head_t(p_data->head_translation.x, p_data->head_translation.y, p_data->head_translation.z);
    Vector3 head_r(p_data->head_rotation.x, p_data->head_rotation.y, p_data->head_rotation.z);
    p_frame->set_head_translation(head_t);
    p_frame->set_head_rotation(head_r);

    Vector3 gaze_o(p_data->gaze_origin.x, p_data->gaze_origin.y, p_data->gaze_origin.z);
    Vector3 gaze_d(p_data->gaze_direction.x, p_data->gaze_direction.y, p_data->gaze_direction.z);
    p_frame->set_gaze_origin(gaze_o);
    p_frame->set_gaze_direction(gaze_d);

    if (p_data->has_landmarks_2d) {
        r_landmarks.resize(35);
        for (int i = 0; i < 35; ++i) {
            r_landmarks[i] = Vector2(p_data->landmarks_2d_px[i * 2 + 0], p_data->landmarks_2d_px[i * 2 + 1]);
        }
    } else {
        r_landmarks.clear();
    }
    p_frame->set_face_landmarks_2d(r_landmarks);
    if (p_data->has_debug_crops) {
        p_frame->post_process();
    }
}

static GazeTrackingState::CompletedFrameSnapshot _build_completed_snapshot(
    const Gaze::GazeFrameData *p_data,
    const GazeFrame *p_frame,
    const PackedVector2Array &p_landmarks,
    const Rect2 &p_face_bbox,
    const PackedVector2Array &p_face_obb
) {
    GazeTrackingState::CompletedFrameSnapshot snap;
    snap.camera_size = Vector2i(p_data->camera_width, p_data->camera_height);
    snap.face_detected = p_data->face_detected;
    snap.gaze_success = p_data->gaze_success;
    if (!p_data->face_detected) {
        return snap;
    }

    const auto &gb = p_data->head_transform.basis;
    Basis godot_basis(
        Vector3(gb.x.x, gb.x.y, gb.x.z),
        Vector3(gb.y.x, gb.y.y, gb.y.z),
        Vector3(gb.z.x, gb.z.y, gb.z.z)
    );
    if (!godot_basis.is_orthogonal() || !godot_basis.is_rotation()) {
        godot_basis.orthonormalize();
    }
    if (!godot_basis.is_rotation()) {
        godot_basis = Basis();
    }

    snap.head_translation = Vector3(p_data->head_translation.x, p_data->head_translation.y, p_data->head_translation.z);
    snap.head_rotation = Vector3(p_data->head_rotation.x, p_data->head_rotation.y, p_data->head_rotation.z);
    snap.head_transform = Transform3D(godot_basis, snap.head_translation);
    snap.landmarks_2d = p_landmarks;
    snap.face_bbox = p_face_bbox;
    snap.face_obb_2d = p_face_obb;
    snap.is_temporal_tracking = (p_data->tracking_mode == Gaze::PipelineTrackingMode::TRACKING);
    snap.roll_hint_rad = p_data->roll_hint_rad;
    snap.left_eye_openness = p_data->left_eye_openness;
    snap.right_eye_openness = p_data->right_eye_openness;
    if (p_data->has_debug_crops) {
        snap.left_eye_crop = p_frame->get_left_eye_crop();
        snap.right_eye_crop = p_frame->get_right_eye_crop();
    }
    snap.gaze_origin = Vector3(p_data->gaze_origin.x, p_data->gaze_origin.y, p_data->gaze_origin.z);
    snap.gaze_direction = Vector3(p_data->gaze_direction.x, p_data->gaze_direction.y, p_data->gaze_direction.z);
    return snap;
}

GazeServer *GazeServer::get_singleton() {
    if (!singleton) {
        setup_gaze_singletons();
    }
    return singleton;
}

void GazeServer::_bind_methods() {
    // High level lifecycle
    ClassDB::bind_method(D_METHOD("start_tracking"), &GazeServer::start_tracking);
    ClassDB::bind_method(D_METHOD("stop_tracking", "immediate"), &GazeServer::stop_tracking, DEFVAL(false));
    ClassDB::bind_method(D_METHOD("_deferred_stop_check"), &GazeServer::_deferred_stop_check);
    ClassDB::bind_method(D_METHOD("is_tracking_active"), &GazeServer::is_tracking_active);
    ClassDB::bind_method(D_METHOD("get_most_recent_event"), &GazeServer::get_most_recent_event);
    ClassDB::bind_method(D_METHOD("ensure_process_connected"), &GazeServer::ensure_process_connected);
    ClassDB::bind_method(D_METHOD("trigger_process"), &GazeServer::trigger_process);
    ClassDB::bind_method(D_METHOD("start_processing"), &GazeServer::start_processing);
    ClassDB::bind_method(D_METHOD("stop_processing"), &GazeServer::stop_processing);
    ClassDB::bind_method(D_METHOD("reset"), &GazeServer::reset);
    ClassDB::bind_method(D_METHOD("get_active_tracker_count"), &GazeServer::get_active_tracker_count);

    // Hardware Profile & Configuration
    ClassDB::bind_method(D_METHOD("set_device_profile", "profile"), &GazeServer::set_device_profile);
    ClassDB::bind_method(D_METHOD("get_device_profile"), &GazeServer::get_device_profile);
    ClassDB::bind_method(D_METHOD("load_device_profile_from_settings"), &GazeServer::load_device_profile_from_settings);
    ClassDB::bind_method(D_METHOD("set_camera_vision_rid", "vision_camera_rid"), &GazeServer::set_camera_vision_rid);
    ClassDB::bind_method(D_METHOD("get_camera_vision_rid"), &GazeServer::get_camera_vision_rid);
    ClassDB::bind_method(D_METHOD("set_pipeline_config", "config"), &GazeServer::set_pipeline_config);
    ClassDB::bind_method(D_METHOD("get_pipeline_config"), &GazeServer::get_pipeline_config);

    // Face Tracking & Head Pose
    ClassDB::bind_method(D_METHOD("is_face_detected"), &GazeServer::is_face_detected);
    ClassDB::bind_method(D_METHOD("get_head_transform"), &GazeServer::get_head_transform);
    ClassDB::bind_method(D_METHOD("get_head_position"), &GazeServer::get_head_position);
    ClassDB::bind_method(D_METHOD("get_head_rotation"), &GazeServer::get_head_rotation);
    ClassDB::bind_method(D_METHOD("get_head_pose_euler_deg"), &GazeServer::get_head_pose_euler_deg);
    ClassDB::bind_method(D_METHOD("set_face_pose", "translation", "rotation", "detected"), &GazeServer::set_face_pose);
    ClassDB::bind_method(D_METHOD("set_face_transform", "transform", "rotation", "detected"), &GazeServer::set_face_transform);
    ClassDB::bind_method(D_METHOD("get_face_landmarks_2d"), &GazeServer::get_face_landmarks_2d);
    ClassDB::bind_method(D_METHOD("set_face_landmarks_2d", "landmarks"), &GazeServer::set_face_landmarks_2d);
    ClassDB::bind_method(D_METHOD("get_face_bbox"), &GazeServer::get_face_bbox);
    ClassDB::bind_method(D_METHOD("set_face_bbox", "bbox"), &GazeServer::set_face_bbox);
    ClassDB::bind_method(D_METHOD("get_face_obb_2d"), &GazeServer::get_face_obb_2d);
    ClassDB::bind_method(D_METHOD("set_face_obb_2d", "obb"), &GazeServer::set_face_obb_2d);
    ClassDB::bind_method(D_METHOD("is_temporal_tracking"), &GazeServer::is_temporal_tracking);
    ClassDB::bind_method(D_METHOD("set_is_temporal_tracking", "temporal"), &GazeServer::set_is_temporal_tracking);
    ClassDB::bind_method(D_METHOD("set_roll_hint", "roll_hint_rad"), &GazeServer::set_roll_hint);
    ClassDB::bind_method(D_METHOD("get_roll_hint"), &GazeServer::get_roll_hint);
    ClassDB::bind_method(D_METHOD("set_auto_roll_enabled", "enabled"), &GazeServer::set_auto_roll_enabled);
    ClassDB::bind_method(D_METHOD("is_auto_roll_enabled"), &GazeServer::is_auto_roll_enabled);

    ClassDB::bind_method(D_METHOD("set_roll_hint_hysteresis_deg", "deg"), &GazeServer::set_roll_hint_hysteresis_deg);
    ClassDB::bind_method(D_METHOD("get_roll_hint_hysteresis_deg"), &GazeServer::get_roll_hint_hysteresis_deg);
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "roll_hint_hysteresis_deg"), "set_roll_hint_hysteresis_deg", "get_roll_hint_hysteresis_deg");

    ClassDB::bind_method(D_METHOD("set_tracking_roi_lm_ratio_min", "ratio"), &GazeServer::set_tracking_roi_lm_ratio_min);
    ClassDB::bind_method(D_METHOD("get_tracking_roi_lm_ratio_min"), &GazeServer::get_tracking_roi_lm_ratio_min);
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "tracking_roi_lm_ratio_min"), "set_tracking_roi_lm_ratio_min", "get_tracking_roi_lm_ratio_min");

    ClassDB::bind_method(D_METHOD("set_tracking_roi_lm_ratio_max", "ratio"), &GazeServer::set_tracking_roi_lm_ratio_max);
    ClassDB::bind_method(D_METHOD("get_tracking_roi_lm_ratio_max"), &GazeServer::get_tracking_roi_lm_ratio_max);
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "tracking_roi_lm_ratio_max"), "set_tracking_roi_lm_ratio_max", "get_tracking_roi_lm_ratio_max");

    // Eye & Gaze Tracking
    ClassDB::bind_method(D_METHOD("is_gaze_detected"), &GazeServer::is_gaze_detected);
    ClassDB::bind_method(D_METHOD("get_gaze_origin"), &GazeServer::get_gaze_origin);
    ClassDB::bind_method(D_METHOD("get_gaze_direction"), &GazeServer::get_gaze_direction);
    ClassDB::bind_method(D_METHOD("set_gaze", "origin_cam", "direction_cam"), &GazeServer::set_gaze);
    ClassDB::bind_method(D_METHOD("get_gaze_screen_px", "smoothed"), &GazeServer::get_gaze_screen_px, DEFVAL(true));
    ClassDB::bind_method(D_METHOD("get_gaze_screen_mm", "smoothed"), &GazeServer::get_gaze_screen_mm, DEFVAL(true));
    ClassDB::bind_method(D_METHOD("get_left_eye_openness"), &GazeServer::get_left_eye_openness);
    ClassDB::bind_method(D_METHOD("get_right_eye_openness"), &GazeServer::get_right_eye_openness);
    ClassDB::bind_method(D_METHOD("set_eye_openness", "left", "right"), &GazeServer::set_eye_openness);
    ClassDB::bind_method(D_METHOD("set_smoother", "smoother"), &GazeServer::set_smoother);
    ClassDB::bind_method(D_METHOD("get_smoother"), &GazeServer::get_smoother);
    ClassDB::bind_method(D_METHOD("get_eye_crops"), &GazeServer::get_eye_crops);
    ClassDB::bind_method(D_METHOD("set_eye_crops", "left_crop", "right_crop"), &GazeServer::set_eye_crops);
    ClassDB::bind_method(D_METHOD("get_camera_texture"), &GazeServer::get_camera_texture);
    ClassDB::bind_method(D_METHOD("get_camera_size"), &GazeServer::get_camera_size);
    ClassDB::bind_method(D_METHOD("set_debug_outputs_requested", "requested"), &GazeServer::set_debug_outputs_requested);
    ClassDB::bind_method(D_METHOD("is_debug_outputs_requested"), &GazeServer::is_debug_outputs_requested);
    ClassDB::bind_method(D_METHOD("get_pipeline_stage_timings"), &GazeServer::get_pipeline_stage_timings);

    // Ray Projection Math
    ClassDB::bind_method(D_METHOD("project_ray_to_camera_plane", "origin_cam", "direction_cam"), &GazeServer::project_ray_to_camera_plane);
    ClassDB::bind_method(D_METHOD("project_ray_to_canvas", "origin_cam", "direction_cam", "local_to"), &GazeServer::project_ray_to_canvas, DEFVAL(nullptr));
    ClassDB::bind_method(D_METHOD("project_ray_to_viewport", "origin_cam", "direction_cam"), &GazeServer::project_ray_to_viewport);

    // Event Factory & Emulation
    ClassDB::bind_method(D_METHOD("set_event_factory", "factory"), &GazeServer::set_event_factory);
    ClassDB::bind_method(D_METHOD("get_event_factory"), &GazeServer::get_event_factory);
    ClassDB::bind_method(D_METHOD("create_default_event"), &GazeServer::create_default_event);
    ClassDB::bind_method(D_METHOD("create_default_missing_event", "reason"), &GazeServer::create_default_missing_event);

    ClassDB::bind_method(D_METHOD("set_emulate_gaze_from_mouse", "enable"), &GazeServer::set_emulate_gaze_from_mouse);
    ClassDB::bind_method(D_METHOD("get_emulate_gaze_from_mouse"), &GazeServer::get_emulate_gaze_from_mouse);
    ClassDB::bind_method(D_METHOD("is_mouse_emulated"), &GazeServer::is_mouse_emulated);
    ClassDB::bind_method(D_METHOD("set_emulate_mouse_from_gaze", "enable"), &GazeServer::set_emulate_mouse_from_gaze);
    ClassDB::bind_method(D_METHOD("get_emulate_mouse_from_gaze"), &GazeServer::get_emulate_mouse_from_gaze);
    ClassDB::bind_method(D_METHOD("set_default_clamping", "clamping"), &GazeServer::set_default_clamping);
    ClassDB::bind_method(D_METHOD("is_clamping_by_default"), &GazeServer::is_clamping_by_default);

    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "default_clamping"), "set_default_clamping", "is_clamping_by_default");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "emulate_mouse_from_gaze"), "set_emulate_mouse_from_gaze", "get_emulate_mouse_from_gaze");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "emulate_gaze_from_mouse"), "set_emulate_gaze_from_mouse", "get_emulate_gaze_from_mouse");

    ClassDB::bind_method(D_METHOD("is_physical_mouse_still"), &GazeServer::is_physical_mouse_still);
    ClassDB::bind_method(D_METHOD("is_physical_mouse_active"), &GazeServer::is_physical_mouse_active);
    ClassDB::bind_method(D_METHOD("set_mouse_stillness_duration", "sec"), &GazeServer::set_mouse_stillness_duration);
    ClassDB::bind_method(D_METHOD("get_mouse_stillness_duration"), &GazeServer::get_mouse_stillness_duration);
    ClassDB::bind_method(D_METHOD("set_mouse_stillness_threshold_px", "px"), &GazeServer::set_mouse_stillness_threshold_px);
    ClassDB::bind_method(D_METHOD("get_mouse_stillness_threshold_px"), &GazeServer::get_mouse_stillness_threshold_px);

    ClassDB::bind_method(D_METHOD("set_mouse_emulation_transition_sec", "sec"), &GazeServer::set_mouse_emulation_transition_sec);
    ClassDB::bind_method(D_METHOD("get_mouse_emulation_transition_sec"), &GazeServer::get_mouse_emulation_transition_sec);

    ClassDB::bind_method(D_METHOD("set_verbosity", "level"), &GazeServer::set_verbosity);
    ClassDB::bind_method(D_METHOD("get_verbosity"), &GazeServer::get_verbosity);
    ClassDB::bind_method(D_METHOD("get_camera_permission_status"), &GazeServer::get_camera_permission_status);
    ClassDB::bind_method(D_METHOD("_on_vision_camera_permission_changed", "status"), &GazeServer::_on_vision_camera_permission_changed);

    ClassDB::bind_static_method("GazeServer", D_METHOD("get_build_info"), &GazeServer::get_build_info);
    ClassDB::bind_static_method("GazeServer", D_METHOD("is_synthetic_mouse_event", "event"), &GazeServer::is_synthetic_mouse_event);
    BIND_CONSTANT(DEVICE_ID_GAZE_SYNTHETIC);

    BIND_ENUM_CONSTANT(CAMERA_PERMISSION_UNKNOWN);
    BIND_ENUM_CONSTANT(CAMERA_PERMISSION_PROMPTING);
    BIND_ENUM_CONSTANT(CAMERA_PERMISSION_GRANTED);
    BIND_ENUM_CONSTANT(CAMERA_PERMISSION_DENIED);
    BIND_ENUM_CONSTANT(CAMERA_PERMISSION_RESTRICTED);
    BIND_ENUM_CONSTANT(CAMERA_PERMISSION_TIMED_OUT);

    ADD_SIGNAL(MethodInfo("gaze_frame_began", PropertyInfo(Variant::OBJECT, "gaze_frame", PROPERTY_HINT_RESOURCE_TYPE, "GazeFrame")));
    ADD_SIGNAL(MethodInfo("gaze_frame_ready", PropertyInfo(Variant::OBJECT, "gaze_frame", PROPERTY_HINT_RESOURCE_TYPE, "GazeFrame")));
    ADD_SIGNAL(MethodInfo("camera_permission_changed", PropertyInfo(Variant::INT, "status")));
}

GazeServer::GazeServer() {
    singleton = this;
    tracking_state = std::make_unique<GazeTrackingState>();
    pipeline_runner = std::make_unique<GazePipelineRunner>();
    pointer_controller = std::make_unique<GazePointerController>();

    pipeline_runner->init_from_settings();

    VisionServer *vs = VisionServer::get_singleton();
    if (vs) {
        if (!vs->is_connected("camera_permission_changed", Callable(this, "_on_vision_camera_permission_changed"))) {
            vs->connect("camera_permission_changed", Callable(this, "_on_vision_camera_permission_changed"));
        }
        RID default_vision_cam = vs->camera_create();
        tracking_state->set_camera_vision_rid(default_vision_cam);
        Gaze::PipelineConfig cfg = pipeline_runner->get_active_config();
        if (default_vision_cam.is_valid() && cfg.desired_camera_width > 0 && cfg.desired_camera_height > 0) {
            vs->camera_set_resolution(default_vision_cam, cfg.desired_camera_width, cfg.desired_camera_height);
        }
    }

    tracking_state->load_device_profile_from_settings();
}

GazeServer::~GazeServer() {
    Gaze::log_info(2, "GazeServer_Destructor_Began");
    if (pipeline_runner) {
        pipeline_runner->reset_trackers_to_zero();
    }
    stop_processing();

    Gaze::log_info(2, "GazeServer_Destructor_PipelineReset_Began");
    if (pipeline_runner) {
        pipeline_runner->destroy_pool_wrappers();
    }
    Gaze::log_info(2, "GazeServer_Destructor_PipelineReset_Finished");

    VisionServer *vs = VisionServer::get_singleton();
    if (vs && vs->is_connected("camera_permission_changed", Callable(this, "_on_vision_camera_permission_changed"))) {
        vs->disconnect("camera_permission_changed", Callable(this, "_on_vision_camera_permission_changed"));
    }

    singleton = nullptr;
    Gaze::log_info(2, "GazeServer_Destructor_Finished");
}

void GazeServer::disconnect_process_if_connected() {
    SceneTree *st = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
    if (st && st->is_connected("process_frame", Callable(this, "trigger_process"))) {
        st->disconnect("process_frame", Callable(this, "trigger_process"));
    }
}

static void dispatch_pointer_actions(const GazePointerController::PointerDispatchActions &p_actions) {
    GazeDisplayServer *gds = GazeDisplayServer::get_singleton();
    if (!gds) {
        return;
    }
    if (p_actions.send_motion) {
        gds->parse_mouse_motion(p_actions.motion_pos, p_actions.motion_rel, p_actions.motion_vel);
    }
    if (p_actions.send_button) {
        gds->parse_mouse_button(MouseButton::MOUSE_BUTTON_LEFT, p_actions.button_pressed, p_actions.button_pos);
    }
}

void GazeServer::ensure_process_connected() {
    SceneTree *st = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
    if (st && !st->is_connected("process_frame", Callable(this, "trigger_process"))) {
        st->connect("process_frame", Callable(this, "trigger_process"));
    }
}

bool GazeServer::start_processing() {
    if (!pipeline_runner->start_processing(tracking_state->get_camera_vision_rid())) {
        return false;
    }
    ensure_process_connected();
    return true;
}

void GazeServer::stop_processing() {
    pipeline_runner->stop_processing(tracking_state->get_camera_vision_rid());
    disconnect_process_if_connected();
    dispatch_pointer_actions(pointer_controller->stop_processing());
}

bool GazeServer::start_tracking() {
    bool transitioned = pipeline_runner->start_tracking(tracking_state->get_camera_vision_rid());
    if (pipeline_runner->is_tracking_active()) {
        ensure_process_connected();
    }
    return transitioned;
}

void GazeServer::stop_tracking(bool p_immediate) {
    bool should_defer = false;
    pipeline_runner->stop_tracking(p_immediate, tracking_state->get_camera_vision_rid(), should_defer);
    if (p_immediate && !pipeline_runner->is_tracking_active()) {
        disconnect_process_if_connected();
        dispatch_pointer_actions(pointer_controller->stop_processing());
    } else if (should_defer) {
        Callable(this, "_deferred_stop_check").call_deferred();
    }
}

void GazeServer::_deferred_stop_check() {
    if (pipeline_runner->deferred_stop_check(tracking_state->get_camera_vision_rid())) {
        disconnect_process_if_connected();
        dispatch_pointer_actions(pointer_controller->stop_processing());
    }
}

bool GazeServer::is_tracking_active() const {
    return pipeline_runner->is_tracking_active();
}

Ref<InputEventGazeBase> GazeServer::get_most_recent_event() const {
    return tracking_state->get_most_recent_event();
}

void GazeServer::reset() {
    pipeline_runner->clear_work_queue();
    dispatch_pointer_actions(pointer_controller->reset());
    tracking_state->reset();
}

int GazeServer::get_active_tracker_count() const {
    return pipeline_runner->get_active_tracker_count();
}

// --- Hardware Profile & Setup ---

void GazeServer::set_device_profile(const Ref<GazeDeviceProfile> &p_profile) {
    tracking_state->set_device_profile(p_profile);
}

Ref<GazeDeviceProfile> GazeServer::get_device_profile() const {
    return tracking_state->get_device_profile();
}

bool GazeServer::load_device_profile_from_settings() {
    return tracking_state->load_device_profile_from_settings();
}

void GazeServer::set_camera_vision_rid(RID p_vision_camera) {
    tracking_state->set_camera_vision_rid(p_vision_camera);
}

RID GazeServer::get_camera_vision_rid() const {
    return tracking_state->get_camera_vision_rid();
}

void GazeServer::set_pipeline_config(const Ref<GazePipelineConfig> &p_config) {
    pipeline_runner->set_pipeline_config(p_config);
    if (p_config.is_valid()) {
        Gaze::PipelineConfig cfg = pipeline_runner->get_active_config();
        VisionServer *vs = VisionServer::get_singleton();
        RID cam_rid = tracking_state->get_camera_vision_rid();
        if (vs && cam_rid.is_valid() && cfg.desired_camera_width > 0 && cfg.desired_camera_height > 0) {
            vs->camera_set_resolution(cam_rid, cfg.desired_camera_width, cfg.desired_camera_height);
        }
    }
}

Ref<GazePipelineConfig> GazeServer::get_pipeline_config() const {
    return pipeline_runner->get_pipeline_config();
}

void GazeServer::set_roll_hint_hysteresis_deg(float p_deg) {
    ERR_FAIL_COND_MSG(!std::isfinite(p_deg) || p_deg < 0.0f, "GazeServer: roll_hint_hysteresis_deg must be finite and >= 0.0.");
    pipeline_runner->set_roll_hint_hysteresis_deg(p_deg);
}

float GazeServer::get_roll_hint_hysteresis_deg() const {
    return pipeline_runner->get_roll_hint_hysteresis_deg();
}

void GazeServer::set_tracking_roi_lm_ratio_min(float p_min) {
    const float cur_max = pipeline_runner->get_tracking_roi_lm_ratio_max();
    ERR_FAIL_COND_MSG(!std::isfinite(p_min) || p_min <= 0.0f || p_min >= cur_max,
                      "GazeServer: tracking_roi_lm_ratio_min must be finite, > 0.0, and < tracking_roi_lm_ratio_max.");
    pipeline_runner->set_tracking_roi_lm_ratio_min(p_min);
}

float GazeServer::get_tracking_roi_lm_ratio_min() const {
    return pipeline_runner->get_tracking_roi_lm_ratio_min();
}

void GazeServer::set_tracking_roi_lm_ratio_max(float p_max) {
    const float cur_min = pipeline_runner->get_tracking_roi_lm_ratio_min();
    ERR_FAIL_COND_MSG(!std::isfinite(p_max) || p_max <= cur_min,
                      "GazeServer: tracking_roi_lm_ratio_max must be finite and > tracking_roi_lm_ratio_min.");
    pipeline_runner->set_tracking_roi_lm_ratio_max(p_max);
}

float GazeServer::get_tracking_roi_lm_ratio_max() const {
    return pipeline_runner->get_tracking_roi_lm_ratio_max();
}

// --- Face & Head Pose Tracking ---

bool GazeServer::is_face_detected() const {
    return tracking_state->is_face_detected();
}

Transform3D GazeServer::get_head_transform() const {
    return tracking_state->get_head_transform();
}

Vector3 GazeServer::get_head_position() const {
    return tracking_state->get_head_position();
}

Vector3 GazeServer::get_head_rotation() const {
    return tracking_state->get_head_rotation();
}

Vector3 GazeServer::get_head_pose_euler_deg() const {
    return tracking_state->get_head_pose_euler_deg();
}

void GazeServer::set_face_pose(Vector3 p_translation, Vector3 p_rotation, bool p_detected) {
    tracking_state->set_face_pose(p_translation, p_rotation, p_detected);
}

void GazeServer::set_face_transform(const Transform3D &p_transform, const Vector3 &p_rotation, bool p_detected) {
    tracking_state->set_face_transform(p_transform, p_rotation, p_detected);
}

PackedVector2Array GazeServer::get_face_landmarks_2d() const {
    return tracking_state->get_face_landmarks_2d();
}

void GazeServer::set_face_landmarks_2d(const PackedVector2Array &p_landmarks) {
    tracking_state->set_face_landmarks_2d(p_landmarks);
}

Rect2 GazeServer::get_face_bbox() const {
    return tracking_state->get_face_bbox();
}

void GazeServer::set_face_bbox(const Rect2 &p_bbox) {
    tracking_state->set_face_bbox(p_bbox);
}

PackedVector2Array GazeServer::get_face_obb_2d() const {
    return tracking_state->get_face_obb_2d();
}

void GazeServer::set_face_obb_2d(const PackedVector2Array &p_obb) {
    tracking_state->set_face_obb_2d(p_obb);
}

bool GazeServer::is_temporal_tracking() const {
    return tracking_state->is_temporal_tracking();
}

void GazeServer::set_is_temporal_tracking(bool p_temporal) {
    tracking_state->set_is_temporal_tracking(p_temporal);
}

void GazeServer::set_roll_hint(float p_roll_hint_rad) {
    tracking_state->set_roll_hint(p_roll_hint_rad);
}

float GazeServer::get_roll_hint() const {
    return tracking_state->get_roll_hint();
}

void GazeServer::set_auto_roll_enabled(bool p_enabled) {
    tracking_state->set_auto_roll_enabled(p_enabled);
}

bool GazeServer::is_auto_roll_enabled() const {
    return tracking_state->is_auto_roll_enabled();
}

// --- Eye & Gaze Tracking ---

bool GazeServer::is_gaze_detected() const {
    return tracking_state->is_gaze_detected();
}

Vector3 GazeServer::get_gaze_origin() const {
    return tracking_state->get_gaze_origin();
}

Vector3 GazeServer::get_gaze_direction() const {
    return tracking_state->get_gaze_direction();
}

void GazeServer::set_gaze(Vector3 p_origin_cam, Vector3 p_direction_cam) {
    tracking_state->set_gaze(p_origin_cam, p_direction_cam);
}

Vector2 GazeServer::get_gaze_screen_px(bool p_smoothed) const {
    return tracking_state->get_gaze_screen_px(p_smoothed);
}

Vector2 GazeServer::get_gaze_screen_mm(bool p_smoothed) const {
    return tracking_state->get_gaze_screen_mm(p_smoothed);
}

float GazeServer::get_left_eye_openness() const {
    return tracking_state->get_left_eye_openness();
}

float GazeServer::get_right_eye_openness() const {
    return tracking_state->get_right_eye_openness();
}

void GazeServer::set_eye_openness(float p_left, float p_right) {
    tracking_state->set_eye_openness(p_left, p_right);
}

void GazeServer::set_smoother(const Ref<Smoother> &p_smoother) {
    tracking_state->set_smoother(p_smoother);
}

Ref<Smoother> GazeServer::get_smoother() const {
    return tracking_state->get_smoother();
}

Array GazeServer::get_eye_crops() {
    return tracking_state->get_eye_crops();
}

void GazeServer::set_eye_crops(const Ref<Image> &p_left_crop, const Ref<Image> &p_right_crop) {
    tracking_state->set_eye_crops(p_left_crop, p_right_crop);
}

Ref<Texture2D> GazeServer::get_camera_texture() {
    VisionServer *vs = VisionServer::get_singleton();
    RID cam_rid = tracking_state->get_camera_vision_rid();
    if (!vs || !cam_rid.is_valid()) {
        return Ref<Texture2D>();
    }
    return vs->get_camera_current_texture(cam_rid);
}

Vector2i GazeServer::get_camera_size() const {
    return tracking_state->get_camera_size();
}

void GazeServer::set_debug_outputs_requested(bool p_requested) {
    VisionServer *vs = VisionServer::get_singleton();
    RID cam_rid = tracking_state->get_camera_vision_rid();
    if (vs && cam_rid.is_valid()) {
        vs->camera_set_debug_outputs_requested(cam_rid, p_requested);
    }
}

bool GazeServer::is_debug_outputs_requested() const {
    VisionServer *vs = VisionServer::get_singleton();
    RID cam_rid = tracking_state->get_camera_vision_rid();
    if (!vs || !cam_rid.is_valid()) {
        return false;
    }
    return vs->camera_is_debug_outputs_requested(cam_rid);
}

Dictionary GazeServer::get_pipeline_stage_timings() const {
    return pipeline_runner->get_pipeline_stage_timings(tracking_state->get_camera_vision_rid());
}

// --- Ray Projection Math ---

Vector3 GazeServer::project_ray_to_camera_plane(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const {
    return tracking_state->project_ray_to_camera_plane(p_origin_cam, p_direction_cam);
}

Vector2 GazeServer::project_ray_to_canvas(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam, const CanvasItem *p_local_to) const {
    return tracking_state->project_ray_to_canvas(p_origin_cam, p_direction_cam, p_local_to);
}

Vector2 GazeServer::project_ray_to_viewport(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const {
    return tracking_state->project_ray_to_viewport(p_origin_cam, p_direction_cam);
}

// --- Event Factory ---

void GazeServer::set_event_factory(const Ref<GazeEventFactory> &p_factory) {
    tracking_state->set_event_factory(p_factory);
}

Ref<GazeEventFactory> GazeServer::get_event_factory() {
    return tracking_state->get_event_factory();
}

Ref<InputEventGaze> GazeServer::create_default_event() {
    return tracking_state->create_default_event();
}

Ref<InputEventGazeMissing> GazeServer::create_default_missing_event(int p_reason) {
    return tracking_state->create_default_missing_event(p_reason);
}

// --- Emulation Settings ---

void GazeServer::set_emulate_gaze_from_mouse(bool p_enable) {
    pointer_controller->set_emulate_gaze_from_mouse(p_enable);
}

bool GazeServer::get_emulate_gaze_from_mouse() const {
    return pointer_controller->get_emulate_gaze_from_mouse();
}

bool GazeServer::is_mouse_emulated() const {
    return pointer_controller->is_mouse_emulated();
}

void GazeServer::set_emulate_mouse_from_gaze(bool p_enable) {
    pointer_controller->set_emulate_mouse_from_gaze(p_enable);
}

bool GazeServer::get_emulate_mouse_from_gaze() const {
    return pointer_controller->get_emulate_mouse_from_gaze();
}

void GazeServer::set_default_clamping(bool p_clamping) {
    pointer_controller->set_default_clamping(p_clamping);
}

bool GazeServer::is_clamping_by_default() const {
    return pointer_controller->is_clamping_by_default();
}

bool GazeServer::is_physical_mouse_still() const {
    return pointer_controller->is_physical_mouse_still();
}

bool GazeServer::is_physical_mouse_active() const {
    return pointer_controller->is_physical_mouse_active();
}

void GazeServer::set_mouse_stillness_duration(float p_sec) {
    pointer_controller->set_mouse_stillness_duration(p_sec);
}

float GazeServer::get_mouse_stillness_duration() const {
    return pointer_controller->get_mouse_stillness_duration();
}

void GazeServer::set_mouse_stillness_threshold_px(float p_px) {
    pointer_controller->set_mouse_stillness_threshold_px(p_px);
}

float GazeServer::get_mouse_stillness_threshold_px() const {
    return pointer_controller->get_mouse_stillness_threshold_px();
}

Vector2 GazeServer::get_canonical_viewport_size() const {
    SceneTree *st = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
    if (st && st->get_root()) {
        Rect2 visible_rect = st->get_root()->get_visible_rect();
        if (visible_rect.size.x > 0 && visible_rect.size.y > 0) {
            return visible_rect.size;
        }
    }
    GazeDisplayServer *gds = GazeDisplayServer::get_singleton();
    if (gds) {
        Rect2i r = gds->get_window_rect_pixels();
        if (r.size.x > 0 && r.size.y > 0) {
            return Vector2(r.size.x, r.size.y);
        }
    }
    return Vector2(1152.0f, 648.0f);
}

void GazeServer::set_mouse_emulation_transition_sec(float p_sec) {
    pointer_controller->set_mouse_emulation_transition_sec(p_sec);
}

float GazeServer::get_mouse_emulation_transition_sec() const {
    return pointer_controller->get_mouse_emulation_transition_sec();
}

void GazeServer::trigger_process() {
    Input *input = Input::get_singleton();
    GazeDisplayServer *gds = GazeDisplayServer::get_singleton();

    uint64_t now_usec = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 0;
    uint64_t last_event_usec = tracking_state->get_last_event_time_usec();
    float dt = (last_event_usec > 0 && now_usec > last_event_usec)
        ? static_cast<float>(now_usec - last_event_usec) / 1000000.0f
        : 0.016667f;
    if (dt < 0.0001f) {
        dt = 0.0001f;
    }

    pointer_controller->update_arbitration(
        dt,
        pipeline_runner->is_tracking_active(),
        tracking_state->is_face_detected(),
        gds
    );

    while (Gaze::GazeFrameData *completed_data = pipeline_runner->pop_completed_result()) {
        if (!completed_data->userdata) {
            pipeline_runner->swap_active_read_data(completed_data);
            continue;
        }

        GazeFrame *gaze_frame = static_cast<GazeFrame *>(completed_data->userdata);
        PackedVector2Array lm_array;
        Rect2 face_bbox;
        PackedVector2Array face_obb;
        _populate_gaze_frame(gaze_frame, completed_data, lm_array, face_bbox, face_obb);

        const bool face_detected = completed_data->face_detected;
        const bool gaze_success = completed_data->gaze_success;
        const float left_open = completed_data->left_eye_openness;
        const float right_open = completed_data->right_eye_openness;

        GazeTrackingState::CompletedFrameSnapshot snap = _build_completed_snapshot(
            completed_data, gaze_frame, lm_array, face_bbox, face_obb
        );
        tracking_state->apply_completed_frame(snap);
        if (completed_data->has_debug_preview && !completed_data->debug_preview_rgb.empty()) {
            VisionServer *vs = VisionServer::get_singleton();
            RID preview_cam_rid = tracking_state->get_camera_vision_rid();
            if (vs && preview_cam_rid.is_valid()) {
                vs->update_preview_rgb(
                    preview_cam_rid,
                    completed_data->debug_preview_rgb.data(),
                    completed_data->debug_preview_width,
                    completed_data->debug_preview_height
                );
            }
        }
        pipeline_runner->swap_active_read_data(completed_data);

        // Unlocked signal delivery so listeners can freely query or reconfigure GazeServer without deadlocking.
        emit_signal("gaze_frame_began", gaze_frame);

        if (face_detected) {
            uint64_t face_usec = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 0;
            Ref<GazeEventFactory> factory = tracking_state->get_event_factory();
            Ref<InputEventGazeBase> event = _invoke_event_factory_gaze(factory);
            if (event.is_null()) {
                event = tracking_state->create_default_event();
            }

            pointer_controller->notify_camera_event(event, face_usec);
            if (!pointer_controller->is_mouse_emulated()) {
                tracking_state->set_most_recent_event(event);
                if (input && event.is_valid()) {
                    input->parse_input_event(event);
                }
            }

            Vector2 raw_mm = tracking_state->get_gaze_screen_mm(false);
            Ref<GazeDeviceProfile> profile = tracking_state->get_device_profile();
            uint64_t mouse_usec = Time::get_singleton() ? Time::get_singleton()->get_ticks_usec() : 0;
            dispatch_pointer_actions(pointer_controller->process_camera_gaze_for_mouse(
                mouse_usec,
                gaze_success,
                raw_mm,
                profile,
                gds,
                get_canonical_viewport_size(),
                left_open,
                right_open
            ));
        } else {
            dispatch_pointer_actions(pointer_controller->process_camera_no_face());

            Ref<GazeEventFactory> factory = tracking_state->get_event_factory();
            Ref<InputEventGazeBase> missing = _invoke_event_factory_missing(factory, InputEventGazeMissing::REASON_NO_FACE_DETECTED);
            if (missing.is_null()) {
                missing = tracking_state->create_default_missing_event(InputEventGazeMissing::REASON_NO_FACE_DETECTED);
            }
            if (!pointer_controller->is_mouse_emulated()) {
                tracking_state->set_most_recent_event(missing);
                if (input && missing.is_valid()) {
                    input->parse_input_event(missing);
                }
            }
        }

        emit_signal("gaze_frame_ready", gaze_frame);
    }

    RID cam_rid = tracking_state->get_camera_vision_rid();
    Ref<GazeDeviceProfile> active_profile = tracking_state->get_device_profile();
    bool auto_roll = true;
    float roll_hint = 0.0f;
    tracking_state->get_roll_settings(auto_roll, roll_hint);
    pipeline_runner->submit_camera_frame(cam_rid, active_profile, auto_roll, roll_hint);

    if (pointer_controller->is_mouse_emulated() && input) {
        Ref<GazeDeviceProfile> profile = tracking_state->get_device_profile();
        MouseGazeEmulation::EmulatedEventPayload payload = pointer_controller->build_emulated_event_payload(gds, profile);
        if (payload.valid) {
            Ref<GazeEventFactory> factory = tracking_state->get_event_factory();
            Ref<InputEventGazeBase> syn_event = _invoke_event_factory_gaze(factory);
            if (syn_event.is_null()) {
                Ref<InputEventGaze> def_event;
                def_event.instantiate();
                syn_event = def_event;
            }
            if (syn_event.is_valid()) {
                uint64_t frame_id = 0;
                tracking_state->commit_synthesized_event_meta(
                    payload.now_usec, payload.canvas_pos, payload.screen_pos, frame_id
                );
                syn_event->set_frame_id(frame_id);
                syn_event->set_timestamp_usec(payload.now_usec);
                syn_event->set_left_eye_openness(payload.left_openness);
                syn_event->set_right_eye_openness(payload.right_openness);

                InputEventGaze *gaze_ev = Object::cast_to<InputEventGaze>(syn_event.ptr());
                if (gaze_ev) {
                    gaze_ev->set_eye_gaze(payload.canvas_pos);
                    gaze_ev->set_head_transform(payload.head_transform);
                    gaze_ev->set_eye_transform(payload.eye_transform);

                    Vector3 nose_orig = payload.head_transform.origin;
                    Vector3 nose_fwd = -payload.head_transform.basis.get_column(2);
                    if (nose_fwd.length_squared() < 1e-4f) {
                        nose_fwd = Vector3(0.0f, 0.0f, 1.0f);
                    } else {
                        nose_fwd = nose_fwd.normalized();
                    }
                    Vector2 nose_canvas = tracking_state->project_ray_to_canvas(nose_orig, nose_fwd, nullptr);
                    if (!nose_canvas.is_finite()) {
                        nose_canvas = Vector2(NAN, NAN);
                    }
                    gaze_ev->set_nose_gaze(nose_canvas);
                }

                tracking_state->set_most_recent_event(syn_event);
                input->parse_input_event(syn_event);
            }
        }
    }
}

void GazeServer::set_verbosity(int level) {
    Gaze::set_log_verbosity(level);
}

int GazeServer::get_verbosity() const {
    return Gaze::get_log_verbosity();
}

GazeServer::CameraPermissionStatus GazeServer::get_camera_permission_status() const {
    VisionServer *vs = VisionServer::get_singleton();
    if (!vs) {
        return CAMERA_PERMISSION_UNKNOWN;
    }
    return static_cast<CameraPermissionStatus>(vs->get_camera_permission_status());
}

void GazeServer::_on_vision_camera_permission_changed(int p_status) {
    emit_signal("camera_permission_changed", p_status);
}

bool GazeServer::is_synthetic_mouse_event(const Ref<InputEvent> &p_event) {
    if (!p_event.is_valid()) {
        return false;
    }
    if (p_event->get_device() == DEVICE_ID_GAZE_SYNTHETIC) {
        return true;
    }
    if (p_event->has_meta("synthetic_gaze") && (bool)p_event->get_meta("synthetic_gaze")) {
        return true;
    }
    return false;
}

String GazeServer::get_build_info() {
    return String("godot-gaze v" GAZE_VERSION);
}

} // namespace godot

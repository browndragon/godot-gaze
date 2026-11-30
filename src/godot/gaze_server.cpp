#include "gaze_server.hpp"
#include "gaze_display_server.hpp"
#include "vision_server.hpp"
#include "register_types.hpp"
#include "log.hpp"
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>
#include <godot_cpp/variant/vector3.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/canvas_item.hpp>
#include <godot_cpp/classes/main_loop.hpp>
#include <godot_cpp/classes/input.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/input_event_mouse_button.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/resource_loader.hpp>
#include <cmath>
#include <vector>
#include <algorithm>
#include "godot_files.hpp"
#include "../core/opencv_space_conversions.hpp"
#ifndef WEB_ENABLED
#include "../native/gaze_tracking_pipeline.hpp"
#endif

#ifdef WEB_ENABLED
#include <godot_cpp/classes/java_script_bridge.hpp>
#include <godot_cpp/classes/java_script_object.hpp>
#endif

namespace godot {

// Structs definitions inside GazeServerImpl for direct singleton state management
struct GazeServerImpl {
    struct DisplayInfo {
        Ref<GazeDeviceProfile> device_profile;
        GazeDisplayServer *gds = nullptr;
    } display;

    struct CameraInfo {
        RID vision_camera_rid;
    } camera;

    struct FaceInfo {
        Transform3D relative_transform;
        bool detected = false;
        
        Gaze::GodotCameraVector3 head_pose_translation;
        Gaze::GodotCameraVector3 head_pose_rotation;
        PackedVector2Array landmarks_2d;
        Rect2 face_bbox;
        PackedVector2Array face_obb_2d;
        bool is_temporal_tracking = false;
        float roll_hint_rad = 0.0f;
        bool auto_roll_enabled = true;
    } face;

    struct EyeInfo {
        Transform3D relative_transform;
        
        Vector3 gaze_origin_cam;
        Vector3 gaze_direction_cam;
        
        Ref<Smoother> screen_smoother;
        Array smoother_state;
        
        Vector2 latest_projected_gaze;
        Vector2 latest_filtered_gaze;
        Vector2 latest_projected_gaze_mm;
        Vector2 latest_filtered_gaze_mm;

        float left_eye_openness = 1.0f;
        float right_eye_openness = 1.0f;

        Ref<Image> left_eye_crop;
        Ref<Image> right_eye_crop;
        bool crop_requested = false;
    } eye;

    Ref<GazePipelineConfig> pipeline_config;
};

using DisplayInfo = GazeServerImpl::DisplayInfo;
using CameraInfo = GazeServerImpl::CameraInfo;
using FaceInfo = GazeServerImpl::FaceInfo;
using EyeInfo = GazeServerImpl::EyeInfo;

static GazeDisplayServer *_get_gds(const GazeServerImpl *p_impl) {
    return GazeDisplayServer::get_singleton();
}

GazeServer *GazeServer::singleton = nullptr;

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
    ClassDB::bind_method(D_METHOD("get_head_pose_origin_mm"), &GazeServer::get_head_pose_origin_mm);
    ClassDB::bind_method(D_METHOD("get_head_pose_euler_deg"), &GazeServer::get_head_pose_euler_deg);
    ClassDB::bind_method(D_METHOD("set_face_pose", "translation", "rotation", "detected"), &GazeServer::set_face_pose);
    ClassDB::bind_method(D_METHOD("set_face_transform", "transform", "rotation", "detected"), &GazeServer::set_face_transform);
    ClassDB::bind_method(D_METHOD("get_face_landmarks_2d"), &GazeServer::get_face_landmarks_2d);
    ClassDB::bind_method(D_METHOD("get_face_landmarks"), &GazeServer::get_face_landmarks);
    ClassDB::bind_method(D_METHOD("get_debug_landmarks"), &GazeServer::get_debug_landmarks);
    ClassDB::bind_method(D_METHOD("set_face_landmarks_2d", "landmarks"), &GazeServer::set_face_landmarks_2d);
    ClassDB::bind_method(D_METHOD("get_face_bbox"), &GazeServer::get_face_bbox);
    ClassDB::bind_method(D_METHOD("set_face_bbox", "bbox"), &GazeServer::set_face_bbox);
    ClassDB::bind_method(D_METHOD("get_face_obb_2d"), &GazeServer::get_face_obb_2d);
    ClassDB::bind_method(D_METHOD("set_face_obb_2d", "obb"), &GazeServer::set_face_obb_2d);
    ClassDB::bind_method(D_METHOD("is_temporal_tracking"), &GazeServer::is_temporal_tracking);
    ClassDB::bind_method(D_METHOD("set_is_temporal_tracking", "temporal"), &GazeServer::set_is_temporal_tracking);
    ClassDB::bind_method(D_METHOD("get_face_model_points"), &GazeServer::get_face_model_points);
    ClassDB::bind_method(D_METHOD("set_roll_hint", "roll_hint_rad"), &GazeServer::set_roll_hint);
    ClassDB::bind_method(D_METHOD("get_roll_hint"), &GazeServer::get_roll_hint);
    ClassDB::bind_method(D_METHOD("set_auto_roll_enabled", "enabled"), &GazeServer::set_auto_roll_enabled);
    ClassDB::bind_method(D_METHOD("is_auto_roll_enabled"), &GazeServer::is_auto_roll_enabled);

    // Eye & Gaze Tracking
    ClassDB::bind_method(D_METHOD("is_gaze_detected"), &GazeServer::is_gaze_detected);
    ClassDB::bind_method(D_METHOD("get_gaze_origin"), &GazeServer::get_gaze_origin);
    ClassDB::bind_method(D_METHOD("get_gaze_direction"), &GazeServer::get_gaze_direction);
    ClassDB::bind_method(D_METHOD("set_gaze", "origin_cam", "direction_cam"), &GazeServer::set_gaze);
    ClassDB::bind_method(D_METHOD("get_gaze_screen_px", "smoothed"), &GazeServer::get_gaze_screen_px, DEFVAL(true));
    ClassDB::bind_method(D_METHOD("get_gaze_screen_mm", "smoothed"), &GazeServer::get_gaze_screen_mm, DEFVAL(true));
    ClassDB::bind_method(D_METHOD("get_gaze_screen", "smoothed"), &GazeServer::get_gaze_screen, DEFVAL(true));
    ClassDB::bind_method(D_METHOD("get_projected_gaze", "smoothed"), &GazeServer::get_projected_gaze, DEFVAL(false));
    ClassDB::bind_method(D_METHOD("get_projected_gaze_mm", "smoothed"), &GazeServer::get_projected_gaze_mm, DEFVAL(false));
    ClassDB::bind_method(D_METHOD("get_left_eye_openness"), &GazeServer::get_left_eye_openness);
    ClassDB::bind_method(D_METHOD("get_right_eye_openness"), &GazeServer::get_right_eye_openness);
    ClassDB::bind_method(D_METHOD("set_eye_openness", "left", "right"), &GazeServer::set_eye_openness);
    ClassDB::bind_method(D_METHOD("set_smoother", "smoother"), &GazeServer::set_smoother);
    ClassDB::bind_method(D_METHOD("get_smoother"), &GazeServer::get_smoother);
    ClassDB::bind_method(D_METHOD("set_crop_requested", "requested"), &GazeServer::set_crop_requested);
    ClassDB::bind_method(D_METHOD("is_crop_requested"), &GazeServer::is_crop_requested);
    ClassDB::bind_method(D_METHOD("get_eye_crops"), &GazeServer::get_eye_crops);
    ClassDB::bind_method(D_METHOD("set_eye_crops", "left_crop", "right_crop"), &GazeServer::set_eye_crops);
    ClassDB::bind_method(D_METHOD("get_camera_texture"), &GazeServer::get_camera_texture);
    ClassDB::bind_method(D_METHOD("set_camera_preview_requested", "requested"), &GazeServer::set_camera_preview_requested);
    ClassDB::bind_method(D_METHOD("camera_set_preview_requested", "requested"), &GazeServer::set_camera_preview_requested);
    ClassDB::bind_method(D_METHOD("is_camera_preview_requested"), &GazeServer::is_camera_preview_requested);
    ClassDB::bind_method(D_METHOD("emit_camera_frame_ready", "vision_camera_rid"), &GazeServer::emit_camera_frame_ready);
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

    ClassDB::bind_method(D_METHOD("set_mouse_emulation_dwell_sec", "sec"), &GazeServer::set_mouse_emulation_dwell_sec);
    ClassDB::bind_method(D_METHOD("get_mouse_emulation_dwell_sec"), &GazeServer::get_mouse_emulation_dwell_sec);

    ClassDB::bind_method(D_METHOD("set_mouse_emulation_transition_sec", "sec"), &GazeServer::set_mouse_emulation_transition_sec);
    ClassDB::bind_method(D_METHOD("get_mouse_emulation_transition_sec"), &GazeServer::get_mouse_emulation_transition_sec);

    ClassDB::bind_method(D_METHOD("set_verbosity", "level"), &GazeServer::set_verbosity);
    ClassDB::bind_method(D_METHOD("get_verbosity"), &GazeServer::get_verbosity);

    ClassDB::bind_static_method("GazeServer", D_METHOD("get_build_info"), &GazeServer::get_build_info);
    ClassDB::bind_static_method("GazeServer", D_METHOD("get_build_timestamp"), &GazeServer::get_build_timestamp);
    ClassDB::bind_static_method("GazeServer", D_METHOD("is_synthetic_mouse_event", "event"), &GazeServer::is_synthetic_mouse_event);
    BIND_CONSTANT(DEVICE_ID_GAZE_SYNTHETIC);

    ADD_SIGNAL(MethodInfo("gaze_data_ready", PropertyInfo(Variant::RID, "vision_camera_rid")));
    ADD_SIGNAL(MethodInfo("gaze_frame_began", PropertyInfo(Variant::OBJECT, "gaze_frame", PROPERTY_HINT_RESOURCE_TYPE, "GazeFrame")));
    ADD_SIGNAL(MethodInfo("gaze_frame_ready", PropertyInfo(Variant::OBJECT, "gaze_frame", PROPERTY_HINT_RESOURCE_TYPE, "GazeFrame")));
}

GazeServer::GazeServer() {
    singleton = this;
    impl = std::make_unique<GazeServerImpl>();
#ifndef WEB_ENABLED
    pipeline = std::make_unique<Gaze::GazeTrackingPipeline>();
#endif

    impl->display.device_profile = GazeDeviceProfile::create_system_guess();

    VisionServer *vs = VisionServer::get_singleton();
    if (vs) {
        RID default_vision_cam = vs->camera_create();
        impl->camera.vision_camera_rid = default_vision_cam;
    }

    double sm_min_cutoff = 0.1;
    double sm_beta = 0.005;
    double sm_d_cutoff = 1.0;

    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps) {
        if (ps->has_setting("gaze/config/pitch_t_gain")) active_config.pitch_t_gain = ps->get_setting("gaze/config/pitch_t_gain");
        if (ps->has_setting("gaze/config/yaw_t_gain")) active_config.yaw_t_gain = ps->get_setting("gaze/config/yaw_t_gain");
        if (ps->has_setting("gaze/config/nose_y")) active_config.nose_y = ps->get_setting("gaze/config/nose_y");
        if (ps->has_setting("gaze/config/nose_z")) active_config.nose_z = ps->get_setting("gaze/config/nose_z");
        if (ps->has_setting("gaze/config/ipd_mm")) active_config.ipd_mm = ps->get_setting("gaze/config/ipd_mm");
        if (ps->has_setting("gaze/config/debug_image_throttle_interval")) active_config.debug_image_throttle_interval = ps->get_setting("gaze/config/debug_image_throttle_interval");
        if (ps->has_setting("gaze/config/desired_camera_width")) active_config.desired_camera_width = ps->get_setting("gaze/config/desired_camera_width");
        if (ps->has_setting("gaze/config/desired_camera_height")) active_config.desired_camera_height = ps->get_setting("gaze/config/desired_camera_height");

        if (ps->has_setting("gaze/pointing/emulate_gaze_from_mouse")) {
            emulate_gaze_from_mouse = ps->get_setting("gaze/pointing/emulate_gaze_from_mouse");
        }
        if (ps->has_setting("gaze/pointing/emulate_mouse_from_gaze")) {
            emulate_mouse_from_gaze = ps->get_setting("gaze/pointing/emulate_mouse_from_gaze");
        }
        if (ps->has_setting("gaze/pointing/default_clamping")) {
            default_clamping = ps->get_setting("gaze/pointing/default_clamping");
        }
        if (ps->has_setting("gaze/pointing/smoother_min_cutoff")) {
            sm_min_cutoff = ps->get_setting("gaze/pointing/smoother_min_cutoff");
        }
        if (ps->has_setting("gaze/pointing/smoother_beta")) {
            sm_beta = ps->get_setting("gaze/pointing/smoother_beta");
        }
        if (ps->has_setting("gaze/pointing/smoother_d_cutoff")) {
            sm_d_cutoff = ps->get_setting("gaze/pointing/smoother_d_cutoff");
        }
        if (ps->has_setting("gaze/pointing/mouse_stillness_duration_sec")) {
            mouse_emulation.set_stillness_duration(ps->get_setting("gaze/pointing/mouse_stillness_duration_sec"));
        } else if (ps->has_setting("gaze/pointing/mouse_emulation_dwell_sec")) {
            mouse_emulation.set_stillness_duration(ps->get_setting("gaze/pointing/mouse_emulation_dwell_sec"));
        }
        if (ps->has_setting("gaze/pointing/mouse_stillness_threshold_px")) {
            mouse_emulation.set_stillness_threshold(ps->get_setting("gaze/pointing/mouse_stillness_threshold_px"));
        }
        if (ps->has_setting("gaze/pointing/mouse_emulation_transition_sec")) {
            mouse_emulation.set_transition_duration(ps->get_setting("gaze/pointing/mouse_emulation_transition_sec"));
        }

    }

    load_device_profile_from_settings();

    Ref<OneEuroSmoother> sm;
    sm.instantiate();
    sm->set_min_cutoff(sm_min_cutoff);
    sm->set_beta(sm_beta);
    sm->set_d_cutoff(sm_d_cutoff);
    impl->eye.screen_smoother = sm;
    impl->eye.smoother_state = sm->_smoother_init();

    // Dedicated independent 1€ filter exclusively for mouse emulation in physical mm (immune to GazeServer.set_smoother(null)).
    // beta_mm = 0.025 s/mm matches 0.005 s/px at a 0.20 mm/px desktop reference display while remaining DPI-invariant.
    mouse_filter_x = std::make_unique<OneEuroFilter>(60.0, 0.1, 0.025, 1.0);
    mouse_filter_y = std::make_unique<OneEuroFilter>(60.0, 0.1, 0.025, 1.0);

    if (event_factory.is_null()) {
        Ref<GazeServerEventFactory> def_factory;
        def_factory.instantiate();
        event_factory = def_factory;
    }

#ifndef WEB_ENABLED
    if (pipeline) {
        for (size_t i = 0; i < pipeline->frame_pool.size; ++i) {
            Gaze::GazeFrameData* data = pipeline->frame_pool.get_frame(i);
            if (data) {
                GazeFrame* wrapper = memnew(GazeFrame);
                data->userdata = wrapper;
            }
        }
    }
#endif
}

GazeServer::~GazeServer() {
    Gaze::log_info(2, "GazeServer_Destructor_Began");
    {
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        active_trackers = 0;
    }
    stop_processing();

#ifndef WEB_ENABLED
    Gaze::log_info(2, "GazeServer_Destructor_PipelineReset_Began");
    if (pipeline) {
        for (size_t i = 0; i < pipeline->frame_pool.size; ++i) {
            Gaze::GazeFrameData* data = pipeline->frame_pool.get_frame(i);
            if (data && data->userdata) {
                GazeFrame* wrapper = static_cast<GazeFrame*>(data->userdata);
                memdelete(wrapper);
                data->userdata = nullptr;
            }
        }
        pipeline.reset();
    }
    Gaze::log_info(2, "GazeServer_Destructor_PipelineReset_Finished");
#endif

    singleton = nullptr;
    Gaze::log_info(2, "GazeServer_Destructor_Finished");
}

void GazeServer::ensure_process_connected() {
    SceneTree *st = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
    if (st && !st->is_connected("process_frame", Callable(this, "trigger_process"))) {
        st->connect("process_frame", Callable(this, "trigger_process"));
    }
}

bool GazeServer::start_processing() {
    Gaze::log_info(2, "GazeServer_StartProcessing_Began");
    std::lock_guard<std::recursive_mutex> lock(state_mutex);

#ifndef WEB_ENABLED
    if (!pipeline) {
        Gaze::log_error("GazeServer_StartProcessing_PipelineNull");
        return false;
    }
    if (!pipeline->is_initialized()) {
        ProjectSettings *ps = ProjectSettings::get_singleton();
        if (!ps) {
            Gaze::log_error("GazeServer_StartProcessing_NoProjectSettings");
            return false;
        }

        auto load_required_model = [&](const char *setting_key, const char *default_prefix, const char *label) -> std::vector<uint8_t> {
            String prefix = ps->has_setting(setting_key) ? (String)ps->get_setting(setting_key) : String(default_prefix);
            String resolved = resolve_model_path(prefix);
            if (resolved.is_empty()) {
                Gaze::log_error("GazeServer_StartProcessing_MissingModel", "model", label, "setting", setting_key);
                return {};
            }
            return load_file_buffer(resolved);
        };

        std::vector<uint8_t> face_detector_buffer = load_required_model("gaze/models/face_detector_prefix", "face_detection_yunet_2023mar", "face_detector");
        std::vector<uint8_t> eye_openness_buffer = load_required_model("gaze/models/eye_openness_prefix", "open_closed_eye", "eye_openness");
        std::vector<uint8_t> gaze_buffer = load_required_model("gaze/models/gaze_prefix", "gaze-estimation-adas-0002", "gaze");
        std::vector<uint8_t> landmarks_buffer = load_required_model("gaze/models/landmarks_prefix", "facial-landmarks-35-adas-0002", "landmarks");

        if (face_detector_buffer.empty() || eye_openness_buffer.empty() || gaze_buffer.empty() || landmarks_buffer.empty()) {
            Gaze::log_error("GazeServer_StartProcessing_MissingModelBuffer",
                "face_ok", !face_detector_buffer.empty(),
                "eye_ok", !eye_openness_buffer.empty(),
                "gaze_ok", !gaze_buffer.empty(),
                "landmarks_ok", !landmarks_buffer.empty());
            return false;
        }

        bool init_ok = pipeline->initialize(face_detector_buffer, gaze_buffer, eye_openness_buffer, landmarks_buffer);
        if (!init_ok) {
            Gaze::log_error("GazeServer_StartProcessing_FailedModelInit");
            return false;
        }
    }
    pipeline->set_config(active_config);
    pipeline->start();
#endif

    VisionServer *vs = VisionServer::get_singleton();
    if (vs && impl->camera.vision_camera_rid.is_valid()) {
        if (!vs->camera_start(impl->camera.vision_camera_rid)) {
            Gaze::log_error("GazeServer_StartProcessing_CameraStartFailed");
#ifndef WEB_ENABLED
            if (pipeline) {
                pipeline->stop();
            }
#endif
            return false;
        }
    }

    ensure_process_connected();
    Gaze::log_info(2, "GazeServer_StartProcessing_Finished");
    return true;
}

void GazeServer::stop_processing() {
    Gaze::log_info(2, "GazeServer_StopProcessing_Began", "active_trackers", active_trackers);
    std::lock_guard<std::recursive_mutex> lock(state_mutex);

#ifndef WEB_ENABLED
    if (pipeline) {
        Gaze::log_info(2, "GazeServer_StopProcessing_PipelineStop_Began");
        pipeline->stop();
        Gaze::log_info(2, "GazeServer_StopProcessing_PipelineStop_Finished");
    }
#endif

    VisionServer *vs = VisionServer::get_singleton();
    if (vs && impl->camera.vision_camera_rid.is_valid()) {
        vs->camera_stop(impl->camera.vision_camera_rid);
    }

    SceneTree *st = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
    if (st && st->is_connected("process_frame", Callable(this, "trigger_process"))) {
        st->disconnect("process_frame", Callable(this, "trigger_process"));
    }

    last_camera_face_detected_usec = 0;
    last_emulated_mouse_time_usec = 0;
    Gaze::BlinkStateMachine::Action stop_act = Gaze::BlinkStateMachine::ACTION_NONE;
    blink_state_machine.reset(stop_act);
    if (stop_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
        GazeDisplayServer *gds = _get_gds(impl.get());
        if (gds) {
            gds->parse_mouse_button(MouseButton::MOUSE_BUTTON_LEFT, false, last_emulated_mouse_pos);
        }
    }
    Gaze::log_info(2, "GazeServer_StopProcessing_Finished");
}

bool GazeServer::start_tracking() {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    if (active_trackers == 0) {
        if (!start_processing()) {
            return false;
        }
        active_trackers = 1;
        return true;
    }

    active_trackers++;
    VisionServer *vs = VisionServer::get_singleton();
    if (vs && impl->camera.vision_camera_rid.is_valid() && !vs->camera_is_active(impl->camera.vision_camera_rid)) {
        vs->camera_start(impl->camera.vision_camera_rid);
    }
    ensure_process_connected();
    return false;
}

void GazeServer::stop_tracking(bool p_immediate) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    if (active_trackers > 0) {
        active_trackers--;
    }
    if (active_trackers == 0) {
        if (p_immediate) {
            stop_processing();
        } else {
            Callable(this, "_deferred_stop_check").call_deferred();
        }
    }
}

void GazeServer::_deferred_stop_check() {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    if (active_trackers == 0) {
        stop_processing();
    }
}

bool GazeServer::is_tracking_active() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return (active_trackers > 0);
}

Ref<InputEventGazeBase> GazeServer::get_most_recent_event() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return most_recent_event;
}

void GazeServer::reset() {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
#ifndef WEB_ENABLED
    if (pipeline) {
        pipeline->clear_work_queue();
    }
#endif
    if (mouse_filter_x) mouse_filter_x->reset();
    if (mouse_filter_y) mouse_filter_y->reset();
    mouse_filter_recenter_needed = true;
    mouse_emulation.reset();
    Gaze::BlinkStateMachine::Action reset_act = Gaze::BlinkStateMachine::ACTION_NONE;
    blink_state_machine.reset(reset_act);
    if (reset_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
        GazeDisplayServer *gds = _get_gds(impl.get());
        if (gds) {
            gds->parse_mouse_button(MouseButton::MOUSE_BUTTON_LEFT, false, last_emulated_mouse_pos);
        }
    }
    last_emulated_mouse_pos = Vector2(0, 0);
    last_emulated_mouse_time_usec = 0;
    impl->face = FaceInfo();
    impl->eye.gaze_origin_cam = Vector3();
    impl->eye.gaze_direction_cam = Vector3();
    if (impl->eye.screen_smoother.is_valid()) {
        impl->eye.smoother_state = impl->eye.screen_smoother->_smoother_init();
    } else {
        impl->eye.smoother_state.clear();
    }
    impl->eye.latest_projected_gaze = Vector2(NAN, NAN);
    impl->eye.latest_filtered_gaze = Vector2(NAN, NAN);
    impl->eye.latest_projected_gaze_mm = Vector2(NAN, NAN);
    impl->eye.latest_filtered_gaze_mm = Vector2(NAN, NAN);
    impl->eye.left_eye_openness = 1.0f;
    impl->eye.right_eye_openness = 1.0f;
    impl->eye.left_eye_crop.unref();
    impl->eye.right_eye_crop.unref();
}

int GazeServer::get_active_tracker_count() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return active_trackers;
}

// --- Hardware Profile & Setup ---

void GazeServer::set_device_profile(const Ref<GazeDeviceProfile>& p_profile) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->display.device_profile = p_profile;
}

Ref<GazeDeviceProfile> GazeServer::get_device_profile() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->display.device_profile;
}

bool GazeServer::load_device_profile_from_settings() {
    String path = "user://calibrations/device_profile.tres";
    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps && ps->has_setting("gaze/calibration/device_profile_path")) {
        String setting_path = ps->get_setting("gaze/calibration/device_profile_path");
        if (!setting_path.is_empty()) {
            path = setting_path;
        }
    }

    if (!FileAccess::file_exists(path)) {
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        if (impl->display.device_profile.is_null()) {
            impl->display.device_profile = GazeDeviceProfile::create_system_guess();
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
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        if (impl->display.device_profile.is_null()) {
            impl->display.device_profile = GazeDeviceProfile::create_system_guess();
        }
        return false;
    }

    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->display.device_profile = loaded;
    return true;
}

void GazeServer::set_camera_vision_rid(RID p_vision_camera) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->camera.vision_camera_rid = p_vision_camera;
}

RID GazeServer::get_camera_vision_rid() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->camera.vision_camera_rid;
}

void GazeServer::set_pipeline_config(const Ref<GazePipelineConfig>& p_config) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->pipeline_config = p_config;
    if (p_config.is_valid()) {
        active_config = p_config->get_config();
#ifndef WEB_ENABLED
        if (pipeline) {
            pipeline->set_config(active_config);
        }
#endif
    }
}

Ref<GazePipelineConfig> GazeServer::get_pipeline_config() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->pipeline_config;
}

// --- Face & Head Pose Tracking ---

bool GazeServer::is_face_detected() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->face.detected;
}

Transform3D GazeServer::get_head_transform() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->face.relative_transform;
}

Vector3 GazeServer::get_head_position() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return Vector3(impl->face.head_pose_translation.x, impl->face.head_pose_translation.y, impl->face.head_pose_translation.z);
}

Vector3 GazeServer::get_head_rotation() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return Vector3(impl->face.head_pose_rotation.x, impl->face.head_pose_rotation.y, impl->face.head_pose_rotation.z);
}

Vector3 GazeServer::get_head_pose_origin_mm() const {
    return get_head_position();
}

Vector3 GazeServer::get_head_pose_euler_deg() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return Vector3(Math::rad_to_deg(impl->face.head_pose_rotation.x), Math::rad_to_deg(impl->face.head_pose_rotation.y), Math::rad_to_deg(impl->face.head_pose_rotation.z));
}

void GazeServer::set_face_pose(Vector3 p_translation, Vector3 p_rotation, bool p_detected) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.detected = p_detected;
    impl->face.head_pose_translation = Gaze::GodotCameraVector3(p_translation.x, p_translation.y, p_translation.z);
    impl->face.head_pose_rotation = Gaze::GodotCameraVector3(p_rotation.x, p_rotation.y, p_rotation.z);
    if (p_detected) {
        Basis b = Basis::from_euler(p_rotation);
        impl->face.relative_transform = Transform3D(b, p_translation);
    } else {
        impl->face.relative_transform = Transform3D();
        impl->face.face_bbox = Rect2();
        impl->face.face_obb_2d = PackedVector2Array();
        impl->face.is_temporal_tracking = false;
    }
}

void GazeServer::set_face_transform(const Transform3D &p_transform, const Vector3 &p_rotation, bool p_detected) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.detected = p_detected;
    impl->face.head_pose_translation = Gaze::GodotCameraVector3(p_transform.origin.x, p_transform.origin.y, p_transform.origin.z);
    impl->face.head_pose_rotation = Gaze::GodotCameraVector3(p_rotation.x, p_rotation.y, p_rotation.z);
    impl->face.relative_transform = p_detected ? p_transform : Transform3D();
    if (!p_detected) {
        impl->face.face_bbox = Rect2();
        impl->face.face_obb_2d = PackedVector2Array();
        impl->face.is_temporal_tracking = false;
    }
}

PackedVector2Array GazeServer::get_face_landmarks_2d() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->face.landmarks_2d;
}

PackedVector2Array GazeServer::get_face_landmarks() const {
    return get_face_landmarks_2d();
}

PackedVector2Array GazeServer::get_debug_landmarks() const {
    return get_face_landmarks_2d();
}

void GazeServer::set_face_landmarks_2d(const PackedVector2Array &p_landmarks) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.landmarks_2d = p_landmarks;
}

Rect2 GazeServer::get_face_bbox() const {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    return impl->face.face_bbox;
}

void GazeServer::set_face_bbox(const Rect2 &p_bbox) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.face_bbox = p_bbox;
}

PackedVector2Array GazeServer::get_face_obb_2d() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->face.face_obb_2d;
}

void GazeServer::set_face_obb_2d(const PackedVector2Array &p_obb) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.face_obb_2d = p_obb;
}

bool GazeServer::is_temporal_tracking() const {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    return impl->face.is_temporal_tracking;
}

void GazeServer::set_is_temporal_tracking(bool p_temporal) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.is_temporal_tracking = p_temporal;
}

PackedVector3Array GazeServer::get_face_model_points() const {
    PackedVector3Array arr;
    const auto& points = Gaze::FaceModelGeometry::get_canonical_35pt_model_points();
    arr.resize(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        arr[i] = Vector3(points[i].x, points[i].y, points[i].z);
    }
    return arr;
}

void GazeServer::set_roll_hint(float p_roll_hint_rad) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.roll_hint_rad = p_roll_hint_rad;
    impl->face.auto_roll_enabled = false;
}

float GazeServer::get_roll_hint() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->face.roll_hint_rad;
}

void GazeServer::set_auto_roll_enabled(bool p_enabled) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->face.auto_roll_enabled = p_enabled;
}

bool GazeServer::is_auto_roll_enabled() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->face.auto_roll_enabled;
}

// --- Eye & Gaze Tracking ---

bool GazeServer::is_gaze_detected() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->face.detected && (impl->eye.gaze_direction_cam.length_squared() > 0.001f);
}

Vector3 GazeServer::get_gaze_origin() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->eye.gaze_origin_cam;
}

Vector3 GazeServer::get_gaze_direction() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->eye.gaze_direction_cam;
}

static Vector2 _calc_projected_window_px(const GazeServerImpl *p_impl, const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) {
    Ref<GazeDeviceProfile> profile = p_impl->display.device_profile;
    if (profile.is_null()) {
        return Vector2(NAN, NAN);
    }
    Vector2 screen_px = profile->project_gaze_screen_px(p_origin_cam, p_direction_cam);
    if (!screen_px.is_finite()) {
        return Vector2(NAN, NAN);
    }

    GazeDisplayServer *gds = _get_gds(p_impl);
    Vector2 win_pos = gds ? Vector2(gds->get_window_rect_pixels().position) : Vector2(0.0, 0.0);
    return screen_px - win_pos;
}

static Vector2 _window_px_to_screen_center_mm(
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

static Vector2 _screen_center_mm_to_window_px(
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

void GazeServer::set_gaze(Vector3 p_origin_cam, Vector3 p_direction_cam) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->eye.gaze_origin_cam = p_origin_cam;
    impl->eye.gaze_direction_cam = p_direction_cam;

    Vector2 px = _calc_projected_window_px(impl.get(), p_origin_cam, p_direction_cam);
    if (px.is_finite()) {
        impl->eye.latest_projected_gaze = px;

        Ref<GazeDeviceProfile> profile = impl->display.device_profile;
        GazeDisplayServer *gds = _get_gds(impl.get());
        Vector2 win_pos = gds ? Vector2(gds->get_window_rect_pixels().position) : Vector2(0.0, 0.0);
        Vector2 pitch = profile.is_valid() ? profile->get_pixel_pitch_mm() : Vector2(0.25f, 0.25f);
        Vector2 phys_sz = profile.is_valid() ? profile->get_physical_size_mm() : Vector2(1920 * 0.25, 1080 * 0.25);

        Vector2 pos_mm_center = _window_px_to_screen_center_mm(px, win_pos, pitch, phys_sz);
        impl->eye.latest_projected_gaze_mm = pos_mm_center;

        if (impl->eye.screen_smoother.is_valid()) {
            if (impl->eye.smoother_state.is_empty()) {
                impl->eye.smoother_state = impl->eye.screen_smoother->_smoother_init();
            }
            auto now = std::chrono::steady_clock::now();
            double tstamp = std::chrono::duration<double>(now.time_since_epoch()).count();
            Vector2 filtered_px = impl->eye.screen_smoother->_smoother_next(impl->eye.smoother_state, tstamp, px);
            impl->eye.latest_filtered_gaze = filtered_px;
            impl->eye.latest_filtered_gaze_mm = _window_px_to_screen_center_mm(filtered_px, win_pos, pitch, phys_sz);
        } else {
            impl->eye.latest_filtered_gaze = px;
            impl->eye.latest_filtered_gaze_mm = pos_mm_center;
        }
    } else {
        impl->eye.latest_projected_gaze = Vector2(NAN, NAN);
        impl->eye.latest_filtered_gaze = Vector2(NAN, NAN);
        impl->eye.latest_projected_gaze_mm = Vector2(NAN, NAN);
        impl->eye.latest_filtered_gaze_mm = Vector2(NAN, NAN);
    }
}

Vector2 GazeServer::get_gaze_screen_px(bool p_smoothed) const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return p_smoothed ? impl->eye.latest_filtered_gaze : impl->eye.latest_projected_gaze;
}

Vector2 GazeServer::get_gaze_screen_mm(bool p_smoothed) const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return p_smoothed ? impl->eye.latest_filtered_gaze_mm : impl->eye.latest_projected_gaze_mm;
}

Vector2 GazeServer::get_gaze_screen(bool p_smoothed) const {
    return get_gaze_screen_px(p_smoothed);
}

Vector2 GazeServer::get_projected_gaze(bool p_smoothed) const {
    return get_gaze_screen_px(p_smoothed);
}

Vector2 GazeServer::get_projected_gaze_mm(bool p_smoothed) const {
    return get_gaze_screen_mm(p_smoothed);
}


float GazeServer::get_left_eye_openness() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->eye.left_eye_openness;
}

float GazeServer::get_right_eye_openness() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->eye.right_eye_openness;
}

void GazeServer::set_eye_openness(float p_left, float p_right) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->eye.left_eye_openness = p_left;
    impl->eye.right_eye_openness = p_right;
}

void GazeServer::set_smoother(const Ref<Smoother>& p_smoother) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->eye.screen_smoother = p_smoother;
    if (impl->eye.screen_smoother.is_valid()) {
        impl->eye.smoother_state = impl->eye.screen_smoother->_smoother_init();
    } else {
        impl->eye.smoother_state.clear();
    }
}

Ref<Smoother> GazeServer::get_smoother() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->eye.screen_smoother;
}

void GazeServer::set_crop_requested(bool p_requested) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->eye.crop_requested = p_requested;
}

bool GazeServer::is_crop_requested() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return impl->eye.crop_requested;
}

Array GazeServer::get_eye_crops() {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    Array crops;
    crops.push_back(impl->eye.left_eye_crop);
    crops.push_back(impl->eye.right_eye_crop);
    return crops;
}

void GazeServer::set_eye_crops(const Ref<Image>& p_left_crop, const Ref<Image>& p_right_crop) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    impl->eye.left_eye_crop = p_left_crop;
    impl->eye.right_eye_crop = p_right_crop;
}

Ref<Texture2D> GazeServer::get_camera_texture() {
    VisionServer* vs = VisionServer::get_singleton();
    if (!vs || !impl->camera.vision_camera_rid.is_valid()) return Ref<Texture2D>();
    return vs->get_camera_current_texture(impl->camera.vision_camera_rid);
}

void GazeServer::set_camera_preview_requested(bool p_requested) {
    VisionServer* vs = VisionServer::get_singleton();
    if (vs && impl->camera.vision_camera_rid.is_valid()) {
        vs->camera_set_preview_requested(impl->camera.vision_camera_rid, p_requested);
    }
    set_crop_requested(p_requested);
}

bool GazeServer::is_camera_preview_requested() const {
    VisionServer* vs = VisionServer::get_singleton();
    if (!vs || !impl->camera.vision_camera_rid.is_valid()) return false;
    return vs->camera_is_preview_requested(impl->camera.vision_camera_rid);
}

void GazeServer::emit_camera_frame_ready(RID p_vision_camera) {
    emit_signal("gaze_data_ready", p_vision_camera);
}

Dictionary GazeServer::get_pipeline_stage_timings() const {
    Dictionary d;
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));

    double readback_ms = 0.0;
    VisionServer *vs = VisionServer::get_singleton();
    if (vs && impl->camera.vision_camera_rid.is_valid()) {
        readback_ms = vs->camera_get_last_readback_ms(impl->camera.vision_camera_rid);
    }
    d["capture_gpu_readback_ms"] = readback_ms;

    if (active_read_data) {
        d["roll_prewarp_ms"] = active_read_data->timings.roll_prewarp_ms;
        d["face_yunet_ms"] = active_read_data->timings.face_yunet_ms;
        d["landmark_adas_ms"] = active_read_data->timings.landmark_adas_ms;
        d["pnp_solve_ms"] = active_read_data->timings.pnp_solve_ms;
        d["eye_crop_warp_ms"] = active_read_data->timings.eye_crop_warp_ms;
        d["eye_state_ms"] = active_read_data->timings.eye_state_ms;
        d["gaze_direction_ms"] = active_read_data->timings.gaze_direction_ms;
        d["unroll_ms"] = active_read_data->timings.unroll_ms;
        d["total_pipeline_ms"] = active_read_data->timings.total_pipeline_ms;
        double fps = active_read_data->timings.total_pipeline_ms > 0.001 ? (1000.0 / active_read_data->timings.total_pipeline_ms) : 0.0;
        d["pipeline_fps"] = fps;
    } else {
        d["roll_prewarp_ms"] = 0.0;
        d["face_yunet_ms"] = 0.0;
        d["landmark_adas_ms"] = 0.0;
        d["pnp_solve_ms"] = 0.0;
        d["eye_crop_warp_ms"] = 0.0;
        d["eye_state_ms"] = 0.0;
        d["gaze_direction_ms"] = 0.0;
        d["unroll_ms"] = 0.0;
        d["total_pipeline_ms"] = 0.0;
        d["pipeline_fps"] = 0.0;
    }
    return d;
}

// --- Ray Projection Math ---

Vector3 GazeServer::project_ray_to_camera_plane(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const {
    Gaze::GodotCameraVector3 origin(p_origin_cam.x, p_origin_cam.y, p_origin_cam.z);
    Gaze::GodotCameraVector3 direction(p_direction_cam.x, p_direction_cam.y, p_direction_cam.z);
    Gaze::GodotCameraVector3 pt = Gaze::project_ray_to_camera_plane(origin, direction);
    if (!pt.is_finite()) {
        return Vector3(NAN, NAN, NAN);
    }
    return Vector3(pt.x, pt.y, pt.z);
}

Vector2 GazeServer::project_ray_to_canvas(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam, const CanvasItem *p_local_to) const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    Vector2 win_pos = _calc_projected_window_px(impl.get(), p_origin_cam, p_direction_cam);
    if (!win_pos.is_finite()) {
        return Vector2(NAN, NAN);
    }
    GazeDisplayServer *gds = _get_gds(impl.get());
    if (gds) {
        return gds->window_px_to_canvas(win_pos, p_local_to);
    }
    return win_pos;
}

Vector2 GazeServer::project_ray_to_viewport(const Vector3 &p_origin_cam, const Vector3 &p_direction_cam) const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return _calc_projected_window_px(impl.get(), p_origin_cam, p_direction_cam);
}

// --- Event Factory ---

void GazeServer::set_event_factory(const Ref<GazeEventFactory>& p_factory) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    if (p_factory.is_valid()) {
        event_factory = p_factory;
    } else {
        Ref<GazeServerEventFactory> def_factory;
        def_factory.instantiate();
        event_factory = def_factory;
    }
}

void GazeServer::initialize_scene_resources() {
    _ensure_event_factory_loaded();
}

void GazeServer::_ensure_event_factory_loaded() {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    if (event_factory.is_valid() && Object::cast_to<GazeServerEventFactory>(event_factory.ptr()) == nullptr) {
        return;
    }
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
                        event_factory = fact;
                        return;
                    }
                }
            }
        }
    }
    if (event_factory.is_null()) {
        Ref<GazeServerEventFactory> def_factory;
        def_factory.instantiate();
        event_factory = def_factory;
    }
}

Ref<GazeEventFactory> GazeServer::get_event_factory() {
    _ensure_event_factory_loaded();
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    return event_factory;
}

Ref<InputEventGaze> GazeServer::create_default_event() {
    _ensure_event_factory_loaded();
    Ref<InputEventGaze> event;
    event.instantiate();
    event->set_frame_id(++current_frame_id);
    event->set_timestamp_usec(Time::get_singleton()->get_ticks_usec());

    if (active_read_data) {
        event->set_left_eye_openness(active_read_data->left_eye_openness);
        event->set_right_eye_openness(active_read_data->right_eye_openness);
    } else {
        event->set_left_eye_openness(get_left_eye_openness());
        event->set_right_eye_openness(get_right_eye_openness());
    }

    Vector2 local_pos = get_gaze_screen_px(true);
    GazeDisplayServer *gds = _get_gds(impl.get());
    Vector2 win_pos = gds ? Vector2(gds->get_window_rect_pixels().position) : Vector2(0, 0);
    Vector2 screen_pos = local_pos.is_finite() ? (local_pos + win_pos) : Vector2(NAN, NAN);

    // Transform window-local points to canonical root viewport canvas coordinates
    if (gds && local_pos.is_finite()) {
        local_pos = gds->window_px_to_canvas(local_pos);
    }

    uint64_t now_usec = Time::get_singleton()->get_ticks_usec();
    float dt = (last_event_time_usec > 0 && now_usec > last_event_time_usec) ? (float)(now_usec - last_event_time_usec) / 1000000.0f : 0.016667f;
    if (dt < 0.0001f) dt = 0.0001f;

    if (local_pos.is_finite()) {
        last_gaze_pos = local_pos;
        last_screen_pos = screen_pos;
    }
    last_event_time_usec = now_usec;

    event->set_eye_gaze(local_pos);

    Transform3D head_xform = get_head_transform();
    if (!head_xform.basis.is_rotation()) {
        head_xform.basis = Basis();
    }
    event->set_head_transform(head_xform);

    Vector3 gaze_d = Vector3(0, 0, -1);
    Vector3 gaze_o = Vector3(0, 0, 0);
    if (active_read_data && active_read_data->gaze_success) {
        gaze_d = Vector3(active_read_data->gaze_direction.x, active_read_data->gaze_direction.y, active_read_data->gaze_direction.z);
        gaze_o = Vector3(active_read_data->gaze_origin.x, active_read_data->gaze_origin.y, active_read_data->gaze_origin.z);
    } else if (is_gaze_detected()) {
        gaze_d = get_gaze_direction();
        gaze_o = get_gaze_origin();
    }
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
    Vector2 nose_canvas = project_ray_to_canvas(nose_orig, nose_fwd);
    if (!nose_canvas.is_finite()) {
        nose_canvas = Vector2(NAN, NAN);
    }
    event->set_nose_gaze(nose_canvas);

    return event;
}

Ref<InputEventGazeMissing> GazeServer::create_default_missing_event(int p_reason) {
    Ref<InputEventGazeMissing> event;
    event.instantiate();
    event->set_frame_id(++current_frame_id);
    event->set_timestamp_usec(Time::get_singleton()->get_ticks_usec());
    event->set_reason(static_cast<InputEventGazeMissing::MissingReason>(p_reason));
    if (active_read_data) {
        event->set_left_eye_openness(active_read_data->left_eye_openness);
        event->set_right_eye_openness(active_read_data->right_eye_openness);
    } else {
        event->set_left_eye_openness(get_left_eye_openness());
        event->set_right_eye_openness(get_right_eye_openness());
    }
    return event;
}

// --- Emulation Settings ---

void GazeServer::set_emulate_gaze_from_mouse(bool p_enable) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    emulate_gaze_from_mouse = p_enable;
    if (!p_enable) {
        mouse_emulation.reset();
    }
}

bool GazeServer::get_emulate_gaze_from_mouse() const {
    return emulate_gaze_from_mouse;
}

bool GazeServer::is_mouse_emulated() const {
    return mouse_emulation.is_emulation_active();
}

void GazeServer::set_emulate_mouse_from_gaze(bool p_enable) {
    emulate_mouse_from_gaze = p_enable;
}

bool GazeServer::get_emulate_mouse_from_gaze() const {
    return emulate_mouse_from_gaze;
}

void GazeServer::set_default_clamping(bool p_clamping) {
    default_clamping = p_clamping;
}

bool GazeServer::is_clamping_by_default() const {
    return default_clamping;
}

bool GazeServer::is_physical_mouse_still() const {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    return mouse_emulation.is_physical_mouse_still();
}

bool GazeServer::is_physical_mouse_active() const {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    return mouse_emulation.is_physical_mouse_active();
}

void GazeServer::set_mouse_stillness_duration(float p_sec) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    mouse_emulation.set_stillness_duration(p_sec);
}

float GazeServer::get_mouse_stillness_duration() const {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    return mouse_emulation.get_stillness_duration();
}

void GazeServer::set_mouse_stillness_threshold_px(float p_px) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    mouse_emulation.set_stillness_threshold(p_px);
}

float GazeServer::get_mouse_stillness_threshold_px() const {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    return mouse_emulation.get_stillness_threshold();
}

Vector2 GazeServer::get_canonical_viewport_size() const {
    SceneTree *st = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
    if (st && st->get_root()) {
        Rect2 visible_rect = st->get_root()->get_visible_rect();
        if (visible_rect.size.x > 0 && visible_rect.size.y > 0) {
            return visible_rect.size;
        }
    }
    GazeDisplayServer *gds = _get_gds(impl.get());
    if (gds) {
        Rect2i r = gds->get_window_rect_pixels();
        if (r.size.x > 0 && r.size.y > 0) {
            return Vector2(r.size.x, r.size.y);
        }
    }
    return Vector2(1152.0f, 648.0f);
}

void GazeServer::set_mouse_emulation_dwell_sec(float p_sec) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    mouse_emulation.set_dwell_time(p_sec);
}

float GazeServer::get_mouse_emulation_dwell_sec() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return mouse_emulation.get_dwell_time();
}

void GazeServer::set_mouse_emulation_transition_sec(float p_sec) {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);
    mouse_emulation.set_transition_duration(p_sec);
}

float GazeServer::get_mouse_emulation_transition_sec() const {
    std::lock_guard<std::recursive_mutex> lock(const_cast<std::recursive_mutex&>(state_mutex));
    return mouse_emulation.get_transition_duration();
}

void GazeServer::trigger_process() {
    std::lock_guard<std::recursive_mutex> lock(state_mutex);

    Input *input = Input::get_singleton();
    bool processed_camera_frame = false;
    bool face_detected_this_frame = false;

    // Mouse-to-Gaze Emulation & IN_OUT Transition Strategy update
    GazeDisplayServer* gds = _get_gds(impl.get());

    uint64_t now_usec = Time::get_singleton()->get_ticks_usec();
    float dt = (last_event_time_usec > 0 && now_usec > last_event_time_usec) ? (float)(now_usec - last_event_time_usec) / 1000000.0f : 0.016667f;
    if (dt < 0.0001f) dt = 0.0001f;

    bool cam_tracking_active = (active_trackers > 0);
    bool face_is_detected = is_face_detected();

    mouse_emulation.update(dt, cam_tracking_active, face_is_detected, emulate_gaze_from_mouse, emulate_mouse_from_gaze, gds);


#ifndef WEB_ENABLED
    Gaze::GazeFrameData* completed_data = nullptr;
    while (pipeline && pipeline->pop_result(&completed_data)) {
        if (completed_data && completed_data->userdata) {
            processed_camera_frame = true;
            GazeFrame* gaze_frame = static_cast<GazeFrame*>(completed_data->userdata);

            gaze_frame->set_camera_size(Vector2i(completed_data->camera_width, completed_data->camera_height));
            gaze_frame->set_face_detected(completed_data->face_detected);
            gaze_frame->set_gaze_success(completed_data->gaze_success);
            Rect2 face_bbox(
                completed_data->face_bbox_cam.x,
                completed_data->face_bbox_cam.y,
                completed_data->face_bbox_cam.width,
                completed_data->face_bbox_cam.height
            );
            gaze_frame->set_face_bbox(face_bbox);
            PackedVector2Array face_obb;
            face_obb.resize(4);
            for (int k = 0; k < 4; ++k) {
                face_obb[k] = Vector2(completed_data->face_obb_cam_px[k * 2 + 0], completed_data->face_obb_cam_px[k * 2 + 1]);
            }
            gaze_frame->set_face_obb(face_obb);
            gaze_frame->set_is_temporal_tracking(completed_data->is_temporal_tracking);
            gaze_frame->set_left_eye_openness(completed_data->left_eye_openness);
            gaze_frame->set_right_eye_openness(completed_data->right_eye_openness);
            gaze_frame->set_timestamp(completed_data->timestamp);

            Vector3 head_t(completed_data->head_translation.x, completed_data->head_translation.y, completed_data->head_translation.z);
            Vector3 head_r(completed_data->head_rotation.x, completed_data->head_rotation.y, completed_data->head_rotation.z);
            gaze_frame->set_head_translation(head_t);
            gaze_frame->set_head_rotation(head_r);

            Vector3 gaze_o(completed_data->gaze_origin.x, completed_data->gaze_origin.y, completed_data->gaze_origin.z);
            Vector3 gaze_d(completed_data->gaze_direction.x, completed_data->gaze_direction.y, completed_data->gaze_direction.z);
            gaze_frame->set_gaze_origin(gaze_o);
            gaze_frame->set_gaze_direction(gaze_d);

            PackedVector2Array lm_array;
            if (completed_data->has_landmarks_2d) {
                lm_array.resize(35);
                for (int i = 0; i < 35; ++i) {
                    lm_array[i] = Vector2(completed_data->landmarks_2d_px[i * 2 + 0], completed_data->landmarks_2d_px[i * 2 + 1]);
                }
            }
            gaze_frame->set_face_landmarks_2d(lm_array);
            gaze_frame->post_process();

            if (completed_data->face_detected) {
                const auto &gb = completed_data->head_transform.basis;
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
                Transform3D godot_xform(godot_basis, head_t);
                set_face_transform(godot_xform, head_r, true);
                set_face_landmarks_2d(lm_array);
                set_face_bbox(face_bbox);
                set_face_obb_2d(face_obb);
                if (impl->face.auto_roll_enabled) {
                    impl->face.roll_hint_rad = completed_data->roll_hint_rad;
                }
                set_is_temporal_tracking(completed_data->is_temporal_tracking);
                set_eye_openness(completed_data->left_eye_openness, completed_data->right_eye_openness);
                set_eye_crops(gaze_frame->get_left_eye_crop(), gaze_frame->get_right_eye_crop());

                if (completed_data->gaze_success) {
                    set_gaze(gaze_o, gaze_d);
                } else {
                    impl->eye.latest_projected_gaze = Vector2(NAN, NAN);
                    impl->eye.latest_filtered_gaze = Vector2(NAN, NAN);
                    impl->eye.latest_projected_gaze_mm = Vector2(NAN, NAN);
                    impl->eye.latest_filtered_gaze_mm = Vector2(NAN, NAN);
                }
            } else {
                set_face_transform(Transform3D(), Vector3(), false);
                set_face_landmarks_2d(PackedVector2Array());
                set_face_bbox(Rect2());
                set_face_obb_2d(PackedVector2Array());
                set_is_temporal_tracking(false);
                set_eye_openness(0.0f, 0.0f);
                set_eye_crops(Ref<Image>(), Ref<Image>());
                impl->eye.gaze_origin_cam = Vector3();
                impl->eye.gaze_direction_cam = Vector3();
                impl->eye.latest_projected_gaze = Vector2(NAN, NAN);
                impl->eye.latest_filtered_gaze = Vector2(NAN, NAN);
                impl->eye.latest_projected_gaze_mm = Vector2(NAN, NAN);
                impl->eye.latest_filtered_gaze_mm = Vector2(NAN, NAN);
            }

            emit_signal("gaze_frame_began", gaze_frame);

            if (active_read_data) {
                pipeline->frame_pool.release(active_read_data);
            }
            active_read_data = completed_data;

            if (completed_data->face_detected) {
                face_detected_this_frame = true;
                last_camera_face_detected_usec = Time::get_singleton()->get_ticks_usec();
                Ref<InputEventGazeBase> event;
                if (event_factory.is_valid()) {
                    if (event_factory->get_script().get_type() != Variant::NIL) {
                        event = event_factory->call("create_gaze_event");
                    } else {
                        event = event_factory->create_gaze_event();
                    }
                }
                if (event.is_null()) {
                    event = create_default_event();
                }

                mouse_emulation.notify_camera_event(event);
                if (!mouse_emulation.is_emulation_active()) {
                    most_recent_event = event;
                    if (input && event.is_valid()) {
                        input->parse_input_event(event);
                    }
                }

                if (emulate_mouse_from_gaze && input) {
                    if (mouse_emulation.is_physical_mouse_still()) {
                        uint64_t now_usec = Time::get_singleton()->get_ticks_usec();
                        double t_sec = (double)now_usec / 1000000.0;

                        Vector2 raw_mm = get_gaze_screen_mm(false);
                        Ref<GazeDeviceProfile> profile = impl->display.device_profile;
                        Vector2 pitch = profile.is_valid() ? profile->get_pixel_pitch_mm() : Vector2(0.25f, 0.25f);
                        Vector2 phys_sz = profile.is_valid() ? profile->get_physical_size_mm() : Vector2(1920.0f * 0.25f, 1080.0f * 0.25f);
                        bool valid_gaze_mm = completed_data->gaze_success && raw_mm.is_finite() && pitch.x > 0.0f && pitch.y > 0.0f;

                        if (valid_gaze_mm) {
                            Vector2 win_pos = gds ? Vector2(gds->get_window_rect_pixels().position) : Vector2(0.0f, 0.0f);
                            Vector2 win_size = gds ? Vector2(gds->get_window_rect_pixels().size) : Vector2(0.0f, 0.0f);
                            if (win_size.x <= 0.0f || win_size.y <= 0.0f) {
                                win_size = get_canonical_viewport_size();
                            }

                            auto mm_to_clamped_win_px = [&](const Vector2 &p_mm) -> Vector2 {
                                Vector2 win_px = _screen_center_mm_to_window_px(p_mm, win_pos, pitch, phys_sz);
                                if (win_size.x > 0.0f && win_size.y > 0.0f) {
                                    win_px.x = std::clamp(win_px.x, 0.0f, win_size.x - 1e-4f);
                                    win_px.y = std::clamp(win_px.y, 0.0f, win_size.y - 1e-4f);
                                }
                                return win_px;
                            };

                            // If resuming from physical mouse activity or invalid gaze, re-center 1€ filter and reset last_emulated_mouse_pos
                            bool recentered_now = false;
                            if (mouse_filter_recenter_needed) {
                                if (mouse_filter_x) mouse_filter_x->reset();
                                if (mouse_filter_y) mouse_filter_y->reset();
                                mouse_filter_recenter_needed = false;
                                last_emulated_mouse_pos = mm_to_clamped_win_px(raw_mm);
                                recentered_now = true;
                            }

                            // Dedicated independent 1€ filter exclusively for mouse emulation in physical mm
                            Vector2 smoothed_mm = raw_mm;
                            if (mouse_filter_x && mouse_filter_y) {
                                smoothed_mm = Vector2(
                                    (float)mouse_filter_x->filter(raw_mm.x, t_sec),
                                    (float)mouse_filter_y->filter(raw_mm.y, t_sec)
                                );
                            }

                            // Inject single-transform window logical pixels so Viewport::push_input applies root->get_final_transform().affine_inverse() once.
                            Vector2 final_mouse_pos = mm_to_clamped_win_px(smoothed_mm);
                            if (recentered_now) {
                                last_emulated_mouse_pos = final_mouse_pos;
                            }
                            Vector2 rel = final_mouse_pos - last_emulated_mouse_pos;
                            last_emulated_mouse_pos = final_mouse_pos;
                            float dt_event = (!recentered_now && last_emulated_mouse_time_usec > 0 && now_usec > last_emulated_mouse_time_usec)
                                ? (float)(now_usec - last_emulated_mouse_time_usec) / 1000000.0f
                                : 0.016667f;
                            if (dt_event < 0.0001f) dt_event = 0.0001f;
                            last_emulated_mouse_time_usec = now_usec;
                            Vector2 vel = rel / dt_event;

                            if (gds) {
                                gds->parse_mouse_motion(final_mouse_pos, rel, vel);
                            }
                        } else {
                            // Guard 1€ filter state against non-finite gaze samples while keeping blink click responsive at last finite cursor pos
                            mouse_filter_recenter_needed = true;
                        }

                        if (gds) {
                            Gaze::BlinkStateMachine::Action blink_act = blink_state_machine.update(
                                true,
                                completed_data->left_eye_openness,
                                completed_data->right_eye_openness,
                                false
                            );
                            if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_DOWN) {
                                gds->parse_mouse_button(MouseButton::MOUSE_BUTTON_LEFT, true, last_emulated_mouse_pos);
                            } else if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
                                gds->parse_mouse_button(MouseButton::MOUSE_BUTTON_LEFT, false, last_emulated_mouse_pos);
                            }
                        }
                    } else {
                        // Physical mouse active: suppress synthetic mouse motion and release synthetic click
                        Gaze::BlinkStateMachine::Action blink_act = blink_state_machine.update(
                            true,
                            completed_data->left_eye_openness,
                            completed_data->right_eye_openness,
                            true
                        );
                        if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
                            if (gds) {
                                gds->parse_mouse_button(MouseButton::MOUSE_BUTTON_LEFT, false, last_emulated_mouse_pos);
                            }
                        }
                        mouse_filter_recenter_needed = true;
                    }
                }

            } else {
                Gaze::BlinkStateMachine::Action blink_act = blink_state_machine.update(
                    false,
                    0.0f,
                    0.0f,
                    mouse_emulation.is_physical_mouse_active()
                );
                if (blink_act == Gaze::BlinkStateMachine::ACTION_BUTTON_UP) {
                    if (gds) {
                        gds->parse_mouse_button(MouseButton::MOUSE_BUTTON_LEFT, false, last_emulated_mouse_pos);
                    }
                }
                Ref<InputEventGazeBase> missing;
                if (event_factory.is_valid()) {
                    if (event_factory->get_script().get_type() != Variant::NIL) {
                        missing = event_factory->call("create_missing_event", InputEventGazeMissing::REASON_NO_FACE_DETECTED);
                    } else {
                        missing = event_factory->create_missing_event(InputEventGazeMissing::REASON_NO_FACE_DETECTED);
                    }
                }
                if (missing.is_null()) {
                    missing = create_default_missing_event(InputEventGazeMissing::REASON_NO_FACE_DETECTED);
                }
                if (!mouse_emulation.is_emulation_active()) {
                    most_recent_event = missing;
                    if (input && missing.is_valid()) {
                        input->parse_input_event(missing);
                    }
                }
            }

            emit_signal("gaze_frame_ready", gaze_frame);
        }
    }

    // Grab current frames from VisionServer and push to GazeTrackingPipeline
    if (pipeline && !pipeline->is_busy() && impl->camera.vision_camera_rid.is_valid()) {
        Gaze::Frame current_frame;
        bool has_frame = VisionServer::get_singleton()->get_camera_current_frame(impl->camera.vision_camera_rid, current_frame);
        if (has_frame) {
            Gaze::GazeFrameData* write_data = pipeline->frame_pool.take();
            if (write_data) {
                size_t frame_bytes = current_frame.width * current_frame.height * 3;
                write_data->camera_raw_bgr.resize(frame_bytes);
                std::memcpy(write_data->camera_raw_bgr.data(), current_frame.data, frame_bytes);
                write_data->camera_width = current_frame.width;
                write_data->camera_height = current_frame.height;
                write_data->timestamp = current_frame.timestamp;

                Ref<GazeDeviceProfile> active_profile = get_device_profile();
                double vs_focal = VisionServer::get_singleton()->camera_get_focal_length(impl->camera.vision_camera_rid);
                if (vs_focal > 0.0) {
                    write_data->camera_focal_length_px = vs_focal;
                } else if (active_profile.is_valid()) {
                    // Use native raw frame width before Stage 0 90/270 dimension swap.
                    write_data->camera_focal_length_px = active_profile->get_focal_length_px(static_cast<double>(current_frame.width));
                } else {
                    write_data->camera_focal_length_px = -1.0;
                }
                write_data->camera_fov_degrees = active_profile.is_valid()
                    ? active_profile->get_camera_hfov_deg()
                    : VisionServer::get_singleton()->camera_get_fov(impl->camera.vision_camera_rid);
                write_data->camera_roll_deg = active_profile.is_valid()
                    ? active_profile->get_camera_roll_deg()
                    : 0.0;

                write_data->auto_roll_enabled = impl->face.auto_roll_enabled;
                write_data->roll_hint_rad = impl->face.roll_hint_rad;

                GazeFrame* wrapper = static_cast<GazeFrame*>(write_data->userdata);
                if (wrapper) {
                    wrapper->set_camera_size(Vector2i(current_frame.width, current_frame.height));
                    write_data->left_eye_buffer = wrapper->get_left_eye_buffer_ptr();
                    write_data->right_eye_buffer = wrapper->get_right_eye_buffer_ptr();
                    wrapper->resize_full_crop(160, 128);
                    write_data->full_crop_buffer = wrapper->get_full_crop_buffer_ptr();
                    write_data->full_crop_bytes = wrapper->get_full_crop_bytes_size();
                }

                pipeline->push_frame_request(write_data);
                emit_camera_frame_ready(impl->camera.vision_camera_rid);
            } else {
                Gaze::log_warning("GazeServer_TriggerProcess_FramePoolExhausted");
            }
        }
    }
#endif

    if (mouse_emulation.is_emulation_active() && input) {
        Ref<GazeDeviceProfile> profile = get_device_profile();
        Ref<InputEventGazeBase> syn_event = mouse_emulation.synthesize_event(
            gds, profile, event_factory,
            current_frame_id, last_event_time_usec, last_gaze_pos, last_screen_pos
        );
        if (syn_event.is_valid()) {
            most_recent_event = syn_event;
            input->parse_input_event(syn_event);
        }
    }
}

#ifdef WEB_ENABLED
void GazeServer::feed_gaze_web_raw(const Array& args) {
    // Web implementation handler
}
#endif

void GazeServer::set_verbosity(int level) {
    Gaze::set_log_verbosity(level);
}

int GazeServer::get_verbosity() const {
    return Gaze::get_log_verbosity();
}

bool GazeServer::is_synthetic_mouse_event(const Ref<InputEvent> &p_event) {
    if (!p_event.is_valid()) return false;
    if (p_event->get_device() == DEVICE_ID_GAZE_SYNTHETIC) return true;
    if (p_event->has_meta("synthetic_gaze") && (bool)p_event->get_meta("synthetic_gaze")) return true;
    return false;
}

String GazeServer::get_build_info() {
    return String("godot-gaze v0.1.0");
}

String GazeServer::get_build_timestamp() {
    return String(__DATE__ " " __TIME__);
}

} // namespace godot

#include "gaze_pipeline_runner.hpp"
#include "gaze_pipeline_runner_internal.hpp"
#include "godot_files.hpp"
#include "log.hpp"
#include "vision_server.hpp"

#include <cmath>
#include <godot_cpp/classes/project_settings.hpp>

namespace godot {

bool load_four_ort_models(LoadedModelBuffers &out) {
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

    out.face_detector = load_required_model("gaze/models/face_detector_prefix", "face_detection_yunet_2023mar", "face_detector");
    out.eye_openness = load_required_model("gaze/models/eye_openness_prefix", "open_closed_eye", "eye_openness");
    out.gaze = load_required_model("gaze/models/gaze_prefix", "gaze-estimation-adas-0002", "gaze");
    out.landmarks = load_required_model("gaze/models/landmarks_prefix", "facial-landmarks-35-adas-0002", "landmarks");

    if (out.face_detector.empty() || out.eye_openness.empty() || out.gaze.empty() || out.landmarks.empty()) {
        Gaze::log_error(
            "GazeServer_StartProcessing_MissingModelBuffer",
            "face_ok", !out.face_detector.empty(),
            "eye_ok", !out.eye_openness.empty(),
            "gaze_ok", !out.gaze.empty(),
            "landmarks_ok", !out.landmarks.empty()
        );
        return false;
    }
    return true;
}

double resolve_effective_focal_length(
    VisionServer *vs,
    RID p_camera_rid,
    const Ref<GazeDeviceProfile> &p_profile,
    int p_frame_width
) {
    const double vs_focal = (vs && p_camera_rid.is_valid()) ? vs->camera_get_focal_length(p_camera_rid) : -1.0;
    if (vs_focal > 0.0) {
        return vs_focal;
    }
    if (p_profile.is_valid() && p_frame_width > 0) {
        return p_profile->get_focal_length_px(static_cast<double>(p_frame_width));
    }
    return -1.0;
}

GazePipelineRunner::GazePipelineRunner()
    : impl(create_pipeline_runner_impl()) {
}

GazePipelineRunner::~GazePipelineRunner() = default;

void GazePipelineRunner::init_from_settings() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps) {
        if (ps->has_setting("gaze/config/debug_image_throttle_interval")) {
            int throttle = ps->get_setting("gaze/config/debug_image_throttle_interval");
            if (throttle >= 1) {
                active_config.debug_image_throttle_interval = throttle;
            }
        }
        if (ps->has_setting("gaze/config/debug_preview_width")) {
            int pw = ps->get_setting("gaze/config/debug_preview_width");
            if (pw > 0) {
                active_config.debug_preview_width = pw;
            }
        }
        if (ps->has_setting("gaze/config/debug_preview_height")) {
            int ph = ps->get_setting("gaze/config/debug_preview_height");
            if (ph > 0) {
                active_config.debug_preview_height = ph;
            }
        }
        if (ps->has_setting("gaze/config/desired_camera_width")) {
            int cw = ps->get_setting("gaze/config/desired_camera_width");
            if (cw > 0) {
                active_config.desired_camera_width = cw;
            }
        }
        if (ps->has_setting("gaze/config/desired_camera_height")) {
            int ch = ps->get_setting("gaze/config/desired_camera_height");
            if (ch > 0) {
                active_config.desired_camera_height = ch;
            }
        }
        if (ps->has_setting("gaze/config/roll_hint_hysteresis_deg")) {
            float hyst = ps->get_setting("gaze/config/roll_hint_hysteresis_deg");
            if (std::isfinite(hyst) && hyst >= 0.0f) {
                active_config.roll_hint_hysteresis_deg = hyst;
            }
        }
        float cfg_min = active_config.tracking_roi_lm_ratio_min;
        float cfg_max = active_config.tracking_roi_lm_ratio_max;
        if (ps->has_setting("gaze/config/tracking_roi_lm_ratio_min")) {
            cfg_min = ps->get_setting("gaze/config/tracking_roi_lm_ratio_min");
        }
        if (ps->has_setting("gaze/config/tracking_roi_lm_ratio_max")) {
            cfg_max = ps->get_setting("gaze/config/tracking_roi_lm_ratio_max");
        }
        if (std::isfinite(cfg_min) && std::isfinite(cfg_max) && cfg_min > 0.0f && cfg_min < cfg_max) {
            active_config.tracking_roi_lm_ratio_min = cfg_min;
            active_config.tracking_roi_lm_ratio_max = cfg_max;
        } else {
            Gaze::log_error("GazeServer_InvalidTrackingRoiRatioSettings", "min", cfg_min, "max", cfg_max);
        }
    }

    if (impl) {
        impl->init_wrappers();
    }
}

void GazePipelineRunner::destroy_pool_wrappers() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    if (impl) {
        impl->destroy_wrappers(active_read_data);
    }
}

bool GazePipelineRunner::start_processing_locked(RID p_camera_rid) {
    Gaze::log_info(2, "GazeServer_StartProcessing_Began");
    if (!impl || !impl->start_processing(active_config)) {
        return false;
    }

    VisionServer *vs = VisionServer::get_singleton();
    if (vs && p_camera_rid.is_valid()) {
        if (!vs->camera_start(p_camera_rid)) {
            Gaze::log_error("GazeServer_StartProcessing_CameraStartFailed");
            impl->on_camera_start_failed();
            return false;
        }
    }

    Gaze::log_info(2, "GazeServer_StartProcessing_Finished");
    return true;
}

void GazePipelineRunner::stop_processing_locked(RID p_camera_rid) {
    Gaze::log_info(2, "GazeServer_StopProcessing_Began", "active_trackers", active_trackers);
    if (impl) {
        impl->stop_processing();
    }

    VisionServer *vs = VisionServer::get_singleton();
    if (vs && p_camera_rid.is_valid()) {
        vs->camera_stop(p_camera_rid);
    }
    Gaze::log_info(2, "GazeServer_StopProcessing_Finished");
}

bool GazePipelineRunner::start_processing(RID p_camera_rid) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return start_processing_locked(p_camera_rid);
}

void GazePipelineRunner::stop_processing(RID p_camera_rid) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    stop_processing_locked(p_camera_rid);
}

bool GazePipelineRunner::start_tracking(RID p_camera_rid) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    if (active_trackers == 0) {
        if (!start_processing_locked(p_camera_rid)) {
            return false;
        }
        active_trackers = 1;
        return true;
    }

    active_trackers++;
    VisionServer *vs = VisionServer::get_singleton();
    if (vs && p_camera_rid.is_valid() && !vs->camera_is_active(p_camera_rid)) {
        vs->camera_start(p_camera_rid);
    }
    return false;
}

void GazePipelineRunner::stop_tracking(bool p_immediate, RID p_camera_rid, bool &r_should_defer_check) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    r_should_defer_check = false;
    if (active_trackers > 0) {
        active_trackers--;
    }
    if (active_trackers == 0) {
        if (p_immediate) {
            stop_processing_locked(p_camera_rid);
        } else {
            r_should_defer_check = true;
        }
    }
}

bool GazePipelineRunner::deferred_stop_check(RID p_camera_rid) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    if (active_trackers == 0) {
        stop_processing_locked(p_camera_rid);
        return true;
    }
    return false;
}

bool GazePipelineRunner::is_tracking_active() const {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return active_trackers > 0;
}

int GazePipelineRunner::get_active_tracker_count() const {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return active_trackers;
}

void GazePipelineRunner::reset_trackers_to_zero() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    active_trackers = 0;
}

void GazePipelineRunner::clear_work_queue() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    if (impl) {
        impl->clear_work_queue();
    }
}

void GazePipelineRunner::set_pipeline_config(const Ref<GazePipelineConfig> &p_config) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    pipeline_config_resource = p_config;
    if (p_config.is_valid()) {
        active_config = p_config->get_config();
        if (impl) {
            impl->on_config_updated(active_config);
        }
    }
}

Ref<GazePipelineConfig> GazePipelineRunner::get_pipeline_config() const {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return pipeline_config_resource;
}

Gaze::PipelineConfig GazePipelineRunner::get_active_config() const {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return active_config;
}

void GazePipelineRunner::set_roll_hint_hysteresis_deg(float p_deg) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    active_config.roll_hint_hysteresis_deg = p_deg;
    if (impl) {
        impl->on_config_updated(active_config);
    }
}

float GazePipelineRunner::get_roll_hint_hysteresis_deg() const {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return active_config.roll_hint_hysteresis_deg;
}

void GazePipelineRunner::set_tracking_roi_lm_ratio_min(float p_min) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    active_config.tracking_roi_lm_ratio_min = p_min;
    if (impl) {
        impl->on_config_updated(active_config);
    }
}

float GazePipelineRunner::get_tracking_roi_lm_ratio_min() const {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return active_config.tracking_roi_lm_ratio_min;
}

void GazePipelineRunner::set_tracking_roi_lm_ratio_max(float p_max) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    active_config.tracking_roi_lm_ratio_max = p_max;
    if (impl) {
        impl->on_config_updated(active_config);
    }
}

float GazePipelineRunner::get_tracking_roi_lm_ratio_max() const {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return active_config.tracking_roi_lm_ratio_max;
}

Gaze::GazeFrameData *GazePipelineRunner::pop_completed_result() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    return impl ? impl->pop_completed_result() : nullptr;
}

void GazePipelineRunner::swap_active_read_data(Gaze::GazeFrameData *p_new_data) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    if (active_read_data && impl) {
        impl->release_read_data(active_read_data);
    }
    active_read_data = p_new_data;
}

bool GazePipelineRunner::submit_camera_frame(
    RID p_camera_rid,
    const Ref<GazeDeviceProfile> &p_profile,
    bool p_auto_roll_enabled,
    float p_roll_hint_rad
) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    VisionServer *vs = VisionServer::get_singleton();
    if (!impl) {
        return false;
    }
    return impl->submit_camera_frame(
        vs, p_camera_rid, p_profile, active_config, p_auto_roll_enabled, p_roll_hint_rad
    );
}

Dictionary GazePipelineRunner::get_pipeline_stage_timings(RID p_camera_rid) const {
    Dictionary d;
    (void)p_camera_rid;
    std::lock_guard<std::mutex> lock(lifecycle_mutex);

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
        double fps = active_read_data->timings.total_pipeline_ms > 0.001
            ? (1000.0 / active_read_data->timings.total_pipeline_ms)
            : 0.0;
        d["pipeline_fps"] = fps;
        return d;
    }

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
    return d;
}

} // namespace godot

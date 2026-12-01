#include "gaze_pipeline_runner.hpp"
#include "gaze_frame.hpp"
#include "vision_server.hpp"
#include "godot_files.hpp"
#include "log.hpp"

#ifndef WEB_ENABLED
#include "../native/gaze_tracking_pipeline.hpp"
#endif

#include <godot_cpp/classes/project_settings.hpp>
#include <cstring>
#include <vector>

namespace godot {

GazePipelineRunner::GazePipelineRunner() {
#ifndef WEB_ENABLED
    pipeline = std::make_shared<Gaze::GazeTrackingPipeline>();
#endif
}

void GazePipelineRunner::init_from_settings() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    ProjectSettings *ps = ProjectSettings::get_singleton();
    if (ps) {
        if (ps->has_setting("gaze/config/debug_image_throttle_interval")) {
            active_config.debug_image_throttle_interval = ps->get_setting("gaze/config/debug_image_throttle_interval");
        }
        if (ps->has_setting("gaze/config/desired_camera_width")) {
            active_config.desired_camera_width = ps->get_setting("gaze/config/desired_camera_width");
        }
        if (ps->has_setting("gaze/config/desired_camera_height")) {
            active_config.desired_camera_height = ps->get_setting("gaze/config/desired_camera_height");
        }
    }

#ifndef WEB_ENABLED
    if (pipeline) {
        for (size_t i = 0; i < pipeline->frame_pool.size; ++i) {
            Gaze::GazeFrameData *data = pipeline->frame_pool.get(i);
            if (data) {
                GazeFrame *wrapper = memnew(GazeFrame);
                data->userdata = wrapper;
            }
        }
    }
#endif
}

void GazePipelineRunner::destroy_pool_wrappers() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
#ifndef WEB_ENABLED
    if (pipeline) {
        if (active_read_data) {
            pipeline->frame_pool.release(active_read_data);
            active_read_data = nullptr;
        }
        for (size_t i = 0; i < pipeline->frame_pool.size; ++i) {
            Gaze::GazeFrameData *data = pipeline->frame_pool.get(i);
            if (data && data->userdata) {
                GazeFrame *wrapper = static_cast<GazeFrame *>(data->userdata);
                memdelete(wrapper);
                data->userdata = nullptr;
            }
        }
        pipeline.reset();
    }
#endif
}

bool GazePipelineRunner::start_processing_locked(RID p_camera_rid) {
    Gaze::log_info(2, "GazeServer_StartProcessing_Began");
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
    if (vs && p_camera_rid.is_valid()) {
        if (!vs->camera_start(p_camera_rid)) {
            Gaze::log_error("GazeServer_StartProcessing_CameraStartFailed");
#ifndef WEB_ENABLED
            if (pipeline) {
                pipeline->stop();
            }
#endif
            return false;
        }
    }

    Gaze::log_info(2, "GazeServer_StartProcessing_Finished");
    return true;
}

void GazePipelineRunner::stop_processing_locked(RID p_camera_rid) {
    Gaze::log_info(2, "GazeServer_StopProcessing_Began", "active_trackers", active_trackers);
#ifndef WEB_ENABLED
    if (pipeline) {
        Gaze::log_info(2, "GazeServer_StopProcessing_PipelineStop_Began");
        pipeline->stop();
        Gaze::log_info(2, "GazeServer_StopProcessing_PipelineStop_Finished");
    }
#endif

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
#ifndef WEB_ENABLED
    if (pipeline) {
        pipeline->clear_work_queue();
    }
#endif
}

void GazePipelineRunner::set_pipeline_config(const Ref<GazePipelineConfig> &p_config) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    pipeline_config_resource = p_config;
    if (p_config.is_valid()) {
        active_config = p_config->get_config();
#ifndef WEB_ENABLED
        if (pipeline) {
            pipeline->set_config(active_config);
        }
#endif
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

Gaze::GazeFrameData *GazePipelineRunner::pop_completed_result() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
#ifndef WEB_ENABLED
    Gaze::GazeFrameData *completed_data = nullptr;
    if (pipeline && pipeline->pop_result(&completed_data)) {
        return completed_data;
    }
#endif
    return nullptr;
}

void GazePipelineRunner::swap_active_read_data(Gaze::GazeFrameData *p_new_data) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
#ifndef WEB_ENABLED
    if (active_read_data && pipeline) {
        pipeline->frame_pool.release(active_read_data);
    }
    active_read_data = p_new_data;
#endif
}

bool GazePipelineRunner::submit_camera_frame(
    RID p_camera_rid,
    const Ref<GazeDeviceProfile> &p_profile,
    bool p_auto_roll_enabled,
    float p_roll_hint_rad
) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
#ifndef WEB_ENABLED
    if (!pipeline || pipeline->is_busy() || !p_camera_rid.is_valid()) {
        return false;
    }
    VisionServer *vs = VisionServer::get_singleton();
    if (!vs) {
        return false;
    }
    Gaze::Frame current_frame;
    if (!vs->get_camera_current_frame(p_camera_rid, current_frame)) {
        return false;
    }

    Gaze::GazeFrameData *write_data = pipeline->frame_pool.take();
    if (!write_data) {
        Gaze::log_warning("GazeServer_TriggerProcess_FramePoolExhausted");
        return false;
    }

    size_t frame_bytes = static_cast<size_t>(current_frame.width) * static_cast<size_t>(current_frame.height) * 3;
    write_data->camera_raw_bgr.resize(frame_bytes);
    std::memcpy(write_data->camera_raw_bgr.data(), current_frame.data, frame_bytes);
    write_data->camera_width = current_frame.width;
    write_data->camera_height = current_frame.height;
    write_data->timestamp = current_frame.timestamp;

    double vs_focal = vs->camera_get_focal_length(p_camera_rid);
    if (vs_focal > 0.0) {
        write_data->camera_focal_length_px = vs_focal;
    } else if (p_profile.is_valid()) {
        // Use native raw frame width before Stage 0 90/270 dimension swap.
        write_data->camera_focal_length_px = p_profile->get_focal_length_px(static_cast<double>(current_frame.width));
    } else {
        write_data->camera_focal_length_px = -1.0;
    }
    write_data->camera_fov_degrees = p_profile.is_valid()
        ? p_profile->get_camera_hfov_deg()
        : vs->camera_get_fov(p_camera_rid);
    write_data->camera_roll_deg = p_profile.is_valid()
        ? p_profile->get_camera_roll_deg()
        : 0.0;

    write_data->auto_roll_enabled = p_auto_roll_enabled;
    write_data->roll_hint_rad = p_roll_hint_rad;

    GazeFrame *wrapper = static_cast<GazeFrame *>(write_data->userdata);
    if (wrapper) {
        wrapper->set_camera_size(Vector2i(current_frame.width, current_frame.height));
        write_data->left_eye_buffer = wrapper->get_left_eye_buffer_ptr();
        write_data->right_eye_buffer = wrapper->get_right_eye_buffer_ptr();
        wrapper->resize_full_crop(160, 128);
        write_data->full_crop_buffer = wrapper->get_full_crop_buffer_ptr();
        write_data->full_crop_bytes = wrapper->get_full_crop_bytes_size();
    }

    pipeline->push_frame_request(write_data);
    return true;
#else
    return false;
#endif
}

Dictionary GazePipelineRunner::get_pipeline_stage_timings(RID p_camera_rid) const {
    Dictionary d;
    std::lock_guard<std::mutex> lock(lifecycle_mutex);

    double readback_ms = 0.0;
    VisionServer *vs = VisionServer::get_singleton();
    if (vs && p_camera_rid.is_valid()) {
        readback_ms = vs->camera_get_last_readback_ms(p_camera_rid);
    }
    d["capture_gpu_readback_ms"] = readback_ms;

#ifndef WEB_ENABLED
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
#endif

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

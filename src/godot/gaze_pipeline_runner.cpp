#include "gaze_pipeline_runner.hpp"
#include "gaze_frame.hpp"
#include "godot_files.hpp"
#include "log.hpp"
#include "vision_server.hpp"

#ifndef WEB_ENABLED
#include "../native/gaze_tracking_pipeline.hpp"
#endif

#include "../core/raw_frame_sampler.hpp"
#include <godot_cpp/classes/project_settings.hpp>
#include <cstring>
#include <vector>

namespace godot {

namespace {

template <size_t N>
void attach_pool_wrappers(Gaze::Pool<Gaze::GazeFrameData, N> &pool) {
    for (size_t i = 0; i < pool.size; ++i) {
        Gaze::GazeFrameData *data = pool.get(i);
        if (data && !data->userdata) {
            data->userdata = memnew(GazeFrame);
        }
    }
}

template <size_t N>
void free_pool_wrappers(Gaze::Pool<Gaze::GazeFrameData, N> &pool, Gaze::GazeFrameData *&active_read) {
    if (active_read) {
        pool.release(active_read);
        active_read = nullptr;
    }
    for (size_t i = 0; i < pool.size; ++i) {
        Gaze::GazeFrameData *data = pool.get(i);
        if (data && data->userdata) {
            GazeFrame *wrapper = static_cast<GazeFrame *>(data->userdata);
            memdelete(wrapper);
            data->userdata = nullptr;
        }
    }
}

struct LoadedModelBuffers {
    std::vector<uint8_t> face_detector;
    std::vector<uint8_t> eye_openness;
    std::vector<uint8_t> gaze;
    std::vector<uint8_t> landmarks;
};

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

#ifdef WEB_ENABLED
void unpack_web_packet(
    double p_timestamp,
    const float *p,
    const uint8_t *p_left_eye_rgb,
    const uint8_t *p_right_eye_rgb,
    Gaze::GazeFrameData *slot
) {
    slot->timestamp = p_timestamp;
    slot->face_detected = (p[0] > 0.5f);
    slot->gaze_success = (p[1] > 0.5f);
    slot->is_temporal_tracking = (p[2] > 0.5f);
    slot->tracking_mode = slot->is_temporal_tracking
        ? Gaze::PipelineTrackingMode::TRACKING
        : Gaze::PipelineTrackingMode::SEEKING;
    slot->camera_width = static_cast<int>(p[3]);
    slot->camera_height = static_cast<int>(p[4]);
    slot->roll_hint_rad = p[5];
    slot->left_eye_openness = p[6];
    slot->right_eye_openness = p[7];
    slot->face_score = p[8];
    slot->landmark_rmse_px = p[9];
    slot->landmark_quality = p[10];

    if (slot->face_detected) {
        auto &b = slot->head_transform.basis;
        b.x = Gaze::GodotCameraVector3(p[11], p[12], p[13]);
        b.y = Gaze::GodotCameraVector3(p[14], p[15], p[16]);
        b.z = Gaze::GodotCameraVector3(p[17], p[18], p[19]);
        slot->head_transform.origin = Gaze::GodotCameraVector3(p[20], p[21], p[22]);
        slot->head_translation = slot->head_transform.origin;
        slot->head_rotation = Gaze::SpacedVector3<Gaze::Space::GodotCameraEuler>(p[23], p[24], p[25]);
        slot->gaze_origin = Gaze::GodotCameraVector3(p[26], p[27], p[28]);
        slot->gaze_direction = Gaze::GodotCameraVector3(p[29], p[30], p[31]);
        slot->face_bbox_cam = Gaze::GazeRect(p[32], p[33], p[34], p[35]);
        for (int k = 0; k < 8; ++k) {
            slot->face_obb_cam_px[k] = p[36 + k];
        }
        slot->has_landmarks_2d = true;
        for (int k = 0; k < 70; ++k) {
            slot->landmarks_2d_px[k] = p[44 + k];
        }
    } else {
        slot->has_landmarks_2d = false;
        slot->face_bbox_cam = Gaze::GazeRect();
        std::memset(slot->face_obb_cam_px, 0, sizeof(slot->face_obb_cam_px));
        std::memset(slot->landmarks_2d_px, 0, sizeof(slot->landmarks_2d_px));
    }

    slot->timings.roll_prewarp_ms = p[114];
    slot->timings.face_yunet_ms = p[115];
    slot->timings.landmark_adas_ms = p[116];
    slot->timings.pnp_solve_ms = p[117];
    slot->timings.eye_crop_warp_ms = p[118];
    slot->timings.eye_state_ms = p[119];
    slot->timings.gaze_direction_ms = p[120];
    slot->timings.unroll_ms = p[121];
    slot->timings.total_pipeline_ms = p[122];

    const bool has_crops = (p_left_eye_rgb != nullptr && p_right_eye_rgb != nullptr);
    slot->has_debug_crops = has_crops;
    GazeFrame *wrapper = static_cast<GazeFrame *>(slot->userdata);
    if (wrapper) {
        wrapper->set_camera_size(Vector2i(slot->camera_width, slot->camera_height));
        if (has_crops) {
            if (wrapper->get_left_eye_buffer_ptr()) {
                std::memcpy(wrapper->get_left_eye_buffer_ptr(), p_left_eye_rgb, Gaze::EYE_CROP_BYTES);
            }
            if (wrapper->get_right_eye_buffer_ptr()) {
                std::memcpy(wrapper->get_right_eye_buffer_ptr(), p_right_eye_rgb, Gaze::EYE_CROP_BYTES);
            }
        }
    }
}
#endif

} // namespace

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
    }

#ifndef WEB_ENABLED
    if (pipeline) {
        attach_pool_wrappers(pipeline->frame_pool);
    }
#else
    attach_pool_wrappers(web_frame_pool);
    if (web_binding.is_null()) {
        web_binding.instantiate();
    }
#endif
}

void GazePipelineRunner::destroy_pool_wrappers() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
#ifndef WEB_ENABLED
    if (pipeline) {
        free_pool_wrappers(pipeline->frame_pool, active_read_data);
        pipeline.reset();
    }
#else
    while (!pending_web_results.empty()) {
        web_frame_pool.release(pending_web_results.front());
        pending_web_results.pop_front();
    }
    free_pool_wrappers(web_frame_pool, active_read_data);
    if (web_binding.is_valid()) {
        web_binding->cleanup();
        web_binding.unref();
    }
    web_models_initialized = false;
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
        LoadedModelBuffers models;
        if (!load_four_ort_models(models)) {
            return false;
        }
        if (!pipeline->initialize(models.face_detector, models.gaze, models.eye_openness, models.landmarks)) {
            Gaze::log_error("GazeServer_StartProcessing_FailedModelInit");
            return false;
        }
    }
    pipeline->set_config(active_config);
    pipeline->start();
#else
    if (web_binding.is_null()) {
        web_binding.instantiate();
    }
    web_binding->setup_callbacks();
    if (!web_models_initialized) {
        LoadedModelBuffers models;
        if (!load_four_ort_models(models)) {
            return false;
        }
        Gaze::log_info(
            "GazePipelineRunner_WebInitModels",
            "yunet_bytes", static_cast<int>(models.face_detector.size()),
            "landmarks_bytes", static_cast<int>(models.landmarks.size()),
            "eye_bytes", static_cast<int>(models.eye_openness.size()),
            "gaze_bytes", static_cast<int>(models.gaze.size())
        );
        if (!web_binding->init_models(models.face_detector, models.landmarks, models.eye_openness, models.gaze)) {
            Gaze::log_error("GazeServer_StartProcessing_FailedWebModelInit");
            return false;
        }
        web_models_initialized = true;
    }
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
#else
    while (!pending_web_results.empty()) {
        web_frame_pool.release(pending_web_results.front());
        pending_web_results.pop_front();
    }
    if (web_binding.is_valid()) {
        web_binding->reset_worker();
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
#else
    while (!pending_web_results.empty()) {
        web_frame_pool.release(pending_web_results.front());
        pending_web_results.pop_front();
    }
    if (web_binding.is_valid()) {
        web_binding->reset_worker();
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
#else
    if (!pending_web_results.empty()) {
        Gaze::GazeFrameData *completed_data = pending_web_results.front();
        pending_web_results.pop_front();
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
#else
    if (active_read_data) {
        web_frame_pool.release(active_read_data);
    }
#endif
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
#ifndef WEB_ENABLED
    if (!pipeline || pipeline->is_busy() || !p_camera_rid.is_valid() || !vs) {
        return false;
    }
    Gaze::RawFrameLease lease;
    if (!vs->grab_camera_frame_lease(p_camera_rid, lease) || !lease.is_valid()) {
        return false;
    }

    Gaze::GazeFrameData *write_data = pipeline->frame_pool.take();
    if (!write_data) {
        Gaze::log_warning("GazeServer_TriggerProcess_FramePoolExhausted");
        return false;
    }

    const double roll_deg = p_profile.is_valid() ? p_profile->get_camera_roll_deg() : 0.0;
    const int raw_w = lease.view.width;
    int oriented_w = 0;
    int oriented_h = 0;
    Gaze::oriented_frame_size(raw_w, lease.view.height, roll_deg, oriented_w, oriented_h);

    write_data->raw_frame = std::move(lease);
    write_data->camera_width = oriented_w;
    write_data->camera_height = oriented_h;
    write_data->timestamp = write_data->raw_frame.timestamp;

    write_data->camera_focal_length_px = resolve_effective_focal_length(vs, p_camera_rid, p_profile, raw_w);
    write_data->camera_fov_degrees = p_profile.is_valid()
        ? p_profile->get_camera_hfov_deg()
        : vs->camera_get_fov(p_camera_rid);
    write_data->camera_roll_deg = roll_deg;

    write_data->auto_roll_enabled = p_auto_roll_enabled;
    write_data->roll_hint_rad = p_roll_hint_rad;

    const bool debug_req = vs->camera_is_debug_outputs_requested(p_camera_rid);
    const int throttle = active_config.debug_image_throttle_interval >= 1 ? active_config.debug_image_throttle_interval : 1;
    bool capture_debug = false;
    if (debug_req) {
        capture_debug = ((debug_frame_counter++ % static_cast<uint64_t>(throttle)) == 0);
    } else {
        debug_frame_counter = 0;
    }
    write_data->capture_debug_outputs = capture_debug;
    write_data->has_debug_preview = false;
    write_data->has_debug_crops = false;

    GazeFrame *wrapper = static_cast<GazeFrame *>(write_data->userdata);
    if (wrapper) {
        wrapper->set_camera_size(Vector2i(oriented_w, oriented_h));
        if (capture_debug) {
            write_data->left_eye_buffer = wrapper->get_left_eye_buffer_ptr();
            write_data->right_eye_buffer = wrapper->get_right_eye_buffer_ptr();
            wrapper->resize_full_crop(160, 128);
            write_data->full_crop_buffer = wrapper->get_full_crop_buffer_ptr();
            write_data->full_crop_bytes = wrapper->get_full_crop_bytes_size();
        } else {
            write_data->left_eye_buffer = nullptr;
            write_data->right_eye_buffer = nullptr;
            write_data->full_crop_buffer = nullptr;
            write_data->full_crop_bytes = 0;
        }
    }

    pipeline->push_frame_request(write_data);
    return true;
#else
    if (web_binding.is_null()) {
        return false;
    }

    Gaze::RawFrameLease lease;
    const bool has_frame = vs && p_camera_rid.is_valid() && vs->grab_camera_frame_lease(p_camera_rid, lease)
        && lease.is_valid();
    const double roll_deg = p_profile.is_valid() ? p_profile->get_camera_roll_deg() : 0.0;
    const int raw_w = has_frame ? lease.view.width : active_config.desired_camera_width;
    int oriented_w = active_config.desired_camera_width;
    int oriented_h = active_config.desired_camera_height;
    if (has_frame) {
        Gaze::oriented_frame_size(raw_w, lease.view.height, roll_deg, oriented_w, oriented_h);
    }
    const double focal_px = resolve_effective_focal_length(vs, p_camera_rid, p_profile, raw_w);
    const bool debug_req = (vs && p_camera_rid.is_valid()) ? vs->camera_is_debug_outputs_requested(p_camera_rid) : false;

    web_binding->set_flags(
        focal_px,
        roll_deg,
        p_auto_roll_enabled,
        p_roll_hint_rad,
        debug_req,
        active_config.debug_preview_width,
        active_config.debug_preview_height,
        active_config.debug_image_throttle_interval
    );

    if (!has_frame || !web_binding->is_worker_ready() || web_binding->is_worker_busy()) {
        return false;
    }
    return web_binding->submit_raw_frame(lease.view, lease.timestamp);
#endif
}

#ifdef WEB_ENABLED
bool GazePipelineRunner::enqueue_web_result(
    double p_timestamp,
    const float *p_packet_128,
    const uint8_t *p_left_eye_rgb,
    const uint8_t *p_right_eye_rgb
) {
    if (!p_packet_128) {
        return false;
    }
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    Gaze::GazeFrameData *slot = web_frame_pool.take();
    if (!slot && !pending_web_results.empty()) {
        slot = pending_web_results.front();
        pending_web_results.pop_front();
    }
    if (!slot) {
        return false;
    }
    unpack_web_packet(p_timestamp, p_packet_128, p_left_eye_rgb, p_right_eye_rgb, slot);
    pending_web_results.push_back(slot);
    return true;
}
#endif

Dictionary GazePipelineRunner::get_pipeline_stage_timings(RID p_camera_rid) const {
    Dictionary d;
    std::lock_guard<std::mutex> lock(lifecycle_mutex);

    double readback_ms = 0.0;
    VisionServer *vs = VisionServer::get_singleton();
    if (vs && p_camera_rid.is_valid()) {
        readback_ms = vs->camera_get_last_readback_ms(p_camera_rid);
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

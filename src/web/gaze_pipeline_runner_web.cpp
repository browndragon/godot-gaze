#include "../godot/gaze_pipeline_runner_internal.hpp"
#include "../godot/gaze_server.hpp"
#include "../core/raw_frame_sampler.hpp"
#include "web_binding_state.hpp"
#include "web_packet_abi.hpp"

#include <cstring>
#include <deque>
#include <mutex>

namespace godot {

namespace {

void unpack_web_packet(
    double p_timestamp,
    const float *p,
    const uint8_t *p_left_eye_rgb,
    const uint8_t *p_right_eye_rgb,
    Gaze::GazeFrameData *slot
) {
    using namespace Gaze::WebABI;
    slot->timestamp = p_timestamp;
    slot->face_detected = (p[FACE_DETECTED] > 0.5f);
    slot->gaze_success = (p[GAZE_SUCCESS] > 0.5f);
    slot->tracking_mode = (p[TRACKING_MODE] > 0.5f)
        ? Gaze::PipelineTrackingMode::TRACKING
        : Gaze::PipelineTrackingMode::SEEKING;
    slot->camera_width = static_cast<int>(p[CAMERA_WIDTH]);
    slot->camera_height = static_cast<int>(p[CAMERA_HEIGHT]);
    slot->roll_hint_rad = p[ROLL_HINT_RAD];
    slot->left_eye_openness = p[LEFT_EYE_OPENNESS];
    slot->right_eye_openness = p[RIGHT_EYE_OPENNESS];
    slot->face_score = p[FACE_SCORE];
    slot->landmark_rmse_px = p[LANDMARK_RMSE_PX];
    slot->landmark_quality = p[LANDMARK_QUALITY];

    if (slot->face_detected) {
        auto &b = slot->head_transform.basis;
        b.x = Gaze::GodotCameraVector3(p[HEAD_BASIS_XX + 0], p[HEAD_BASIS_XX + 1], p[HEAD_BASIS_XX + 2]);
        b.y = Gaze::GodotCameraVector3(p[HEAD_BASIS_XX + 3], p[HEAD_BASIS_XX + 4], p[HEAD_BASIS_XX + 5]);
        b.z = Gaze::GodotCameraVector3(p[HEAD_BASIS_XX + 6], p[HEAD_BASIS_XX + 7], p[HEAD_BASIS_XX + 8]);
        slot->head_transform.origin = Gaze::GodotCameraVector3(
            p[HEAD_TRANSLATION_X + 0], p[HEAD_TRANSLATION_X + 1], p[HEAD_TRANSLATION_X + 2]
        );
        slot->head_translation = slot->head_transform.origin;
        slot->head_rotation = Gaze::SpacedVector3<Gaze::Space::GodotCameraEuler>(
            p[HEAD_ROTATION_X + 0], p[HEAD_ROTATION_X + 1], p[HEAD_ROTATION_X + 2]
        );
        slot->gaze_origin = Gaze::GodotCameraVector3(
            p[GAZE_ORIGIN_X + 0], p[GAZE_ORIGIN_X + 1], p[GAZE_ORIGIN_X + 2]
        );
        slot->gaze_direction = Gaze::GodotCameraVector3(
            p[GAZE_DIRECTION_X + 0], p[GAZE_DIRECTION_X + 1], p[GAZE_DIRECTION_X + 2]
        );
        slot->face_bbox_cam = Gaze::GazeRect(
            p[FACE_BBOX_X + 0], p[FACE_BBOX_X + 1], p[FACE_BBOX_X + 2], p[FACE_BBOX_X + 3]
        );
        for (int k = 0; k < 8; ++k) {
            slot->face_obb_cam_px[k] = p[FACE_OBB_BASE + k];
        }
        slot->has_landmarks_2d = true;
        for (int k = 0; k < 70; ++k) {
            slot->landmarks_2d_px[k] = p[LANDMARKS_2D_BASE + k];
        }
    } else {
        slot->has_landmarks_2d = false;
        slot->face_bbox_cam = Gaze::GazeRect();
        std::memset(slot->face_obb_cam_px, 0, sizeof(slot->face_obb_cam_px));
        std::memset(slot->landmarks_2d_px, 0, sizeof(slot->landmarks_2d_px));
    }

    slot->timings.roll_prewarp_ms = p[TIMING_ROLL_PREWARP_MS];
    slot->timings.face_yunet_ms = p[TIMING_FACE_YUNET_MS];
    slot->timings.landmark_adas_ms = p[TIMING_LANDMARK_ADAS_MS];
    slot->timings.pnp_solve_ms = p[TIMING_PNP_SOLVE_MS];
    slot->timings.eye_crop_warp_ms = p[TIMING_EYE_CROP_WARP_MS];
    slot->timings.eye_state_ms = p[TIMING_EYE_STATE_MS];
    slot->timings.gaze_direction_ms = p[TIMING_GAZE_DIRECTION_MS];
    slot->timings.unroll_ms = p[TIMING_UNROLL_MS];
    slot->timings.total_pipeline_ms = p[TIMING_TOTAL_MS];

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

class WebPipelineImpl final : public GazePipelineRunner::Impl {
private:
    Ref<WebBindingState> web_binding;
    Gaze::Concurrency::Pool<Gaze::GazeFrameData, 3> web_frame_pool;
    std::deque<Gaze::GazeFrameData *> pending_web_results;
    std::mutex queue_mutex;
    bool web_models_initialized = false;

    void ensure_binding() {
        if (web_binding.is_null()) {
            web_binding.instantiate();
        }
        web_binding->set_result_handler([this](const WebResultPayload &payload) {
            if (!payload.has_packet) {
                return;
            }
            const uint8_t *left_ptr = payload.left_eye_rgb.empty() ? nullptr : payload.left_eye_rgb.data();
            const uint8_t *right_ptr = payload.right_eye_rgb.empty() ? nullptr : payload.right_eye_rgb.data();
            enqueue_web_result(payload.timestamp, payload.packet, left_ptr, right_ptr);

            if (!payload.preview_rgb.empty() && payload.preview_w > 0 && payload.preview_h > 0) {
                GazeServer *gs = GazeServer::get_singleton();
                VisionServer *vs = VisionServer::get_singleton();
                RID cam_rid = gs ? gs->get_camera_vision_rid() : RID();
                if (vs && cam_rid.is_valid()) {
                    vs->update_preview_rgb(cam_rid, payload.preview_rgb.data(), payload.preview_w, payload.preview_h);
                }
            }
        });
    }

    void clear_pending_locked() {
        while (!pending_web_results.empty()) {
            web_frame_pool.release(pending_web_results.front());
            pending_web_results.pop_front();
        }
    }

    bool enqueue_web_result(
        double p_timestamp,
        const float *p_packet_128,
        const uint8_t *p_left_eye_rgb,
        const uint8_t *p_right_eye_rgb
    ) {
        if (!p_packet_128) {
            return false;
        }
        std::lock_guard<std::mutex> lock(queue_mutex);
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

public:
    void init_wrappers() override {
        attach_pool_wrappers(web_frame_pool);
        ensure_binding();
    }

    void destroy_wrappers(Gaze::GazeFrameData *&active_read_data) override {
        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            clear_pending_locked();
        }
        free_pool_wrappers(web_frame_pool, active_read_data);
        if (web_binding.is_valid()) {
            web_binding->set_result_handler({});
            web_binding->cleanup();
            web_binding.unref();
        }
        web_models_initialized = false;
    }

    bool start_processing(const Gaze::PipelineConfig & /*config*/) override {
        ensure_binding();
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
        return true;
    }

    void on_camera_start_failed() override {}

    void stop_processing() override {
        clear_work_queue();
    }

    void clear_work_queue() override {
        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            clear_pending_locked();
        }
        if (web_binding.is_valid()) {
            web_binding->reset_worker();
        }
    }

    void on_config_updated(const Gaze::PipelineConfig & /*config*/) override {}

    Gaze::GazeFrameData *pop_completed_result() override {
        std::lock_guard<std::mutex> lock(queue_mutex);
        if (!pending_web_results.empty()) {
            Gaze::GazeFrameData *completed_data = pending_web_results.front();
            pending_web_results.pop_front();
            return completed_data;
        }
        return nullptr;
    }

    void release_read_data(Gaze::GazeFrameData *data) override {
        if (data) {
            web_frame_pool.release(data);
        }
    }

    bool submit_camera_frame(
        VisionServer *vs,
        RID p_camera_rid,
        const Ref<GazeDeviceProfile> &p_profile,
        const Gaze::PipelineConfig &config,
        bool p_auto_roll_enabled,
        float p_roll_hint_rad
    ) override {
        if (web_binding.is_null()) {
            return false;
        }

        Gaze::RawFrameLease lease;
        const bool has_frame = vs && p_camera_rid.is_valid() && vs->grab_camera_frame_lease(p_camera_rid, lease)
            && lease.is_valid();
        const double roll_deg = p_profile.is_valid() ? p_profile->get_camera_roll_deg() : 0.0;
        const int raw_w = has_frame ? lease.view.width : config.desired_camera_width;
        const double focal_px = resolve_effective_focal_length(vs, p_camera_rid, p_profile, raw_w);
        const bool debug_req = (vs && p_camera_rid.is_valid()) ? vs->camera_is_debug_outputs_requested(p_camera_rid) : false;

        web_binding->set_flags(
            focal_px,
            roll_deg,
            p_auto_roll_enabled,
            p_roll_hint_rad,
            debug_req,
            config.debug_preview_width,
            config.debug_preview_height,
            config.debug_image_throttle_interval,
            config.roll_hint_hysteresis_deg,
            config.tracking_roi_lm_ratio_min,
            config.tracking_roi_lm_ratio_max
        );

        if (!has_frame || !web_binding->is_worker_ready() || web_binding->is_worker_busy()) {
            return false;
        }
        return web_binding->submit_raw_frame(lease.view, lease.timestamp);
    }
};

} // namespace

std::unique_ptr<GazePipelineRunner::Impl> create_pipeline_runner_impl() {
    return std::make_unique<WebPipelineImpl>();
}

} // namespace godot

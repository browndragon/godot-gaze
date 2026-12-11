#include "gaze_pipeline_runner_internal.hpp"
#include "../core/raw_frame_sampler.hpp"
#include "../native/gaze_tracking_pipeline.hpp"

#include <utility>

namespace godot {

namespace {

class NativePipelineImpl final : public GazePipelineRunner::Impl {
private:
    std::shared_ptr<Gaze::GazeTrackingPipeline> pipeline;
    uint64_t debug_frame_counter = 0;

public:
    NativePipelineImpl()
        : pipeline(std::make_shared<Gaze::GazeTrackingPipeline>()) {
    }

    void init_wrappers() override {
        if (pipeline) {
            pipeline->for_each_frame_slot([](Gaze::GazeFrameData *data) {
                if (data && !data->userdata) {
                    data->userdata = memnew(GazeFrame);
                }
            });
        }
    }

    void destroy_wrappers(Gaze::GazeFrameData *&active_read_data) override {
        if (pipeline) {
            if (active_read_data) {
                pipeline->release_frame_slot(active_read_data);
                active_read_data = nullptr;
            }
            pipeline->for_each_frame_slot([](Gaze::GazeFrameData *data) {
                if (data && data->userdata) {
                    GazeFrame *wrapper = static_cast<GazeFrame *>(data->userdata);
                    memdelete(wrapper);
                    data->userdata = nullptr;
                }
            });
            pipeline.reset();
        }
    }

    bool start_processing(const Gaze::PipelineConfig &config) override {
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
        pipeline->set_config(config);
        pipeline->start();
        return true;
    }

    void on_camera_start_failed() override {
        if (pipeline) {
            pipeline->stop();
        }
    }

    void stop_processing() override {
        if (pipeline) {
            Gaze::log_info(2, "GazeServer_StopProcessing_PipelineStop_Began");
            pipeline->stop();
            Gaze::log_info(2, "GazeServer_StopProcessing_PipelineStop_Finished");
        }
    }

    void clear_work_queue() override {
        if (pipeline) {
            pipeline->clear_work_queue();
        }
    }

    void on_config_updated(const Gaze::PipelineConfig &config) override {
        if (pipeline) {
            pipeline->set_config(config);
        }
    }

    Gaze::GazeFrameData *pop_completed_result() override {
        Gaze::GazeFrameData *completed_data = nullptr;
        if (pipeline && pipeline->pop_result(&completed_data)) {
            return completed_data;
        }
        return nullptr;
    }

    void release_read_data(Gaze::GazeFrameData *data) override {
        if (data && pipeline) {
            pipeline->release_frame_slot(data);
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
        if (!pipeline || pipeline->is_busy() || !p_camera_rid.is_valid() || !vs) {
            return false;
        }
        Gaze::RawFrameLease lease;
        if (!vs->grab_camera_frame_lease(p_camera_rid, lease) || !lease.is_valid()) {
            return false;
        }

        Gaze::GazeFrameData *write_data = pipeline->take_frame_slot();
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
        const int throttle = config.debug_image_throttle_interval >= 1 ? config.debug_image_throttle_interval : 1;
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
            } else {
                write_data->left_eye_buffer = nullptr;
                write_data->right_eye_buffer = nullptr;
            }
        }

        pipeline->push_frame_request(write_data);
        return true;
    }
};

} // namespace

std::unique_ptr<GazePipelineRunner::Impl> create_pipeline_runner_impl() {
    return std::make_unique<NativePipelineImpl>();
}

} // namespace godot

#pragma once

#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/rid.hpp>

#include "../core/concurrency/pool.hpp"
#include "../core/gaze_frame_data.hpp"
#include "../core/pipeline_config.hpp"
#include "gaze_device_profile.hpp"
#include "gaze_pipeline_config.hpp"

#ifdef WEB_ENABLED
#include "web_binding_state.hpp"
#include <deque>
#endif

#include <cstdint>
#include <memory>
#include <mutex>

namespace Gaze {
class GazeTrackingPipeline;
}

namespace godot {

class GazePipelineRunner {
private:
    mutable std::mutex lifecycle_mutex;

#ifndef WEB_ENABLED
    std::shared_ptr<Gaze::GazeTrackingPipeline> pipeline;
#else
    Ref<WebBindingState> web_binding;
    Gaze::Pool<Gaze::GazeFrameData, 3> web_frame_pool;
    std::deque<Gaze::GazeFrameData *> pending_web_results;
    bool web_models_initialized = false;
    bool web_crop_requested = false;
#endif
    Gaze::GazeFrameData *active_read_data = nullptr;
    Gaze::PipelineConfig active_config;
    Ref<GazePipelineConfig> pipeline_config_resource;
    int active_trackers = 0;

    bool start_processing_locked(RID p_camera_rid);
    void stop_processing_locked(RID p_camera_rid);

public:
    GazePipelineRunner();
    ~GazePipelineRunner() = default;

    GazePipelineRunner(const GazePipelineRunner &) = delete;
    GazePipelineRunner &operator=(const GazePipelineRunner &) = delete;

    void init_from_settings();
    void destroy_pool_wrappers();

    bool start_processing(RID p_camera_rid);
    void stop_processing(RID p_camera_rid);

    // Returns true on 0 -> 1 transition.
    bool start_tracking(RID p_camera_rid);
    void stop_tracking(bool p_immediate, RID p_camera_rid, bool &r_should_defer_check);
    bool deferred_stop_check(RID p_camera_rid);

    bool is_tracking_active() const;
    int get_active_tracker_count() const;
    void reset_trackers_to_zero();
    void clear_work_queue();

    void set_pipeline_config(const Ref<GazePipelineConfig> &p_config);
    Ref<GazePipelineConfig> get_pipeline_config() const;
    Gaze::PipelineConfig get_active_config() const;

    Gaze::GazeFrameData *pop_completed_result();
    void swap_active_read_data(Gaze::GazeFrameData *p_new_data);

    bool submit_camera_frame(
        RID p_camera_rid,
        const Ref<GazeDeviceProfile> &p_profile,
        bool p_auto_roll_enabled,
        float p_roll_hint_rad
    );

#ifdef WEB_ENABLED
    bool enqueue_web_result(
        double p_timestamp,
        const float *p_packet_128,
        const uint8_t *p_left_eye_bgr,
        const uint8_t *p_right_eye_bgr
    );
    void set_web_crop_requested(bool p_requested);
#endif

    Dictionary get_pipeline_stage_timings(RID p_camera_rid) const;
};

} // namespace godot

#pragma once

#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/rid.hpp>

#include "../core/gaze_frame_data.hpp"
#include "../core/pipeline_config.hpp"
#include "gaze_device_profile.hpp"
#include "gaze_pipeline_config.hpp"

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
    Gaze::GazeFrameData *active_read_data = nullptr;
#endif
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

    // Returns true on 0 -> 1 transition. Sets r_started_or_active true if processing is running.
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

    Dictionary get_pipeline_stage_timings(RID p_camera_rid) const;
};

} // namespace godot

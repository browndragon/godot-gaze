#pragma once

#include "../core/concurrency/pool.hpp"
#include "../core/gaze_frame_data.hpp"
#include "../core/log.hpp"
#include "../core/pipeline_config.hpp"
#include "gaze_device_profile.hpp"
#include "gaze_frame.hpp"
#include "gaze_pipeline_runner.hpp"
#include "vision_server.hpp"

#include <godot_cpp/variant/rid.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace godot {

struct LoadedModelBuffers {
    std::vector<uint8_t> face_detector;
    std::vector<uint8_t> eye_openness;
    std::vector<uint8_t> gaze;
    std::vector<uint8_t> landmarks;
};

template <size_t N>
inline void attach_pool_wrappers(Gaze::Concurrency::Pool<Gaze::GazeFrameData, N> &pool) {
    for (size_t i = 0; i < pool.size; ++i) {
        Gaze::GazeFrameData *data = pool.get(i);
        if (data && !data->userdata) {
            data->userdata = memnew(GazeFrame);
        }
    }
}

template <size_t N>
inline void free_pool_wrappers(
    Gaze::Concurrency::Pool<Gaze::GazeFrameData, N> &pool,
    Gaze::GazeFrameData *&active_read
) {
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

bool load_four_ort_models(LoadedModelBuffers &out);

double resolve_effective_focal_length(
    VisionServer *vs,
    RID p_camera_rid,
    const Ref<GazeDeviceProfile> &p_profile,
    int p_frame_width
);

struct GazePipelineRunner::Impl {
    virtual ~Impl() = default;

    virtual void init_wrappers() = 0;
    virtual void destroy_wrappers(Gaze::GazeFrameData *&active_read_data) = 0;
    virtual bool start_processing(const Gaze::PipelineConfig &config) = 0;
    virtual void on_camera_start_failed() = 0;
    virtual void stop_processing() = 0;
    virtual void clear_work_queue() = 0;
    virtual void on_config_updated(const Gaze::PipelineConfig &config) = 0;
    virtual Gaze::GazeFrameData *pop_completed_result() = 0;
    virtual void release_read_data(Gaze::GazeFrameData *data) = 0;
    virtual bool submit_camera_frame(
        VisionServer *vs,
        RID p_camera_rid,
        const Ref<GazeDeviceProfile> &p_profile,
        const Gaze::PipelineConfig &config,
        bool p_auto_roll_enabled,
        float p_roll_hint_rad
    ) = 0;
};

std::unique_ptr<GazePipelineRunner::Impl> create_pipeline_runner_impl();

} // namespace godot

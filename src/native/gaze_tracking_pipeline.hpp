#pragma once

#include "../core/camera_interface.hpp"
#include "../core/pipeline_config.hpp"
#include "../core/concurrency/atomic_mailbox.hpp"
#include "../core/concurrency/pool.hpp"
#include "../core/gaze_frame_data.hpp"
#include "../core/gaze_pipeline_core.hpp"
#include "ort_yunet_detector.hpp"
#include "ort_landmark_model.hpp"
#include "ort_eye_state_model.hpp"
#include "ort_gaze_model.hpp"
#include <memory>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <vector>

namespace Gaze
{

    class GazeTrackingPipeline
    {
    private:
        std::unique_ptr<ORTYuNetDetector> face_detector;
        std::unique_ptr<ORTLandmarkModel> landmark_model;
        std::unique_ptr<ORTEyeStateModel> eye_state_model;
        std::unique_ptr<ORTGazeModel> gaze_estimator;

        GazePipelineCore core;

        std::thread worker_thread;
        std::atomic<bool> thread_running{false};
        mutable std::recursive_mutex state_mutex;
        std::condition_variable worker_cv;
        std::mutex worker_mutex;
        std::mutex lifecycle_mutex;
        bool frame_pending = false;

        Concurrency::AtomicMailbox<GazeFrameData *> request_mailbox;
        Concurrency::AtomicMailbox<GazeFrameData *> results_mailbox;
        Concurrency::Pool<GazeFrameData, 3> frame_pool;
        PipelineConfig active_config;
        std::atomic<bool> initialized{false};
        bool config_dirty = false;
        std::atomic<bool> worker_busy{false};
        std::atomic<uint64_t> work_epoch{1};
        int stats_count = 0;

        void _release_frame_slot(GazeFrameData *ptr, const char *context);
        void _drain_mailboxes();
        bool _finalize_initialize();
        void _worker_loop();

    public:
        GazeTrackingPipeline() = default;
        ~GazeTrackingPipeline();

        static constexpr size_t frame_pool_size() { return Concurrency::Pool<GazeFrameData, 3>::size; }
        GazeFrameData *take_frame_slot() { return frame_pool.take(); }
        bool release_frame_slot(GazeFrameData *slot) { return frame_pool.release(slot); }
        template <typename Fn>
        void for_each_frame_slot(Fn &&fn)
        {
            for (size_t i = 0; i < frame_pool.size; ++i)
            {
                fn(frame_pool.get(i));
            }
        }

        bool initialize(
            const std::vector<uint8_t> &yunet_model_data,
            const std::vector<uint8_t> &gaze_model_data,
            const std::vector<uint8_t> &eye_openness_model_data,
            const std::vector<uint8_t> &landmark_model_data);
        bool initialize(
            const std::string &yunet_model_path,
            const std::string &gaze_model_path,
            const std::string &eye_openness_model_path,
            const std::string &landmark_model_path);
        void start();
        void stop();

        void process_frame_synchronous(GazeFrameData *data);

        void set_config(const PipelineConfig &p_config);
        void push_frame_request(GazeFrameData *p_req);
        bool pop_result(GazeFrameData** out_res);
        void clear_work_queue();
        void reset_tracker()
        {
            std::lock_guard<std::recursive_mutex> lock(state_mutex);
            core.reset_tracker();
        }
        bool is_initialized() const { return initialized.load(std::memory_order_acquire); }
        bool is_busy() const { return worker_busy.load() || request_mailbox.is_pending(); }
    };

} // namespace Gaze

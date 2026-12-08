#include "gaze_tracking_pipeline.hpp"
#include "../core/log.hpp"
#include <chrono>

namespace Gaze
{
    GazeTrackingPipeline::~GazeTrackingPipeline()
    {
        log_info(2, "GazeTrackingPipeline_Destructor_Began");
        stop();
        log_info(2, "GazeTrackingPipeline_Destructor_Finished");
    }

    bool GazeTrackingPipeline::_finalize_initialize()
    {
        gaze_estimator->set_config(active_config);
        core.set_config(active_config);

        bool face_ok = face_detector && face_detector->initialize();
        bool eye_ok = eye_state_model && eye_state_model->initialize();
        bool gaze_ok = gaze_estimator && gaze_estimator->initialize();
        bool landmark_ok = landmark_model && landmark_model->initialize();

        if (face_ok && eye_ok && gaze_ok && landmark_ok)
        {
            core.configure_yunet(face_detector->input_width, face_detector->input_height, face_detector->is_nhwc);
            initialized = true;
            log_info("GazeTrackingPipeline_Initialized");
            return true;
        }

        initialized = false;
        face_detector.reset();
        eye_state_model.reset();
        gaze_estimator.reset();
        landmark_model.reset();
        log_error("GazeTrackingPipeline_InitializeFailed",
                  "face_ok", face_ok,
                  "eye_ok", eye_ok,
                  "gaze_ok", gaze_ok,
                  "landmark_ok", landmark_ok);
        return false;
    }

    bool GazeTrackingPipeline::initialize(
        const std::vector<uint8_t> &yunet_model_data,
        const std::vector<uint8_t> &gaze_model_data,
        const std::vector<uint8_t> &eye_openness_model_data,
        const std::vector<uint8_t> &landmark_model_data)
    {
        std::lock_guard<std::mutex> life_lock(lifecycle_mutex);
        std::lock_guard<std::recursive_mutex> lock(state_mutex);

        initialized = false;
        if (yunet_model_data.empty() || gaze_model_data.empty() ||
            eye_openness_model_data.empty() || landmark_model_data.empty())
        {
            face_detector.reset();
            eye_state_model.reset();
            gaze_estimator.reset();
            landmark_model.reset();
            log_error("GazeTrackingPipeline_InitializeFailed", "reason", "Required model buffer is empty");
            return false;
        }

        face_detector = std::make_unique<ORTYuNetDetector>(yunet_model_data);
        eye_state_model = std::make_unique<ORTEyeStateModel>(eye_openness_model_data);
        gaze_estimator = std::make_unique<ORTGazeModel>(gaze_model_data);
        landmark_model = std::make_unique<ORTLandmarkModel>(landmark_model_data);
        return _finalize_initialize();
    }

    bool GazeTrackingPipeline::initialize(
        const std::string &yunet_model_path,
        const std::string &gaze_model_path,
        const std::string &eye_openness_model_path,
        const std::string &landmark_model_path)
    {
        std::lock_guard<std::mutex> life_lock(lifecycle_mutex);
        std::lock_guard<std::recursive_mutex> lock(state_mutex);

        initialized = false;
        if (yunet_model_path.empty() || gaze_model_path.empty() ||
            eye_openness_model_path.empty() || landmark_model_path.empty())
        {
            face_detector.reset();
            eye_state_model.reset();
            gaze_estimator.reset();
            landmark_model.reset();
            log_error("GazeTrackingPipeline_InitializeFailed", "reason", "Required model path is empty");
            return false;
        }

        face_detector = std::make_unique<ORTYuNetDetector>(yunet_model_path);
        eye_state_model = std::make_unique<ORTEyeStateModel>(eye_openness_model_path);
        gaze_estimator = std::make_unique<ORTGazeModel>(gaze_model_path);
        landmark_model = std::make_unique<ORTLandmarkModel>(landmark_model_path);
        return _finalize_initialize();
    }

    void GazeTrackingPipeline::start()
    {
        std::lock_guard<std::mutex> life_lock(lifecycle_mutex);
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        if (thread_running)
            return;
        if (!initialized)
        {
            log_error("GazeTrackingPipeline_CannotStart_NotInitialized");
            return;
        }

        thread_running = true;
        worker_thread = std::thread(&GazeTrackingPipeline::_worker_loop, this);
        log_info("GazeTrackingPipeline_ThreadStarted");
    }

    void GazeTrackingPipeline::stop()
    {
        log_info(2, "GazeTrackingPipeline_Stop_Began");
        std::lock_guard<std::mutex> life_lock(lifecycle_mutex);
        {
            std::lock_guard<std::recursive_mutex> lock(state_mutex);
            if (!thread_running) {
                log_info(2, "GazeTrackingPipeline_Stop_ThreadNotRunning");
                return;
            }
            thread_running = false;
        }

        log_info(2, "GazeTrackingPipeline_Stop_NotifyWorker");
        {
            std::lock_guard<std::mutex> lock(worker_mutex);
            frame_pending = true;
            worker_cv.notify_one();
        }

        if (worker_thread.joinable())
        {
            log_info(2, "GazeTrackingPipeline_Stop_JoiningWorker");
            worker_thread.join();
            log_info(2, "GazeTrackingPipeline_Stop_WorkerJoined");
        }
        _drain_mailboxes();
        log_info("GazeTrackingPipeline_ThreadStopped");
    }

    void GazeTrackingPipeline::_release_frame_slot(GazeFrameData *ptr, const char *context)
    {
        if (!ptr)
        {
            return;
        }
        ptr->raw_frame.reset();
        if (!frame_pool.release(ptr))
        {
            log_error("GazeTrackingPipeline_PoolReleaseFailed", "context", context);
        }
    }

    void GazeTrackingPipeline::_drain_mailboxes()
    {
        GazeFrameData *req = nullptr;
        if (request_mailbox.take(req))
        {
            _release_frame_slot(req, "drain_request_mailbox");
        }
        GazeFrameData *res = nullptr;
        if (results_mailbox.take(res))
        {
            _release_frame_slot(res, "drain_results_mailbox");
        }
    }

    void GazeTrackingPipeline::set_config(const PipelineConfig &p_config)
    {
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        active_config = p_config;
        core.set_config(p_config);
        config_dirty = true;
    }

    void GazeTrackingPipeline::push_frame_request(GazeFrameData *p_req)
    {
        if (p_req)
        {
            p_req->request_epoch = work_epoch.load(std::memory_order_acquire);
        }
        if (auto evicted = request_mailbox.put(p_req))
        {
            _release_frame_slot(*evicted, "push_frame_request_evict");
        }
        {
            std::lock_guard<std::mutex> lock(worker_mutex);
            frame_pending = true;
            worker_cv.notify_one();
        }
    }

    bool GazeTrackingPipeline::pop_result(GazeFrameData** out_res)
    {
        if (!out_res)
        {
            return false;
        }
        GazeFrameData *res = nullptr;
        if (!results_mailbox.take(res) || !res)
        {
            return false;
        }
        if (res->request_epoch != 0 && res->request_epoch != work_epoch.load(std::memory_order_acquire))
        {
            _release_frame_slot(res, "pop_result_stale_epoch");
            return false;
        }
        *out_res = res;
        return true;
    }

    void GazeTrackingPipeline::clear_work_queue()
    {
        work_epoch.fetch_add(1, std::memory_order_acq_rel);
        _drain_mailboxes();
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        _drain_mailboxes();
        core.reset_tracker();
    }

    void GazeTrackingPipeline::_worker_loop()
    {
        struct WorkerBusyGuard
        {
            std::atomic<bool> &flag;
            explicit WorkerBusyGuard(std::atomic<bool> &p_flag) : flag(p_flag)
            {
                flag.store(true, std::memory_order_release);
            }
            ~WorkerBusyGuard()
            {
                flag.store(false, std::memory_order_release);
            }
        };

        while (thread_running)
        {
            GazeFrameData *data = nullptr;
            {
                std::unique_lock<std::mutex> lock(worker_mutex);
                worker_cv.wait(lock, [this]
                               { return frame_pending || !thread_running; });
                if (!thread_running)
                {
                    break;
                }
                frame_pending = false;
            }

            {
                WorkerBusyGuard busy_guard(worker_busy);
                if (request_mailbox.take(data) && data)
                {
                    if (!thread_running)
                    {
                        _release_frame_slot(data, "worker_loop_shutdown");
                        break;
                    }
                    if (data->request_epoch != 0 && data->request_epoch != work_epoch.load(std::memory_order_acquire))
                    {
                        _release_frame_slot(data, "worker_loop_stale_epoch_pre");
                        continue;
                    }
                    process_frame_synchronous(data);
                    if (data->request_epoch != 0 && data->request_epoch != work_epoch.load(std::memory_order_acquire))
                    {
                        _release_frame_slot(data, "worker_loop_stale_epoch_post");
                    }
                    else if (auto evicted = results_mailbox.put(data))
                    {
                        _release_frame_slot(*evicted, "worker_loop_results_evict");
                    }
                }
            }
        }
    }

    void GazeTrackingPipeline::process_frame_synchronous(GazeFrameData *data)
    {
        if (!data) return;
        struct LeaseResetGuard {
            GazeFrameData *frame = nullptr;
            ~LeaseResetGuard() {
                if (frame) {
                    frame->raw_frame.reset();
                }
            }
        } lease_guard{data};

        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        if (!initialized ||
            (data->request_epoch != 0 && data->request_epoch != work_epoch.load(std::memory_order_acquire)))
        {
            data->face_detected = false;
            data->gaze_success = false;
            return;
        }

        if (config_dirty)
        {
            if (face_detector)
                face_detector->set_config(active_config);
            if (gaze_estimator)
                gaze_estimator->set_config(active_config);
            core.set_config(active_config);
            config_dirty = false;
        }

        const auto start_total = std::chrono::steady_clock::now();

        const auto start_begin = std::chrono::steady_clock::now();
        bool needs_yunet = false;
        const bool was_tracking = (core.get_tracking_mode() == PipelineTrackingMode::TRACKING);
        if (!core.begin_frame(data, needs_yunet))
        {
            data->face_detected = false;
            data->gaze_success = false;
            return;
        }
        const auto end_begin = std::chrono::steady_clock::now();
        data->timings.roll_prewarp_ms = was_tracking ? 0.0 : std::chrono::duration<double, std::milli>(end_begin - start_begin).count();

        data->timings.face_yunet_ms = 0.0;
        data->timings.landmark_adas_ms = 0.0;
        data->timings.pnp_solve_ms = 0.0;
        data->timings.eye_crop_warp_ms = 0.0;
        data->timings.eye_state_ms = 0.0;
        data->timings.gaze_direction_ms = 0.0;
        data->timings.unroll_ms = 0.0;

        auto run_yunet = [&]() -> bool {
            if (!face_detector) return false;
            YuNetResult yunet_res;
            const auto &tensor = core.get_yunet_input_tensor();
            const bool infer_ok = face_detector->infer_from_tensor(
                tensor.data(),
                tensor.size(),
                data->camera_width,
                data->camera_height,
                0.0f,
                core.get_yunet_anchors(),
                yunet_res);
            return core.apply_yunet_result(data, yunet_res, infer_ok);
        };

        const auto start_face = std::chrono::steady_clock::now();
        bool face_ok = needs_yunet ? run_yunet() : data->face_detected;
        const auto end_face = std::chrono::steady_clock::now();
        data->timings.face_yunet_ms = needs_yunet
            ? std::chrono::duration<double, std::milli>(end_face - start_face).count()
            : 0.0;

        OpenCVCameraVector3 rvec(0.0, 0.0, 0.0);
        OpenCVCameraVector3 tvec(0.0, 0.0, 600.0);
        bool pose_ok = false;

        if (face_ok)
        {
            auto run_lm_and_pnp = [&](bool &out_retry_seeking) -> bool {
                GazeRect adj_box;
                const auto start_lm = std::chrono::steady_clock::now();
                std::vector<float> lm_out;
                const bool lm_prep_ok = core.prepare_landmarks(data, adj_box);
                const bool lm_infer_ok = lm_prep_ok && landmark_model &&
                    landmark_model->infer_raw_tensor(core.get_landmark_input_tensor().data(), lm_out);
                const auto end_lm = std::chrono::steady_clock::now();
                data->timings.landmark_adas_ms = std::chrono::duration<double, std::milli>(end_lm - start_lm).count();

                const auto start_pnp = std::chrono::steady_clock::now();
                const bool ok = core.finish_landmarks_and_solve_pose(
                    data,
                    adj_box,
                    lm_infer_ok ? lm_out.data() : nullptr,
                    lm_infer_ok ? lm_out.size() : 0,
                    rvec,
                    tvec,
                    out_retry_seeking);
                const auto end_pnp = std::chrono::steady_clock::now();
                data->timings.pnp_solve_ms = std::chrono::duration<double, std::milli>(end_pnp - start_pnp).count();
                return ok;
            };

            bool retry_seeking = false;
            pose_ok = run_lm_and_pnp(retry_seeking);
            if (!pose_ok && retry_seeking)
            {
                const auto start_face_fb = std::chrono::steady_clock::now();
                face_ok = run_yunet();
                const auto end_face_fb = std::chrono::steady_clock::now();
                data->timings.face_yunet_ms = std::chrono::duration<double, std::milli>(end_face_fb - start_face_fb).count();
                if (face_ok)
                {
                    bool dummy_retry = false;
                    pose_ok = run_lm_and_pnp(dummy_retry);
                }
            }
        }

        if (pose_ok)
        {
            const auto start_crop = std::chrono::steady_clock::now();
            core.prepare_eyes_and_gaze(data, rvec, tvec);
            const auto end_crop = std::chrono::steady_clock::now();
            data->timings.eye_crop_warp_ms = std::chrono::duration<double, std::milli>(end_crop - start_crop).count();

            const auto start_eye = std::chrono::steady_clock::now();
            float left_open = 1.0f;
            float right_open = 1.0f;
            const bool left_eye_ok = eye_state_model && eye_state_model->infer_raw_tensor(core.get_left_eye_32_tensor().data(), left_open);
            const bool right_eye_ok = eye_state_model && eye_state_model->infer_raw_tensor(core.get_right_eye_32_tensor().data(), right_open);
            const auto end_eye = std::chrono::steady_clock::now();
            data->timings.eye_state_ms = std::chrono::duration<double, std::milli>(end_eye - start_eye).count();

            const auto start_gaze = std::chrono::steady_clock::now();
            std::vector<float> gaze_out;
            const bool gaze_ok = gaze_estimator && gaze_estimator->infer_raw_tensors(
                core.get_adas_left_eye_60_tensor().data(),
                core.get_adas_right_eye_60_tensor().data(),
                core.get_head_pose_angles_deg(),
                gaze_out);
            const auto end_gaze = std::chrono::steady_clock::now();
            data->timings.gaze_direction_ms = std::chrono::duration<double, std::milli>(end_gaze - start_gaze).count();

            const auto start_unroll = std::chrono::steady_clock::now();
            core.finish_frame(
                data, rvec, tvec, true,
                left_eye_ok, left_open, right_eye_ok, right_open,
                gaze_ok ? gaze_out.data() : nullptr, gaze_ok ? gaze_out.size() : 0);
            const auto end_unroll = std::chrono::steady_clock::now();
            data->timings.unroll_ms = std::chrono::duration<double, std::milli>(end_unroll - start_unroll).count();
        }
        else
        {
            core.finish_frame(data, rvec, tvec, false, false, 1.0f, false, 1.0f, nullptr, 0);
        }

        const auto end_total = std::chrono::steady_clock::now();
        data->timings.total_pipeline_ms = std::chrono::duration<double, std::milli>(end_total - start_total).count();

        const int verbosity = get_log_verbosity().load(std::memory_order_acquire);
        if (verbosity >= 3 || (verbosity >= 1 && stats_count++ % 30 == 0))
        {
            log_info(verbosity >= 3 ? 3 : 1, "Pipeline_PerformanceStats",
                     "face_ms", data->timings.face_yunet_ms,
                     "gaze_ms", data->timings.gaze_direction_ms,
                     "total_ms", data->timings.total_pipeline_ms,
                     "frame_w", data->camera_width,
                     "frame_h", data->camera_height);
        }
    }

} // namespace Gaze

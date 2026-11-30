#include "gaze_tracking_pipeline.hpp"
#include "../core/cpu_image_warper.hpp"
#include "../core/opencv_space_conversions.hpp"
#include "../core/face_model_geometry.hpp"
#include "../core/math_defs.hpp"
#include "../core/pnp_solver.hpp"
#include "../core/log.hpp"
#include <cstring>
#include <chrono>
#include <fstream>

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

        bool face_ok = face_detector && face_detector->initialize();
        bool eye_ok = eye_state_model && eye_state_model->initialize();
        bool gaze_ok = gaze_estimator && gaze_estimator->initialize();
        bool landmark_ok = landmark_model && landmark_model->initialize();

        if (face_ok && eye_ok && gaze_ok && landmark_ok)
        {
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
        config_dirty = true;
    }

    void GazeTrackingPipeline::push_frame_request(GazeFrameData *p_req)
    {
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
        return results_mailbox.take(*out_res);
    }

    void GazeTrackingPipeline::clear_work_queue()
    {
        _drain_mailboxes();
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        reset_tracker();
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
                    process_frame_synchronous(data);
                    if (auto evicted = results_mailbox.put(data))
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
        std::lock_guard<std::recursive_mutex> lock(state_mutex);
        if (!initialized)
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
            config_dirty = false;
        }

        _stage_0_orient_sensor_frame(data);

        if (data->camera_width != last_frame_w || data->camera_height != last_frame_h)
        {
            reset_face_tracking();
            last_frame_w = data->camera_width;
            last_frame_h = data->camera_height;
        }

        auto start_total = std::chrono::steady_clock::now();

        auto start_roll = std::chrono::steady_clock::now();
        Frame working_frame;
        _stage_1_apply_roll_hint(data, working_frame);
        auto end_roll = std::chrono::steady_clock::now();
        data->timings.roll_prewarp_ms = (tracking_mode == PipelineTrackingMode::TRACKING) ? 0.0 : std::chrono::duration<double, std::milli>(end_roll - start_roll).count();

        auto start_face = std::chrono::steady_clock::now();
        bool face_ok = _stage_2_detect_face_bbox(data, working_frame);
        auto end_face = std::chrono::steady_clock::now();
        data->timings.face_yunet_ms = (data->tracking_mode == PipelineTrackingMode::TRACKING && face_ok) ? 0.0 : std::chrono::duration<double, std::milli>(end_face - start_face).count();

        data->timings.landmark_adas_ms = 0.0;
        data->timings.pnp_solve_ms = 0.0;
        data->timings.eye_crop_warp_ms = 0.0;
        data->timings.eye_state_ms = 0.0;
        data->timings.gaze_direction_ms = 0.0;
        data->timings.unroll_ms = 0.0;

        OpenCVCameraVector3 rvec(0.0, 0.0, 0.0);
        OpenCVCameraVector3 tvec(0.0, 0.0, 600.0);

        if (face_ok)
        {
            auto start_lm = std::chrono::steady_clock::now();
            bool lm_ok = _stage_3_extract_landmarks(data, working_frame);
            auto end_lm = std::chrono::steady_clock::now();
            data->timings.landmark_adas_ms = std::chrono::duration<double, std::milli>(end_lm - start_lm).count();

            bool pose_ok = false;
            if (lm_ok)
            {
                auto start_pnp = std::chrono::steady_clock::now();
                pose_ok = _stage_4_solve_head_pose(data, working_frame, rvec, tvec);
                auto end_pnp = std::chrono::steady_clock::now();
                data->timings.pnp_solve_ms = std::chrono::duration<double, std::milli>(end_pnp - start_pnp).count();

            }

            // Tracking fallback: if tracking failed while in TRACKING mode,
            // reset tracking and re-run YuNet detector on working_frame!
            if (data->tracking_mode == PipelineTrackingMode::TRACKING && (!lm_ok || !pose_ok))
            {
                reset_face_tracking();
                if (std::abs(data->roll_hint_rad) > 1e-4f)
                {
                    Frame raw_f;
                    raw_f.width = data->camera_width;
                    raw_f.height = data->camera_height;
                    raw_f.data = data->camera_raw_bgr.data();
                    raw_f.timestamp = data->timestamp;
                    data->internal_rotated_frame_bgr.resize(raw_f.width * raw_f.height * 3);
                    rotate_image(raw_f.data, raw_f.width, raw_f.height, data->internal_rotated_frame_bgr.data(), +data->roll_hint_rad);
                    working_frame = raw_f;
                    working_frame.data = data->internal_rotated_frame_bgr.data();
                }
                auto start_face_fb = std::chrono::steady_clock::now();
                face_ok = _stage_2_detect_face_bbox(data, working_frame);
                auto end_face_fb = std::chrono::steady_clock::now();
                data->timings.face_yunet_ms = std::chrono::duration<double, std::milli>(end_face_fb - start_face_fb).count();

                if (face_ok)
                {
                    lm_ok = _stage_3_extract_landmarks(data, working_frame);
                    if (lm_ok)
                    {
                        pose_ok = _stage_4_solve_head_pose(data, working_frame, rvec, tvec);

                    }
                }
            }

            if (face_ok && lm_ok && pose_ok)
            {
                auto start_crop = std::chrono::steady_clock::now();
                _stage_5_extract_eye_crops(data, working_frame, rvec, tvec);
                auto end_crop = std::chrono::steady_clock::now();
                data->timings.eye_crop_warp_ms = std::chrono::duration<double, std::milli>(end_crop - start_crop).count();

                auto start_eye = std::chrono::steady_clock::now();
                _stage_6_estimate_eye_state(data);
                auto end_eye = std::chrono::steady_clock::now();
                data->timings.eye_state_ms = std::chrono::duration<double, std::milli>(end_eye - start_eye).count();

                auto start_gaze = std::chrono::steady_clock::now();
                _stage_7_estimate_gaze_direction(data);
                auto end_gaze = std::chrono::steady_clock::now();
                data->timings.gaze_direction_ms = std::chrono::duration<double, std::milli>(end_gaze - start_gaze).count();

                auto start_unroll = std::chrono::steady_clock::now();
                _stage_8_unroll_to_canonical_godot_camera(data);
                auto end_unroll = std::chrono::steady_clock::now();
                data->timings.unroll_ms = std::chrono::duration<double, std::milli>(end_unroll - start_unroll).count();
            }
            else
            {
                data->face_detected = false;
                data->gaze_success = false;
                data->face_score = 0.0f;
            }
        }

        if (data->face_detected && data->has_landmarks_2d && data->internal_landmarks_working_px.size() == 35)
        {
            double focal = (data->camera_focal_length_px > 0.0) ? data->camera_focal_length_px : calculate_default_focal_length(static_cast<double>(working_frame.width));
            double cx = working_frame.width * 0.5;
            double cy = working_frame.height * 0.5;

            // When acquiring face in SEEKING mode, anchor 3D ROI and physical face dimensions in Face Space
            if (data->tracking_mode == PipelineTrackingMode::SEEKING && tvec.z > 50.0)
            {
                float cx_work = data->face_bbox.x + data->face_bbox.width * 0.5f;
                float cy_work = data->face_bbox.y + data->face_bbox.height * 0.5f;
                float w_work = data->face_bbox.width;
                float h_work = data->face_bbox.height;

                auto R = rodrigues_to_basis<Space::OpenCVFaceModel, Space::OpenCVCamera>(rvec);
                OpenCVCameraVector3 p_centroid_cam = R.transform(OpenCVFaceVector3(0.0, 2.0, 40.0)) + tvec;
                double z_face = p_centroid_cam.z;

                OpenCVCameraVector3 p_target_cam((cx_work - cx) * z_face / focal,
                                                (cy_work - cy) * z_face / focal,
                                                z_face);
                roi_anchor_face = R.transposed().transform(p_target_cam - tvec);
                roi_phys_w_mm = static_cast<float>(w_work * z_face / focal);
                roi_phys_h_mm = static_cast<float>(h_work * z_face / focal);
            }

            last_rvec = rvec;
            last_tvec = tvec;
            last_roll_hint_rad = data->roll_hint_rad;
            tracking_mode = PipelineTrackingMode::TRACKING;
            face_found = true;
            data->is_temporal_tracking = (data->tracking_mode == PipelineTrackingMode::TRACKING);
        }
        else
        {
            reset_face_tracking();
        }

        // Update temporal roll filter
        float solved_roll = 0.0f;
        if (data->face_detected)
        {
            solved_roll = static_cast<float>(data->head_rotation.z);
        }
        float conf = std::clamp((data->face_score - 0.20f) / 0.60f, 0.25f, 1.0f);
        roll_filter.update(data->face_detected, solved_roll, conf, data->timestamp);

        auto end_total = std::chrono::steady_clock::now();
        data->timings.total_pipeline_ms = std::chrono::duration<double, std::milli>(end_total - start_total).count();

        int verbosity = get_log_verbosity().load(std::memory_order_acquire);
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

    void GazeTrackingPipeline::_stage_0_orient_sensor_frame(GazeFrameData *data)
    {
        if (!data || data->camera_raw_bgr.empty() || data->camera_width <= 0 || data->camera_height <= 0)
        {
            return;
        }
        int rot = normalize_orthogonal_roll_deg(data->camera_roll_deg);
        if (rot == 0)
        {
            return;
        }
        int out_w = data->camera_width;
        int out_h = data->camera_height;
        rotate_image_orthogonal_bgr(
            data->camera_raw_bgr.data(),
            data->camera_width,
            data->camera_height,
            data->internal_sensor_oriented_bgr,
            rot,
            out_w,
            out_h);
        data->camera_raw_bgr.swap(data->internal_sensor_oriented_bgr);
        data->camera_width = out_w;
        data->camera_height = out_h;
    }

    void GazeTrackingPipeline::_stage_1_apply_roll_hint(GazeFrameData *data, Frame &working_frame)
    {
        if (data->auto_roll_enabled)
        {
            if (std::abs(roll_filter.get_value()) < 1e-4f && std::abs(data->roll_hint_rad) > 1e-4f)
            {
                roll_filter.reset(data->roll_hint_rad);
            }
            data->roll_hint_rad = roll_filter.get_value();
        }
        Frame frame;
        frame.width = data->camera_width;
        frame.height = data->camera_height;
        frame.data = data->camera_raw_bgr.data();
        frame.timestamp = data->timestamp;

        if (tracking_mode == PipelineTrackingMode::TRACKING)
        {
            working_frame = frame;
            return;
        }

        const unsigned char *working_data = frame.data;
        if (std::abs(data->roll_hint_rad) > 1e-4f)
        {
            data->internal_rotated_frame_bgr.resize(frame.width * frame.height * 3);
            rotate_image(frame.data, frame.width, frame.height, data->internal_rotated_frame_bgr.data(), +data->roll_hint_rad);
            working_data = data->internal_rotated_frame_bgr.data();
        }
        working_frame = frame;
        working_frame.data = const_cast<unsigned char *>(working_data);
    }

    bool GazeTrackingPipeline::_stage_2_detect_face_bbox(GazeFrameData *data, const Frame &working_frame)
    {
        if (tracking_mode == PipelineTrackingMode::TRACKING && last_tvec.z > 50.0)
        {
            double focal = (data->camera_focal_length_px > 0.0) ? data->camera_focal_length_px : calculate_default_focal_length(static_cast<double>(working_frame.width));
            double cx = working_frame.width * 0.5;
            double cy = working_frame.height * 0.5;

            // Project Face Space ROI anchor into working camera frame using last solved head pose
            auto R = rodrigues_to_basis<Space::OpenCVFaceModel, Space::OpenCVCamera>(last_rvec);
            OpenCVCameraVector3 p_cam = R.transform(roi_anchor_face) + last_tvec;

            // If the roll hint changed between frames, adjust the projected point
            float d_roll = data->roll_hint_rad - last_roll_hint_rad;
            if (std::abs(d_roll) > 1e-4f)
            {
                float cos_r = std::cos(d_roll);
                float sin_r = std::sin(d_roll);
                double rx = cos_r * p_cam.x - sin_r * p_cam.y;
                double ry = sin_r * p_cam.x + cos_r * p_cam.y;
                p_cam.x = rx;
                p_cam.y = ry;
            }

            if (p_cam.z > 50.0)
            {
                double u_c = (focal * p_cam.x / p_cam.z) + cx;
                double v_c = (focal * p_cam.y / p_cam.z) + cy;
                float box_w = static_cast<float>(roi_phys_w_mm * focal / p_cam.z);
                float box_h = static_cast<float>(roi_phys_h_mm * focal / p_cam.z);

                data->face_bbox = GazeRect(static_cast<float>(u_c - box_w * 0.5),
                                           static_cast<float>(v_c - box_h * 0.5),
                                           box_w, box_h);
                data->face_detected = true;
                data->tracking_mode = PipelineTrackingMode::TRACKING;
                data->is_temporal_tracking = true;
                return true;
            }
            else
            {
                reset_face_tracking();
            }
        }

        data->tracking_mode = PipelineTrackingMode::SEEKING;
        data->is_temporal_tracking = false;
        if (!face_detector) return false;
        YuNetResult yunet_res;
        bool success = face_detector->process_frame(working_frame, yunet_res, 0.0f);
        data->face_detected = success && yunet_res.face_detected;
        if (data->face_detected)
        {
            data->face_bbox = GazeRect(yunet_res.roi_x, yunet_res.roi_y, yunet_res.roi_w, yunet_res.roi_h);
            data->face_score = yunet_res.score;
        }
        else
        {
            data->face_score = 0.0f;
            reset_face_tracking();
        }
        return data->face_detected;
    }

    bool GazeTrackingPipeline::_stage_3_extract_landmarks(GazeFrameData *data, const Frame &working_frame)
    {
        if (!landmark_model || !data->face_detected)
        {
            data->has_landmarks_2d = false;
            return false;
        }

        bool lm_ok = false;
        if (data->tracking_mode == PipelineTrackingMode::TRACKING)
        {
            lm_ok = landmark_model->extract_landmarks_working_space(
                data->camera_raw_bgr.data(), data->camera_width, data->camera_height,
                data->face_bbox, data->internal_landmarks_working_px, data->roll_hint_rad);
        }
        else
        {
            lm_ok = landmark_model->extract_landmarks(
                working_frame.data, working_frame.width, working_frame.height,
                data->face_bbox, data->internal_landmarks_working_px, 0.0f);
        }

        if (lm_ok && data->internal_landmarks_working_px.size() == 35)
        {
            data->has_landmarks_2d = true;
        }
        else
        {
            data->has_landmarks_2d = false;
        }
        return data->has_landmarks_2d;
    }

    bool GazeTrackingPipeline::_stage_4_solve_head_pose(GazeFrameData *data, const Frame &working_frame, OpenCVCameraVector3 &out_rvec, OpenCVCameraVector3 &out_tvec)
    {
        if (!data->has_landmarks_2d || data->internal_landmarks_working_px.size() != 35) return false;
        double focal = (data->camera_focal_length_px > 0.0) ? data->camera_focal_length_px : calculate_default_focal_length(static_cast<double>(working_frame.width));
        double cx = working_frame.width * 0.5;
        double cy = working_frame.height * 0.5;
        static const auto model_35pt = FaceModelGeometry::get_canonical_35pt_model_points();

        double squared_reproj_err = 0.0;
        bool pnp_ok = SQPnPSolver::solve_rvec(model_35pt, data->internal_landmarks_working_px, focal, focal, cx, cy, out_rvec, out_tvec, &squared_reproj_err);
        if (!pnp_ok) return false;

        // Validation bounds: head distance must be realistic webcam distance (100mm to 2500mm)
        if (out_tvec.z < 100.0 || out_tvec.z > 2500.0)
        {
            return false;
        }

        // Compute landmark reprojection error and scale-invariant quality
        data->landmark_rmse_px = static_cast<float>(std::sqrt(std::max(0.0, squared_reproj_err)));
        float face_dim = std::max(data->face_bbox.width, data->face_bbox.height);
        float normalized_rmse = (face_dim > 10.0f) ? (data->landmark_rmse_px / face_dim) : 0.06f;
        data->landmark_quality = std::clamp(1.0f - (normalized_rmse - 0.05f) / 0.15f, 0.0f, 1.0f);

        // In tracking mode, update face_score and check for tracking degradation
        if (data->tracking_mode == PipelineTrackingMode::TRACKING)
        {
            data->face_score = data->landmark_quality;
            if (data->landmark_quality <= 0.0f)
            {
                // normalized_rmse > 0.20 indicates landmarks have lost facial geometry
                reset_face_tracking();
                return false;
            }
        }

        data->head_transform = CoordinateConversions::opencv_pose_to_godot_camera_transform(out_tvec, out_rvec);
        data->head_translation = data->head_transform.origin;
        data->head_rotation = data->head_transform.basis.get_euler_rad();
        return true;
    }

    void GazeTrackingPipeline::_stage_5_extract_eye_crops(GazeFrameData *data, const Frame &working_frame, const OpenCVCameraVector3 &rvec, const OpenCVCameraVector3 &tvec)
    {
        if (!data->has_landmarks_2d || data->internal_landmarks_working_px.size() != 35) return;

        // Landmarks: [0..1] = Image Left eye (Anatomical Right), [2..3] = Image Right eye (Anatomical Left)
        float r_cx = static_cast<float>((data->internal_landmarks_working_px[0].x + data->internal_landmarks_working_px[1].x) * 0.5);
        float r_cy = static_cast<float>((data->internal_landmarks_working_px[0].y + data->internal_landmarks_working_px[1].y) * 0.5);
        float r_dx = static_cast<float>(data->internal_landmarks_working_px[0].x - data->internal_landmarks_working_px[1].x);
        float r_dy = static_cast<float>(data->internal_landmarks_working_px[0].y - data->internal_landmarks_working_px[1].y);
        float r_w = std::sqrt(r_dx * r_dx + r_dy * r_dy);

        float l_cx = static_cast<float>((data->internal_landmarks_working_px[2].x + data->internal_landmarks_working_px[3].x) * 0.5);
        float l_cy = static_cast<float>((data->internal_landmarks_working_px[2].y + data->internal_landmarks_working_px[3].y) * 0.5);
        float l_dx = static_cast<float>(data->internal_landmarks_working_px[2].x - data->internal_landmarks_working_px[3].x);
        float l_dy = static_cast<float>(data->internal_landmarks_working_px[2].y - data->internal_landmarks_working_px[3].y);
        float l_w = std::sqrt(l_dx * l_dx + l_dy * l_dy);

        // Sizing per OpenVINO ADAS specification: scale factor 1.8x based on individual canthi distance
        float r_box_sz = std::max(24.0f, r_w * 1.8f);
        float l_box_sz = std::max(24.0f, l_w * 1.8f);
        data->right_eye_box_sz = r_box_sz;
        data->left_eye_box_sz = l_box_sz;
        data->eye_box_sz = std::max(r_box_sz, l_box_sz);

        data->eye_crops.face_detected = true;
        data->eye_crops.head_pose_translation = tvec;
        data->eye_crops.head_pose_rotation = rvec;

        SpacedBasis<Space::OpenCVFaceModel, Space::OpenCVCamera> head_rot = rodrigues_to_basis<Space::OpenCVFaceModel, Space::OpenCVCamera>(rvec);
        OpenCVCameraVector3 right_eye_cv = head_rot.transform(FaceModelGeometry::get_right_eye_origin_cv()) + tvec;
        OpenCVCameraVector3 left_eye_cv = head_rot.transform(FaceModelGeometry::get_left_eye_origin_cv()) + tvec;
        data->eye_crops.right_eye_center_cam = CoordinateConversions::to_godot_camera(right_eye_cv);
        data->eye_crops.left_eye_center_cam = CoordinateConversions::to_godot_camera(left_eye_cv);

        if (face_found)
        {
            crop_and_resize_bgr_with_unroll(
                data->camera_raw_bgr.data(), data->camera_width, data->camera_height,
                r_cx - r_box_sz * 0.5f, r_cy - r_box_sz * 0.5f, r_box_sz, r_box_sz,
                data->roll_hint_rad,
                data->eye_crops.right_eye_data, 60, 60);

            crop_and_resize_bgr_with_unroll(
                data->camera_raw_bgr.data(), data->camera_width, data->camera_height,
                l_cx - l_box_sz * 0.5f, l_cy - l_box_sz * 0.5f, l_box_sz, l_box_sz,
                data->roll_hint_rad,
                data->eye_crops.left_eye_data, 60, 60);
        }
        else
        {
            crop_and_resize_bgr(working_frame.data, working_frame.width, working_frame.height,
                                r_cx - r_box_sz * 0.5f, r_cy - r_box_sz * 0.5f, r_box_sz, r_box_sz,
                                data->eye_crops.right_eye_data, 60, 60);

            crop_and_resize_bgr(working_frame.data, working_frame.width, working_frame.height,
                                l_cx - l_box_sz * 0.5f, l_cy - l_box_sz * 0.5f, l_box_sz, l_box_sz,
                                data->eye_crops.left_eye_data, 60, 60);
        }

        if (data->left_eye_buffer)
        {
            std::memcpy(data->left_eye_buffer, data->eye_crops.left_eye_data, EYE_CROP_SIZE * EYE_CROP_SIZE * 3);
        }
        if (data->right_eye_buffer)
        {
            std::memcpy(data->right_eye_buffer, data->eye_crops.right_eye_data, EYE_CROP_SIZE * EYE_CROP_SIZE * 3);
        }
        if (data->full_crop_buffer && data->full_crop_bytes >= 160 * 128 * 3)
        {
            crop_and_resize_bgr_to_rgb(data->camera_raw_bgr.data(), data->camera_width, data->camera_height,
                                      data->face_bbox.x, data->face_bbox.y, data->face_bbox.width, data->face_bbox.height,
                                      data->full_crop_buffer, 160, 128);
        }
    }

    void GazeTrackingPipeline::_stage_6_estimate_eye_state(GazeFrameData *data)
    {
        if (!eye_state_model || !data->face_detected) return;
        eye_state_model->estimate_openness(data->eye_crops.left_eye_data, data->left_eye_openness);
        eye_state_model->estimate_openness(data->eye_crops.right_eye_data, data->right_eye_openness);
    }

    void GazeTrackingPipeline::_stage_7_estimate_gaze_direction(GazeFrameData *data)
    {
        if (!gaze_estimator || !data->face_detected)
        {
            data->gaze_success = false;
            return;
        }
        OpenVINOGazeVector3 raw_gaze_dir_openvino;
        bool success = gaze_estimator->estimate_raw_gaze(data->eye_crops, raw_gaze_dir_openvino);
        if (!success)
        {
            data->gaze_success = false;
            return;
        }
        data->gaze_success = true;

        // Raw gaze mapped directly into canonical Hub GodotCameraVector3
        GodotCameraVector3 gaze_hint_rolled = CoordinateConversions::to_godot_camera(raw_gaze_dir_openvino);
        data->gaze_direction = gaze_hint_rolled.normalized();

        // Eye midpoint in hint-rolled GodotCamera space
        data->gaze_origin = (data->eye_crops.right_eye_center_cam + data->eye_crops.left_eye_center_cam) * 0.5;
    }

    void GazeTrackingPipeline::_stage_8_unroll_to_canonical_godot_camera(GazeFrameData *data)
    {
        if (!data->face_detected)
        {
            return;
        }

        // 1. Unroll 3D Head Transform from GodotCameraHintRolled to canonical GodotCamera
        data->head_transform = CoordinateConversions::godot_camera_hint_rolled_to_godot_camera(data->head_transform, -data->roll_hint_rad);
        data->head_translation = data->head_transform.origin;
        data->head_rotation = data->head_transform.basis.get_euler_rad();

        // 2. Unroll 2D Landmarks back to original camera pixel coordinates
        if (data->has_landmarks_2d && data->internal_landmarks_working_px.size() == 35)
        {
            for (size_t i = 0; i < 35; ++i)
            {
                SpacedVector2<Space::GodotCameraWorkingImagePixels> pt = data->internal_landmarks_working_px[i];
                if (std::abs(data->roll_hint_rad) > 1e-4f)
                {
                    pt = rotate_point_2d(pt, -data->roll_hint_rad, data->camera_width, data->camera_height);
                }
                data->landmarks_2d_px[i * 2 + 0] = static_cast<float>(pt.x);
                data->landmarks_2d_px[i * 2 + 1] = static_cast<float>(pt.y);
            }
        }

        // 3. Unroll 3D Gaze Ray and Eye Centers
        if (std::abs(data->roll_hint_rad) > 1e-4f)
        {
            float cos_a = std::cos(-data->roll_hint_rad);
            float sin_a = std::sin(-data->roll_hint_rad);
            SpacedBasis<Space::GodotCamera, Space::GodotCamera> R_roll(
                GodotCameraVector3(cos_a, -sin_a, 0.0),
                GodotCameraVector3(sin_a,  cos_a, 0.0),
                GodotCameraVector3( 0.0,   0.0, 1.0)
            );
            if (data->gaze_success)
            {
                data->gaze_direction = R_roll.transform(data->gaze_direction).normalized();
                data->gaze_origin = R_roll.transform(data->gaze_origin);
            }
            // CRITICAL FIX: Unroll eye crops eye centers so (left + right) * 0.5 == gaze_origin in canonical GodotCamera space!
            data->eye_crops.left_eye_center_cam = R_roll.transform(data->eye_crops.left_eye_center_cam);
            data->eye_crops.right_eye_center_cam = R_roll.transform(data->eye_crops.right_eye_center_cam);
        }

        // 4. Unroll Face Bounding Box to original camera pixel coordinates
        GodotCameraImageVector2 center_work(data->face_bbox.x + data->face_bbox.width * 0.5f,
                                            data->face_bbox.y + data->face_bbox.height * 0.5f);
        GodotCameraImageVector2 center_cam = center_work;
        if (std::abs(data->roll_hint_rad) > 1e-4f)
        {
            center_cam = rotate_point_2d(center_work, -data->roll_hint_rad, data->camera_width, data->camera_height);
        }
        data->face_bbox_cam = GazeRect(center_cam.x - data->face_bbox.width * 0.5f,
                                       center_cam.y - data->face_bbox.height * 0.5f,
                                       data->face_bbox.width,
                                       data->face_bbox.height);

        // 5. Compute Oriented Bounding Box (OBB) corners in camera pixel coordinates
        GodotCameraImageVector2 c_work[4] = {
            GodotCameraImageVector2(data->face_bbox.x, data->face_bbox.y),
            GodotCameraImageVector2(data->face_bbox.x + data->face_bbox.width, data->face_bbox.y),
            GodotCameraImageVector2(data->face_bbox.x + data->face_bbox.width, data->face_bbox.y + data->face_bbox.height),
            GodotCameraImageVector2(data->face_bbox.x, data->face_bbox.y + data->face_bbox.height)
        };
        for (int k = 0; k < 4; ++k)
        {
            GodotCameraImageVector2 pt_cam = c_work[k];
            if (std::abs(data->roll_hint_rad) > 1e-4f)
            {
                pt_cam = rotate_point_2d(pt_cam, -data->roll_hint_rad, data->camera_width, data->camera_height);
            }
            data->face_obb_cam_px[k * 2 + 0] = static_cast<float>(pt_cam.x);
            data->face_obb_cam_px[k * 2 + 1] = static_cast<float>(pt_cam.y);
        }
    }

} // namespace Gaze

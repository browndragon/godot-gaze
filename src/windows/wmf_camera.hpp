/**
 * @file wmf_camera.hpp
 * @brief Windows Media Foundation (WMF) camera capture (Layer 1 - Native)
 */
#pragma once

#include "../core/camera_interface.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace Gaze
{

    class WMFCamera : public CameraInterface
    {
    private:
        int device_id;
        std::vector<unsigned char> frame_buffer;
        std::vector<unsigned char> latest_frame_buffer;
        int latest_width = 0;
        int latest_height = 0;
        double latest_timestamp = 0.0;
        bool has_new_frame = false;

        double start_time = 0.0;
        int target_width = 640;
        int target_height = 480;

        bool m_initialized = false;
        std::atomic<bool> capture_running{false};
        std::thread capture_thread;
        std::mutex frame_mutex;

        void capture_loop(
            std::atomic<bool> *init_done,
            bool *init_success,
            std::mutex *init_mutex,
            std::condition_variable *init_cv
        );

    public:
        WMFCamera(int device = 0);
        virtual ~WMFCamera();

        virtual bool initialize() override;
        virtual void set_resolution(int w, int h) override;
        virtual bool grab_frame(Frame &out_frame) override;
        virtual void release() override;
    };

} // namespace Gaze

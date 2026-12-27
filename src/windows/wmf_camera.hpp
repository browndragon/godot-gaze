/**
 * @file wmf_camera.hpp
 * @brief Windows Media Foundation (WMF) zero-copy IMFSample lease capture (Layer 1 - Native)
 */
#pragma once

#include "../core/camera_interface.hpp"
#include "wmf_camera_layout.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

struct IMFSample;

namespace Gaze {

class WMFCamera : public CameraInterface {
private:
    int device_id = 0;
    IMFSample *latest_sample = nullptr;
    int latest_width = 0;
    int latest_height = 0;
    int32_t latest_stride = 0;
    WmfPixelFormat latest_format = WmfPixelFormat::NV12;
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
        int32_t *init_hr,
        std::mutex *init_mutex,
        std::condition_variable *init_cv
    );

public:
    explicit WMFCamera(int device = 0);
    virtual ~WMFCamera();

    virtual bool initialize() override;
    virtual void set_resolution(int w, int h) override;
    virtual bool grab_frame_lease(RawFrameLease &out_lease) override;
    virtual void release() override;
};

} // namespace Gaze

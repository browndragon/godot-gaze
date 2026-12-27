/**
 * @file v4l2_camera.hpp
 * @brief Direct Linux V4L2 MMAP 4-buffer zero-copy ring camera capture.
 */
#pragma once

#include "../core/camera_interface.hpp"
#include "v4l2_camera_layout.hpp"
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace Gaze {

struct V4L2DeviceState;

class V4L2Camera : public CameraInterface {
private:
    int device_id = 0;
    int target_width = 640;
    int target_height = 480;
    bool m_initialized = false;
    double start_time = 0.0;

    std::atomic<bool> capture_running{false};
    std::thread capture_thread;
    std::shared_ptr<V4L2DeviceState> state;

    void capture_loop(
        std::atomic<bool> *init_done,
        bool *init_success,
        int *init_errno,
        std::mutex *init_mutex,
        std::condition_variable *init_cv
    );

public:
    explicit V4L2Camera(int device = 0);
    virtual ~V4L2Camera();

    virtual bool initialize() override;
    virtual void set_resolution(int w, int h) override;
    virtual bool grab_frame_lease(RawFrameLease &out_lease) override;
    virtual void release() override;
};

} // namespace Gaze

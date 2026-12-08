/**
 * @file ndk_camera.hpp
 * @brief Direct Android Camera2 NDK + AImageReader zero-copy camera capture.
 */
#pragma once

#include "../core/camera_interface.hpp"
#include "ndk_camera_layout.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>

namespace Gaze {

struct AndroidReaderHolder;

class NDKCamera : public CameraInterface {
private:
    int device_id = 0;
    int target_width = 640;
    int target_height = 480;
    bool m_initialized = false;
    std::atomic<bool> shutting_down{false};
    double start_time = 0.0;

    void *camera_manager = nullptr;   // ACameraManager*
    void *camera_device = nullptr;    // ACameraDevice*
    void *capture_session = nullptr;  // ACameraCaptureSession*
    void *capture_request = nullptr;  // ACaptureRequest*
    void *session_output_container = nullptr; // ACaptureSessionOutputContainer*
    void *session_output = nullptr;   // ACaptureSessionOutput*
    void *output_target = nullptr;    // ACameraOutputTarget*
    void *native_window = nullptr;    // ANativeWindow*
    std::shared_ptr<AndroidReaderHolder> reader_holder;

    std::mutex frame_mutex;
    void *latest_image = nullptr;     // AImage*
    double latest_timestamp = 0.0;
    bool has_new_frame = false;

public:
    explicit NDKCamera(int device = 0);
    virtual ~NDKCamera();

    void handle_image_available(void *reader);

    virtual bool initialize() override;
    virtual void set_resolution(int w, int h) override;
    virtual bool grab_frame_lease(RawFrameLease &out_lease) override;
    virtual void release() override;
};

} // namespace Gaze

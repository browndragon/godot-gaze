/**
 * @file avf_camera.hpp
 * @brief Direct Apple AVFoundation + CoreVideo CVPixelBuffer camera capture (macOS & iOS).
 *
 * Pure C++17 header (pimpl hides Objective-C++ runtime types from .cpp callers).
 */
#pragma once

#include "../core/camera_interface.hpp"
#include <memory>

namespace Gaze {

class AVFCamera : public CameraInterface {
public:
    struct Impl;

private:
    std::unique_ptr<Impl> impl;

public:
    explicit AVFCamera(int device = 0);
    virtual ~AVFCamera();

    virtual bool initialize() override;
    virtual void set_resolution(int w, int h) override;
    virtual bool grab_frame_lease(RawFrameLease &out_lease) override;
    virtual void release() override;

#if defined(__APPLE__)
    static bool wrap_cv_pixel_buffer_lease(
        void *cv_pixel_buffer_ref,
        double timestamp,
        RawFrameLease &out_lease
    );
#endif
};

} // namespace Gaze

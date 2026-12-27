/**
 * @file camera_interface.hpp
 * @brief Frame Ingestion Interface (Layer 1)
 *
 * Defines the abstract interface for ingesting frames
 * from hardware camera devices, video files, or mock frame injectors.
 */
#pragma once
#include "camera_permission.hpp"
#include "raw_frame.hpp"
#include <memory>
#include <utility>

namespace Gaze
{

    class CameraInterface
    {
    protected:
        CameraPermissionStateMachine permission_sm;

    public:
        virtual ~CameraInterface() = default;

        // Initializes the capture source (camera device or mock file)
        virtual bool initialize() = 0;

        // Sets the desired camera capture resolution (if supported by the device)
        virtual void set_resolution(int w, int h) {}

        // Grabs the next frame lease. Returns true if successful.
        virtual bool grab_frame_lease(RawFrameLease &out_lease) = 0;

        // Releases the capture source resources
        virtual void release() = 0;

        virtual CameraPermissionStatus get_permission_status() const {
            return permission_sm.get_status();
        }

        virtual void set_permission_callback(CameraPermissionStateMachine::Callback cb) {
            permission_sm.set_on_change(std::move(cb));
        }
    };

    /**
     * @brief Creates the active platform's native camera backend.
     *
     * Implemented cleanly per platform in its dedicated source unit (`avf_camera.mm`,
     * `wmf_camera.cpp`, `v4l2_camera.cpp`, `ndk_camera.cpp`).
     */
    std::unique_ptr<CameraInterface> create_platform_camera(int device_id);

} // namespace Gaze

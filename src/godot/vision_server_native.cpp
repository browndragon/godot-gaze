#ifndef WEB_ENABLED
#include "vision_server.hpp"
#include "../core/log.hpp"
#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/variant/vector3.hpp>
#include "../core/math_defs.hpp"
#include <cstring>

#if defined(WINDOWS_ENABLED) || defined(_WIN32)
#include "../windows/wmf_camera.hpp"
using NativeCamera = Gaze::WMFCamera;
#elif defined(__APPLE__)
#include "../native/avf_camera.hpp"
using NativeCamera = Gaze::AVFCamera;
#elif defined(__ANDROID__)
#include "../android/ndk_camera.hpp"
using NativeCamera = Gaze::NDKCamera;
#elif defined(__linux__)
#include "../linux/v4l2_camera.hpp"
using NativeCamera = Gaze::V4L2Camera;
#else
#error "Unsupported native camera platform"
#endif

namespace godot {

bool VisionServer::camera_start(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return false;

    if (data->is_active) return true;

    if (data->device_id < 0) {
        Gaze::log_error("VisionServer_InvalidDeviceId", "device_id", data->device_id);
        return false;
    }

    if (!data->camera) {
        data->camera = new NativeCamera(data->device_id);
    }
    data->camera->set_resolution(data->width, data->height);
    
    if (data->camera->initialize()) {
        data->is_active = true;
        Gaze::log_info("VisionServer_CameraStarted", "device_id", data->device_id);
        return true;
    } else {
        Gaze::log_error("VisionServer_CameraStartFailed", "device_id", data->device_id);
        delete data->camera;
        data->camera = nullptr;
        return false;
    }
}

void VisionServer::camera_stop(RID p_camera) {
    Gaze::log_info(2, "VisionServer_CameraStop_Began");
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return;

    if (!data->is_active) {
        Gaze::log_info(2, "VisionServer_CameraStop_NotActive");
        return;
    }

    if (data->camera) {
        Gaze::log_info(2, "VisionServer_CameraStop_CameraRelease_Began");
        data->camera->release();
        Gaze::log_info(2, "VisionServer_CameraStop_CameraRelease_Finished");
        delete data->camera;
        data->camera = nullptr;
    }

    data->is_active = false;
    data->current_texture.unref();
    data->current_image.unref();
    data->mock_frame_bytes.clear();
    data->mock_width = 0;
    data->mock_height = 0;
    data->mock_format = Gaze::PixelFormat::UNKNOWN;
    data->mock_timestamp = 0.0;
    Gaze::log_info("VisionServer_CameraStopped", "device_id", data->device_id);
}

bool VisionServer::grab_camera_frame_lease(RID p_camera, Gaze::RawFrameLease &r_lease) {
    r_lease.reset();
    if (!p_camera.is_valid()) return false;
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data || !data->is_active || !data->camera) {
        return false;
    }

    const bool success = data->camera->grab_frame_lease(r_lease);
    if (success) {
        data->last_readback_ms = 0.0;
    }
    return success;
}

} // namespace godot
#endif

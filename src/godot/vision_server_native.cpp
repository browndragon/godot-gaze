#include "vision_server.hpp"
#include "../core/log.hpp"

namespace godot {

bool VisionServer::camera_start(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) {
        return false;
    }

    if (data->is_active) {
        return true;
    }

    if (data->device_id < 0) {
        Gaze::log_error("VisionServer_InvalidDeviceId", "device_id", data->device_id);
        return false;
    }

    if (!data->camera) {
        data->camera = Gaze::create_platform_camera(data->device_id);
    }
    if (!data->camera) {
        Gaze::log_error("VisionServer_CameraFactoryNull", "device_id", data->device_id);
        return false;
    }
    data->camera->set_resolution(data->width, data->height);
    data->camera->set_permission_callback([this](Gaze::CameraPermissionStatus, Gaze::CameraPermissionStatus next) {
        permission_sm.set_status(next);
    });

    if (data->camera->initialize()) {
        data->is_active = true;
        Gaze::log_info("VisionServer_CameraStarted", "device_id", data->device_id);
        return true;
    }

    Gaze::log_error("VisionServer_CameraStartFailed", "device_id", data->device_id);
    data->camera->set_permission_callback(nullptr);
    data->camera.reset();
    return false;
}

void VisionServer::camera_stop(RID p_camera) {
    Gaze::log_info(2, "VisionServer_CameraStop_Began");
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) {
        return;
    }

    if (!data->is_active) {
        Gaze::log_info(2, "VisionServer_CameraStop_NotActive");
        return;
    }

    if (data->camera) {
        data->camera->set_permission_callback(nullptr);
        Gaze::log_info(2, "VisionServer_CameraStop_CameraRelease_Began");
        data->camera->release();
        Gaze::log_info(2, "VisionServer_CameraStop_CameraRelease_Finished");
        data->camera.reset();
    }

    data->is_active = false;
    data->current_texture.unref();
    data->current_image.unref();
    Gaze::log_info("VisionServer_CameraStopped", "device_id", data->device_id);
}

bool VisionServer::grab_camera_frame_lease(RID p_camera, Gaze::RawFrameLease &r_lease) {
    r_lease.reset();
    if (!p_camera.is_valid()) {
        return false;
    }
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data || !data->is_active || !data->camera) {
        return false;
    }

    return data->camera->grab_frame_lease(r_lease);
}

void VisionServer::on_debug_outputs_requested_changed(bool p_requested) {
    (void)p_requested;
}

} // namespace godot

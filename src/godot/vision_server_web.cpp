#include "vision_server.hpp"
#include "../core/log.hpp"

#ifdef WEB_ENABLED
#include <emscripten.h>
#include <cstring>

namespace godot {

bool VisionServer::camera_start(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, false);

    if (data->is_active) {
        return true;
    }

    if (data->device_id < 0) {
        Gaze::log_error("VisionServer_InvalidDeviceId", "device_id", data->device_id);
        return false;
    }

    const int w = data->width > 0 ? data->width : 640;
    const int h = data->height > 0 ? data->height : 480;

    EM_ASM(
        {
            if (window.gazeBridge && window.gazeBridge.startCamera) {
                window.gazeBridge.startCamera($0 | 0, $1 | 0);
            } else {
                const pendingCam = {};
                pendingCam.width = ($0 | 0);
                pendingCam.height = ($1 | 0);
                window.__gaze_pending_camera = pendingCam;
                if (!document.querySelector('script[data-gaze-bridge="1"]')) {
                    const s = document.createElement("script");
                    s.src = "web/gaze_bridge.js";
                    s.dataset.gazeBridge = "1";
                    document.head.appendChild(s);
                }
            }
        },
        w,
        h
    );

    data->is_active = true;
    Gaze::log_info("VisionServerWeb_CameraStarted");
    return true;
}

void VisionServer::camera_stop(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL(data);

    if (!data->is_active) {
        return;
    }

    EM_ASM({
        delete window.__gaze_pending_camera;
        if (window.gazeBridge && window.gazeBridge.stopCamera) {
            window.gazeBridge.stopCamera();
        }
    });

    data->is_active = false;
    data->current_texture.unref();
    data->current_image.unref();
    data->mock_frame_bytes.clear();
    data->mock_width = 0;
    data->mock_height = 0;
    data->mock_format = Gaze::PixelFormat::UNKNOWN;
    data->mock_timestamp = 0.0;
    Gaze::log_info("VisionServerWeb_CameraStopped");
}

bool VisionServer::grab_camera_frame_lease(RID p_camera, Gaze::RawFrameLease &r_lease) {
    r_lease.reset();
    return false;
}

} // namespace godot
#endif

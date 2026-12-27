#include "../godot/vision_server.hpp"
#include "../core/log.hpp"
#include "web_bridge_helpers.hpp"

#include <emscripten.h>
#include <godot_cpp/classes/java_script_bridge.hpp>
#include <godot_cpp/classes/java_script_object.hpp>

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

    if (permission_sm.get_status() != Gaze::CameraPermissionStatus::GRANTED) {
        permission_sm.begin_prompt();
    }

    EM_ASM(
        {
            if (window.gazeBridge && window.gazeBridge.startCamera) {
                window.gazeBridge.startCamera($0 | 0, $1 | 0);
            } else {
                const pendingCam = {};
                pendingCam.width = ($0 | 0);
                pendingCam.height = ($1 | 0);
                window.__gaze_pending_camera = pendingCam;
            }
        },
        w,
        h
    );
    ensure_web_bridge_script_injected();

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
    Gaze::log_info("VisionServerWeb_CameraStopped");
}

bool VisionServer::grab_camera_frame_lease(RID p_camera, Gaze::RawFrameLease &r_lease) {
    (void)p_camera;
    r_lease.reset();
    return false;
}

void VisionServer::on_debug_outputs_requested_changed(bool p_requested) {
    JavaScriptBridge *js = JavaScriptBridge::get_singleton();
    if (!js) {
        return;
    }
    Ref<JavaScriptObject> window = js->get_interface("window");
    if (!window.is_valid()) {
        return;
    }
    Ref<JavaScriptObject> godotGaze = window->get("godotGaze");
    if (godotGaze.is_valid()) {
        godotGaze->set("debugOutputsRequested", p_requested);
    }
}

} // namespace godot

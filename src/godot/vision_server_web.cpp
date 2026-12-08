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
    data->last_frame = Gaze::Frame();
    data->last_frame_data.clear();
    Gaze::log_info("VisionServerWeb_CameraStopped");
}

bool VisionServer::get_camera_current_frame(RID p_camera, Gaze::Frame &r_frame) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, false);

    if (!data->is_active) {
        return false;
    }
    if (data->last_frame.data == nullptr) {
        return false;
    }

    r_frame = data->last_frame;
    return true;
}

void VisionServer::update_web_preview_rgb(RID p_camera, const uint8_t *p_rgb, int p_width, int p_height) {
    if (!p_camera.is_valid() || !p_rgb || p_width <= 0 || p_height <= 0) {
        return;
    }
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data || !data->is_active || !data->debug_outputs_requested) {
        return;
    }

    const int byte_count = p_width * p_height * 3;
    PackedByteArray img_data;
    img_data.resize(byte_count);
    std::memcpy(img_data.ptrw(), p_rgb, static_cast<size_t>(byte_count));

    Ref<Image> img = Image::create_from_data(p_width, p_height, false, Image::FORMAT_RGB8, img_data);
    data->current_image = img;
    if (data->current_texture.is_null() || data->current_texture->get_size() != img->get_size()) {
        data->current_texture = ImageTexture::create_from_image(img);
    } else {
        data->current_texture->set_image(img);
    }
}

} // namespace godot
#endif

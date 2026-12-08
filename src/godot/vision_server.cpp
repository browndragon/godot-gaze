#include "vision_server.hpp"
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/rd_texture_format.hpp>

#ifdef WEB_ENABLED
#include <godot_cpp/classes/java_script_bridge.hpp>
#include <godot_cpp/classes/java_script_object.hpp>
#endif

#include "../core/log.hpp"
#include "register_types.hpp"

namespace godot {

VisionServer *VisionServer::singleton = nullptr;

VisionServer *VisionServer::get_singleton() {
    if (!singleton) {
        setup_gaze_singletons();
    }
    return singleton;
}

void VisionServer::_bind_methods() {
    ClassDB::bind_method(D_METHOD("camera_create"), &VisionServer::camera_create);
    ClassDB::bind_method(D_METHOD("camera_set_device_id", "camera_rid", "device_id"), &VisionServer::camera_set_device_id);
    ClassDB::bind_method(D_METHOD("camera_get_device_id", "camera_rid"), &VisionServer::camera_get_device_id);
    ClassDB::bind_method(D_METHOD("camera_set_resolution", "camera_rid", "width", "height"), &VisionServer::camera_set_resolution);
    ClassDB::bind_method(D_METHOD("camera_set_focal_length", "camera_rid", "focal_length"), &VisionServer::camera_set_focal_length);
    ClassDB::bind_method(D_METHOD("camera_get_focal_length", "camera_rid"), &VisionServer::camera_get_focal_length);
    ClassDB::bind_method(D_METHOD("camera_set_fov", "camera_rid", "fov"), &VisionServer::camera_set_fov);
    ClassDB::bind_method(D_METHOD("camera_get_fov", "camera_rid"), &VisionServer::camera_get_fov);
    ClassDB::bind_method(D_METHOD("camera_start", "camera_rid"), &VisionServer::camera_start);
    ClassDB::bind_method(D_METHOD("camera_stop", "camera_rid"), &VisionServer::camera_stop);
    ClassDB::bind_method(D_METHOD("get_camera_current_texture", "camera_rid"), &VisionServer::get_camera_current_texture);
    ClassDB::bind_method(D_METHOD("camera_is_active", "camera_rid"), &VisionServer::camera_is_active);
    ClassDB::bind_method(D_METHOD("camera_get_current_image", "camera_rid"), &VisionServer::camera_get_current_image);
    ClassDB::bind_method(D_METHOD("camera_free", "camera_rid"), &VisionServer::camera_free);
    ClassDB::bind_method(D_METHOD("camera_set_debug_outputs_requested", "camera_rid", "requested"), &VisionServer::camera_set_debug_outputs_requested);
    ClassDB::bind_method(D_METHOD("camera_is_debug_outputs_requested", "camera_rid"), &VisionServer::camera_is_debug_outputs_requested);
    ClassDB::bind_method(D_METHOD("get_raw_acceleration"), &VisionServer::get_raw_acceleration);
    ClassDB::bind_method(D_METHOD("get_gravity_vector"), &VisionServer::get_gravity_vector);
}

bool VisionServer::camera_is_active(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, false);
    return data->is_active;
}

VisionServer::VisionServer() {
    if (singleton == nullptr) {
        singleton = this;
    }
}

VisionServer::~VisionServer() {
    Gaze::log_info(2, "VisionServer_Destructor_Began");
    for (RID rid : allocated_cameras) {
        CameraData *data = camera_owner.get_or_null(rid);
        if (data) {
            if (data->camera) {
                Gaze::log_info(2, "VisionServer_Destructor_CameraRelease_Began");
                data->camera->release();
                Gaze::log_info(2, "VisionServer_Destructor_CameraRelease_Finished");
                delete data->camera;
                data->camera = nullptr;
            }
            data->current_texture.unref();
            data->current_image.unref();
            camera_owner.free(rid);
            memdelete(data);
        }
    }
    allocated_cameras.clear();

    if (singleton == this) {
        singleton = nullptr;
    }
    Gaze::log_info(2, "VisionServer_Destructor_Finished");
}

RID VisionServer::camera_create() {
    CameraData *data = memnew(CameraData);
    RID rid = camera_owner.make_rid(data);
    allocated_cameras.push_back(rid);
    return rid;
}

void VisionServer::camera_set_device_id(RID p_camera, int p_device_id) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL(data);
    data->device_id = p_device_id;
}

int VisionServer::camera_get_device_id(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, -1);
    return data->device_id;
}

void VisionServer::camera_set_resolution(RID p_camera, int p_width, int p_height) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL(data);
    data->width = p_width;
    data->height = p_height;
}

void VisionServer::camera_set_focal_length(RID p_camera, double p_focal_length) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL(data);
    data->focal_length = p_focal_length;
}

double VisionServer::camera_get_focal_length(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, -1.0);
    return data->focal_length;
}

void VisionServer::camera_set_fov(RID p_camera, double p_fov) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL(data);
    data->camera_fov = p_fov;
}

double VisionServer::camera_get_fov(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, Gaze::DEFAULT_CAMERA_FOV_DEGREES);
    return data->camera_fov;
}

void VisionServer::camera_set_debug_outputs_requested(RID p_camera, bool p_requested) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL(data);
    if (p_requested) {
        data->debug_outputs_refcount++;
    } else if (data->debug_outputs_refcount > 0) {
        data->debug_outputs_refcount--;
    }
    bool was_requested = data->debug_outputs_requested;
    data->debug_outputs_requested = (data->debug_outputs_refcount > 0);
    if (data->debug_outputs_requested != was_requested) {
#ifdef WEB_ENABLED
        JavaScriptBridge *js = JavaScriptBridge::get_singleton();
        if (js) {
            Ref<JavaScriptObject> window = js->get_interface("window");
            if (window.is_valid()) {
                Ref<JavaScriptObject> godotGaze = window->get("godotGaze");
                if (godotGaze.is_valid()) {
                    godotGaze->set("debugOutputsRequested", data->debug_outputs_requested);
                }
            }
        }
#endif
    }
}

bool VisionServer::camera_is_debug_outputs_requested(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, false);
    return data->debug_outputs_requested;
}

double VisionServer::camera_get_last_readback_ms(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, 0.0);
    return data->last_readback_ms;
}

void VisionServer::camera_free(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (data) {
        camera_stop(p_camera);
        data->current_texture.unref();
        data->current_image.unref();
        camera_owner.free(p_camera);
        memdelete(data);
        for (auto it = allocated_cameras.begin(); it != allocated_cameras.end(); ++it) {
            if (*it == p_camera) {
                allocated_cameras.erase(it);
                break;
            }
        }
    }
}

Ref<Texture2D> VisionServer::get_camera_current_texture(RID p_camera) {
    if (!p_camera.is_valid()) return Ref<Texture2D>();
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return Ref<Texture2D>();
    return data->current_texture;
}

Ref<Image> VisionServer::camera_get_current_image(RID p_camera) {
    if (!p_camera.is_valid()) return Ref<Image>();
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return Ref<Image>();
    return data->current_image;
}

void VisionServer::update_preview_rgb(RID p_camera, const uint8_t *p_rgb, int p_width, int p_height) {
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


// --- MockVisionServer Implementation ---

void MockVisionServer::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_simulated_acceleration", "accel"), &MockVisionServer::set_simulated_acceleration);
    ClassDB::bind_method(D_METHOD("inject_texture", "camera_rid", "texture"), &MockVisionServer::inject_texture);
}

RID MockVisionServer::camera_create() {
    CameraData *data = memnew(CameraData);
    // Device ID -1 represents virtual/fake camera
    data->device_id = -1;
    RID rid = camera_owner.make_rid(data);
    allocated_cameras.push_back(rid);
    return rid;
}

bool MockVisionServer::camera_start(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return false;
    data->is_active = true;
    return true;
}

void MockVisionServer::camera_stop(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return;
    data->is_active = false;
}

Ref<Texture2D> MockVisionServer::get_camera_current_texture(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return Ref<Texture2D>();
    return data->current_texture;
}

Ref<Image> MockVisionServer::camera_get_current_image(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return Ref<Image>();
    return data->current_image;
}

bool MockVisionServer::grab_camera_frame_lease(RID p_camera, Gaze::RawFrameLease &r_lease) {
    r_lease.reset();
    if (!p_camera.is_valid()) return false;
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data || !data->is_active || data->mock_frame_bytes.is_empty() || data->mock_width <= 0 || data->mock_height <= 0) {
        return false;
    }

    struct MockLeaseHolder {
        PackedByteArray bytes;
    };
    auto *holder = new MockLeaseHolder{data->mock_frame_bytes};
    r_lease.view = Gaze::RawFrameView::from_packed_buffer(
        data->mock_format,
        holder->bytes.ptr(),
        static_cast<size_t>(holder->bytes.size()),
        data->mock_width,
        data->mock_height,
        0,
        false
    );
    if (!r_lease.view.is_valid()) {
        delete holder;
        return false;
    }
    r_lease.timestamp = data->mock_timestamp;
    r_lease.native_handle = holder;
    r_lease.release_fn = [](void *handle) {
        delete static_cast<MockLeaseHolder *>(handle);
    };
    return true;
}

void MockVisionServer::inject_texture(RID p_camera, const Ref<Texture2D> &p_texture) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL(data);
    if (!data->is_active || p_texture.is_null()) return;

    Ref<Image> image = p_texture->get_image();
    if (image.is_null() || image->is_empty()) return;

    const Image::Format fmt = image->get_format();
    Gaze::PixelFormat raw_fmt = Gaze::PixelFormat::UNKNOWN;
    Ref<Image> src_img = image;
    if (fmt == Image::FORMAT_RGB8) {
        raw_fmt = Gaze::PixelFormat::RGB8;
    } else if (fmt == Image::FORMAT_RGBA8) {
        raw_fmt = Gaze::PixelFormat::RGBA8;
    } else if (fmt == Image::FORMAT_R8) {
        raw_fmt = Gaze::PixelFormat::R8;
    } else {
        src_img = image->duplicate();
        src_img->convert(Image::FORMAT_RGB8);
        raw_fmt = Gaze::PixelFormat::RGB8;
    }

    data->current_image = src_img;
    data->current_texture = p_texture;
    data->mock_frame_bytes = src_img->get_data();
    data->mock_width = src_img->get_width();
    data->mock_height = src_img->get_height();
    data->mock_format = raw_fmt;

    double ts = 0.0;
    if (Time::get_singleton()) {
        ts = static_cast<double>(Time::get_singleton()->get_ticks_usec()) / 1000000.0;
    }
    if (ts <= data->mock_timestamp) {
        ts = data->mock_timestamp + 1e-6;
    }
    data->mock_timestamp = ts;
}

} // namespace godot

#include "vision_server.hpp"
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/rd_texture_format.hpp>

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
    ClassDB::bind_method(D_METHOD("get_camera_permission_status"), &VisionServer::get_camera_permission_status);

    ADD_SIGNAL(MethodInfo("camera_permission_changed", PropertyInfo(Variant::INT, "status")));
}

int VisionServer::get_camera_permission_status() const {
    return static_cast<int>(permission_sm.get_status());
}

void VisionServer::apply_web_permission_result(bool p_granted, const char *p_error_name) {
    permission_sm.on_web_permission_result(p_granted, p_error_name);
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
    permission_sm.set_on_change([this](Gaze::CameraPermissionStatus prev, Gaze::CameraPermissionStatus next) {
        Gaze::log_info(
            "VisionServer_CameraPermissionChanged",
            "from", Gaze::CameraPermissionStateMachine::status_name(prev),
            "to", Gaze::CameraPermissionStateMachine::status_name(next)
        );
        emit_signal("camera_permission_changed", static_cast<int>(next));
    });
}

VisionServer::~VisionServer() {
    Gaze::log_info(2, "VisionServer_Destructor_Began");
    permission_sm.set_on_change(nullptr);
    for (RID rid : allocated_cameras) {
        CameraData *data = camera_owner.get_or_null(rid);
        if (data) {
            if (data->camera) {
                Gaze::log_info(2, "VisionServer_Destructor_CameraRelease_Began");
                data->camera->release();
                Gaze::log_info(2, "VisionServer_Destructor_CameraRelease_Finished");
                data->camera.reset();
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
        on_debug_outputs_requested_changed(data->debug_outputs_requested);
    }
}

bool VisionServer::camera_is_debug_outputs_requested(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    ERR_FAIL_NULL_V(data, false);
    return data->debug_outputs_requested;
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
    ClassDB::bind_method(D_METHOD("set_simulated_permission_status", "status"), &MockVisionServer::set_simulated_permission_status);
    ClassDB::bind_method(D_METHOD("clear_simulated_permission_status"), &MockVisionServer::clear_simulated_permission_status);
}

void MockVisionServer::set_simulated_permission_status(int p_status) {
    ERR_FAIL_COND_MSG(
        p_status < static_cast<int>(Gaze::CameraPermissionStatus::UNKNOWN) ||
        p_status > static_cast<int>(Gaze::CameraPermissionStatus::TIMED_OUT),
        "MockVisionServer: invalid camera permission status."
    );
    has_simulated_permission_override = true;
    permission_sm.set_status(static_cast<Gaze::CameraPermissionStatus>(p_status));
}

void MockVisionServer::clear_simulated_permission_status() {
    has_simulated_permission_override = false;
    permission_sm.reset();
}

RID MockVisionServer::camera_create() {
    CameraData *data = memnew(CameraData);
    // Device ID -1 represents virtual/fake camera
    data->device_id = -1;
    RID rid = camera_owner.make_rid(data);
    allocated_cameras.push_back(rid);
    mock_states[rid.get_id()] = MockCameraState{};
    return rid;
}

bool MockVisionServer::camera_start(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return false;
    if (has_simulated_permission_override) {
        const auto st = permission_sm.get_status();
        if (st == Gaze::CameraPermissionStatus::DENIED ||
            st == Gaze::CameraPermissionStatus::RESTRICTED ||
            st == Gaze::CameraPermissionStatus::TIMED_OUT) {
            return false;
        }
    } else {
        permission_sm.on_granted();
    }
    data->is_active = true;
    return true;
}

void MockVisionServer::camera_stop(RID p_camera) {
    CameraData *data = camera_owner.get_or_null(p_camera);
    if (!data) return;
    data->is_active = false;
    auto it = mock_states.find(p_camera.get_id());
    if (it != mock_states.end()) {
        it->second.frame_bytes.clear();
        it->second.width = 0;
        it->second.height = 0;
        it->second.format = Gaze::PixelFormat::UNKNOWN;
        it->second.timestamp = 0.0;
    }
}

void MockVisionServer::camera_free(RID p_camera) {
    mock_states.erase(p_camera.get_id());
    VisionServer::camera_free(p_camera);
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
    auto it = mock_states.find(p_camera.get_id());
    if (!data || !data->is_active || it == mock_states.end()) {
        return false;
    }
    const MockCameraState &mock = it->second;
    if (mock.frame_bytes.is_empty() || mock.width <= 0 || mock.height <= 0) {
        return false;
    }

    struct MockLeaseHolder {
        PackedByteArray bytes;
    };
    auto *holder = new MockLeaseHolder{mock.frame_bytes};
    r_lease.view = Gaze::RawFrameView::from_packed_buffer(
        mock.format,
        holder->bytes.ptr(),
        static_cast<size_t>(holder->bytes.size()),
        mock.width,
        mock.height,
        0,
        false
    );
    if (!r_lease.view.is_valid()) {
        delete holder;
        return false;
    }
    r_lease.timestamp = mock.timestamp;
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

    MockCameraState &mock = mock_states[p_camera.get_id()];
    data->current_image = src_img;
    data->current_texture = p_texture;
    mock.frame_bytes = src_img->get_data();
    mock.width = src_img->get_width();
    mock.height = src_img->get_height();
    mock.format = raw_fmt;

    double ts = 0.0;
    if (Time::get_singleton()) {
        ts = static_cast<double>(Time::get_singleton()->get_ticks_usec()) / 1000000.0;
    }
    if (ts <= mock.timestamp) {
        ts = mock.timestamp + 1e-6;
    }
    mock.timestamp = ts;
}

} // namespace godot

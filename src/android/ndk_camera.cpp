#include "ndk_camera.hpp"
#include "../core/log.hpp"

#include <camera/NdkCameraCaptureSession.h>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraError.h>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraMetadata.h>
#include <camera/NdkCaptureRequest.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>

#include <chrono>
#include <climits>
#include <cmath>
#include <vector>

namespace Gaze {

static_assert(ACAMERA_OK == ANDROID_ACAMERA_OK, "ANDROID_ACAMERA_OK ABI mismatch");
static_assert(ACAMERA_ERROR_PERMISSION_DENIED == ANDROID_ACAMERA_ERROR_PERMISSION_DENIED, "ANDROID_ACAMERA_ERROR_PERMISSION_DENIED ABI mismatch");
static_assert(ACAMERA_ERROR_CAMERA_DISABLED == ANDROID_ACAMERA_ERROR_CAMERA_DISABLED, "ANDROID_ACAMERA_ERROR_CAMERA_DISABLED ABI mismatch");

struct AndroidReaderHolder {
    AImageReader *reader = nullptr;
    ~AndroidReaderHolder() {
        if (reader) {
            AImageReader_delete(reader);
            reader = nullptr;
        }
    }
};

namespace {

struct NdkLeaseHolder {
    AImage *image = nullptr;
    std::shared_ptr<AndroidReaderHolder> reader_holder;
};

void release_ndk_lease(void *handle) {
    auto *holder = static_cast<NdkLeaseHolder *>(handle);
    if (!holder) {
        return;
    }
    if (holder->image) {
        AImage_delete(holder->image);
        holder->image = nullptr;
    }
    holder->reader_holder.reset();
    delete holder;
}

void on_image_available_cb(void *context, AImageReader *reader) {
    auto *cam = static_cast<NDKCamera *>(context);
    if (cam) {
        cam->handle_image_available(reader);
    }
}

void on_device_disconnected(void *context, ACameraDevice *device) {
    (void)context;
    (void)device;
    log_warning("NDKCamera_DeviceDisconnected");
}

void on_device_error(void *context, ACameraDevice *device, int error) {
    (void)context;
    (void)device;
    log_error("NDKCamera_DeviceError", "error", error);
}

void on_session_active(void *context, ACameraCaptureSession *session) {
    (void)context;
    (void)session;
}

void on_session_ready(void *context, ACameraCaptureSession *session) {
    (void)context;
    (void)session;
}

void on_session_closed(void *context, ACameraCaptureSession *session) {
    (void)context;
    (void)session;
}

std::string select_android_camera_id(
    ACameraManager *mgr,
    int device_id,
    ACameraMetadata *&out_chars
) {
    out_chars = nullptr;
    ACameraIdList *id_list = nullptr;
    camera_status_t st = ACameraManager_getCameraIdList(mgr, &id_list);
    if (st != ACAMERA_OK || !id_list || id_list->numCameras <= 0) {
        if (id_list) {
            ACameraManager_deleteCameraIdList(id_list);
        }
        return "";
    }

    std::vector<std::string> front_ids;
    std::vector<std::string> all_ids;
    for (int i = 0; i < id_list->numCameras; ++i) {
        const char *cid = id_list->cameraIds[i];
        if (!cid) {
            continue;
        }
        all_ids.emplace_back(cid);
        ACameraMetadata *chars = nullptr;
        if (ACameraManager_getCameraCharacteristics(mgr, cid, &chars) == ACAMERA_OK && chars) {
            ACameraMetadata_const_entry entry{};
            if (ACameraMetadata_getConstEntry(chars, ACAMERA_LENS_FACING, &entry) == ACAMERA_OK &&
                entry.count > 0 && entry.data.u8[0] == ACAMERA_LENS_FACING_FRONT) {
                front_ids.emplace_back(cid);
            }
            ACameraMetadata_free(chars);
        }
    }
    ACameraManager_deleteCameraIdList(id_list);

    const auto &pool = !front_ids.empty() ? front_ids : all_ids;
    if (device_id < 0 || static_cast<size_t>(device_id) >= pool.size()) {
        return "";
    }
    const std::string chosen = pool[static_cast<size_t>(device_id)];
    ACameraManager_getCameraCharacteristics(mgr, chosen.c_str(), &out_chars);
    return chosen;
}

void choose_closest_yuv_size(
    const ACameraMetadata *chars,
    int target_w,
    int target_h,
    int &out_w,
    int &out_h
) {
    out_w = target_w > 0 ? target_w : 640;
    out_h = target_h > 0 ? target_h : 480;
    if (!chars) {
        return;
    }

    ACameraMetadata_const_entry entry{};
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &entry) != ACAMERA_OK) {
        return;
    }

    choose_closest_yuv_size_from_entries(entry.data.i32, entry.count, target_w, target_h, out_w, out_h);
}

} // namespace

NDKCamera::NDKCamera(int device) : device_id(device) {}

NDKCamera::~NDKCamera() {
    release();
}

void NDKCamera::set_resolution(int w, int h) {
    target_width = w;
    target_height = h;
}

void NDKCamera::handle_image_available(void *reader_ptr) {
    if (shutting_down.load()) {
        return;
    }
    auto *reader = static_cast<AImageReader *>(reader_ptr);
    if (!reader) {
        return;
    }
    AImage *img = nullptr;
    const media_status_t st = AImageReader_acquireLatestImage(reader, &img);
    if (st != AMEDIA_OK || !img) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const double ts = std::chrono::duration<double>(now.time_since_epoch()).count() - start_time;

    AImage *evicted = nullptr;
    {
        std::lock_guard<std::mutex> lock(frame_mutex);
        if (shutting_down.load()) {
            evicted = img;
        } else {
            evicted = static_cast<AImage *>(latest_image);
            latest_image = img;
            latest_timestamp = ts;
            has_new_frame = true;
        }
    }
    if (evicted) {
        AImage_delete(evicted);
    }
}

bool NDKCamera::initialize() {
    release();
    shutting_down.store(false);

    log_info("NDKCamera_InitAttempt", "device_id", device_id);
    if (device_id < 0) {
        log_error("NDKCamera_InvalidDeviceId", "device_id", device_id);
        return false;
    }

    ACameraManager *mgr = ACameraManager_create();
    if (!mgr) {
        log_error("NDKCamera_ManagerCreateFailed");
        return false;
    }
    camera_manager = mgr;

    ACameraMetadata *chars = nullptr;
    const std::string camera_id = select_android_camera_id(mgr, device_id, chars);
    if (camera_id.empty()) {
        if (chars) ACameraMetadata_free(chars);
        log_error("NDKCamera_NoCameraAvailable", "device_id", device_id);
        release();
        return false;
    }

    int cap_w = target_width;
    int cap_h = target_height;
    choose_closest_yuv_size(chars, target_width, target_height, cap_w, cap_h);
    if (chars) {
        ACameraMetadata_free(chars);
        chars = nullptr;
    }

    AImageReader *raw_reader = nullptr;
    media_status_t m_st = AImageReader_new(cap_w, cap_h, AIMAGE_FORMAT_YUV_420_888, 4, &raw_reader);
    if (m_st != AMEDIA_OK || !raw_reader) {
        log_error("NDKCamera_ImageReaderCreateFailed", "status", static_cast<int>(m_st));
        release();
        return false;
    }
    auto holder = std::make_shared<AndroidReaderHolder>();
    holder->reader = raw_reader;
    reader_holder = holder;

    AImageReader_ImageListener listener{};
    listener.context = this;
    listener.onImageAvailable = on_image_available_cb;
    m_st = AImageReader_setImageListener(raw_reader, &listener);
    if (m_st != AMEDIA_OK) {
        log_error("NDKCamera_SetListenerFailed", "status", static_cast<int>(m_st));
        release();
        return false;
    }

    ANativeWindow *win = nullptr;
    m_st = AImageReader_getWindow(raw_reader, &win);
    if (m_st != AMEDIA_OK || !win) {
        log_error("NDKCamera_GetWindowFailed", "status", static_cast<int>(m_st));
        release();
        return false;
    }
    native_window = win;

    ACameraDevice_StateCallbacks dev_cbs{};
    dev_cbs.context = this;
    dev_cbs.onDisconnected = on_device_disconnected;
    dev_cbs.onError = on_device_error;

    ACameraDevice *dev = nullptr;
    camera_status_t c_st = ACameraManager_openCamera(mgr, camera_id.c_str(), &dev_cbs, &dev);
    permission_sm.apply_android_open_status(static_cast<int32_t>(c_st));
    if (c_st != ACAMERA_OK || !dev) {
        log_error("NDKCamera_OpenCameraFailed", "camera_id", camera_id, "status", static_cast<int>(c_st));
        release();
        return false;
    }
    camera_device = dev;

    ACaptureSessionOutput *out = nullptr;
    c_st = ACaptureSessionOutput_create(win, &out);
    if (c_st != ACAMERA_OK || !out) {
        log_error("NDKCamera_SessionOutputCreateFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }
    session_output = out;

    ACaptureSessionOutputContainer *container = nullptr;
    c_st = ACaptureSessionOutputContainer_create(&container);
    if (c_st != ACAMERA_OK || !container) {
        log_error("NDKCamera_OutputContainerCreateFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }
    session_output_container = container;

    c_st = ACaptureSessionOutputContainer_add(container, out);
    if (c_st != ACAMERA_OK) {
        log_error("NDKCamera_OutputContainerAddFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }

    ACameraCaptureSession_stateCallbacks sess_cbs{};
    sess_cbs.context = this;
    sess_cbs.onClosed = on_session_closed;
    sess_cbs.onReady = on_session_ready;
    sess_cbs.onActive = on_session_active;

    ACameraCaptureSession *sess = nullptr;
    c_st = ACameraDevice_createCaptureSession(dev, container, &sess_cbs, &sess);
    if (c_st != ACAMERA_OK || !sess) {
        log_error("NDKCamera_CreateCaptureSessionFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }
    capture_session = sess;

    ACaptureRequest *req = nullptr;
    c_st = ACameraDevice_createCaptureRequest(dev, TEMPLATE_PREVIEW, &req);
    if (c_st != ACAMERA_OK || !req) {
        log_error("NDKCamera_CreateCaptureRequestFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }
    capture_request = req;

    ACameraOutputTarget *target = nullptr;
    c_st = ACameraOutputTarget_create(win, &target);
    if (c_st != ACAMERA_OK || !target) {
        log_error("NDKCamera_OutputTargetCreateFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }
    output_target = target;

    c_st = ACaptureRequest_addTarget(req, target);
    if (c_st != ACAMERA_OK) {
        log_error("NDKCamera_AddTargetFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }

    const auto now = std::chrono::steady_clock::now();
    start_time = std::chrono::duration<double>(now.time_since_epoch()).count();

    c_st = ACameraCaptureSession_setRepeatingRequest(sess, nullptr, 1, &req, nullptr);
    if (c_st != ACAMERA_OK) {
        log_error("NDKCamera_SetRepeatingRequestFailed", "status", static_cast<int>(c_st));
        release();
        return false;
    }

    m_initialized = true;
    log_info("NDKCamera_InitSuccess", "camera_id", camera_id, "width", cap_w, "height", cap_h);
    return true;
}

bool NDKCamera::grab_frame_lease(RawFrameLease &out_lease) {
    out_lease.reset();
    if (!m_initialized || !reader_holder) {
        return false;
    }

    AImage *img = nullptr;
    double ts = 0.0;
    {
        std::lock_guard<std::mutex> lock(frame_mutex);
        if (!has_new_frame || !latest_image) {
            return false;
        }
        img = static_cast<AImage *>(latest_image);
        latest_image = nullptr;
        ts = latest_timestamp;
        has_new_frame = false;
    }

    int32_t w = 0;
    int32_t h = 0;
    int32_t num_planes = 0;
    AImage_getWidth(img, &w);
    AImage_getHeight(img, &h);
    AImage_getNumberOfPlanes(img, &num_planes);

    if (num_planes < 3 || w <= 0 || h <= 0) {
        AImage_delete(img);
        return false;
    }

    uint8_t *planes[3] = {nullptr, nullptr, nullptr};
    int len[3] = {0, 0, 0};
    int32_t row_strides[3] = {0, 0, 0};
    int32_t px_strides[3] = {1, 1, 1};

    for (int p = 0; p < 3; ++p) {
        if (AImage_getPlaneData(img, p, &planes[p], &len[p]) != AMEDIA_OK ||
            AImage_getPlaneRowStride(img, p, &row_strides[p]) != AMEDIA_OK ||
            AImage_getPlanePixelStride(img, p, &px_strides[p]) != AMEDIA_OK) {
            AImage_delete(img);
            return false;
        }
    }

    RawFrameView view = build_android_yuv420_view(
        w,
        h,
        planes[0], row_strides[0],
        planes[1], row_strides[1],
        planes[2], row_strides[2],
        px_strides[1],
        ColorRange::VIDEO_BT601,
        false
    );
    if (!view.is_valid()) {
        AImage_delete(img);
        return false;
    }

    auto *holder = new NdkLeaseHolder();
    holder->image = img;
    holder->reader_holder = reader_holder;

    out_lease.view = view;
    out_lease.timestamp = ts;
    out_lease.native_handle = holder;
    out_lease.release_fn = release_ndk_lease;
    return true;
}

void NDKCamera::release() {
    shutting_down.store(true);

    if (reader_holder && reader_holder->reader) {
        AImageReader_ImageListener empty_listener{};
        AImageReader_setImageListener(reader_holder->reader, &empty_listener);
    }
    if (capture_session) {
        auto *sess = static_cast<ACameraCaptureSession *>(capture_session);
        ACameraCaptureSession_stopRepeating(sess);
        ACameraCaptureSession_close(sess);
        capture_session = nullptr;
    }
    if (capture_request) {
        auto *req = static_cast<ACaptureRequest *>(capture_request);
        if (output_target) {
            ACaptureRequest_removeTarget(req, static_cast<ACameraOutputTarget *>(output_target));
        }
        ACaptureRequest_free(req);
        capture_request = nullptr;
    }
    if (output_target) {
        ACameraOutputTarget_free(static_cast<ACameraOutputTarget *>(output_target));
        output_target = nullptr;
    }
    if (session_output_container) {
        auto *container = static_cast<ACaptureSessionOutputContainer *>(session_output_container);
        if (session_output) {
            ACaptureSessionOutputContainer_remove(container, static_cast<ACaptureSessionOutput *>(session_output));
        }
        ACaptureSessionOutputContainer_free(container);
        session_output_container = nullptr;
    }
    if (session_output) {
        ACaptureSessionOutput_free(static_cast<ACaptureSessionOutput *>(session_output));
        session_output = nullptr;
    }
    if (camera_device) {
        ACameraDevice_close(static_cast<ACameraDevice *>(camera_device));
        camera_device = nullptr;
    }

    AImage *leftover = nullptr;
    {
        std::lock_guard<std::mutex> lock(frame_mutex);
        leftover = static_cast<AImage *>(latest_image);
        latest_image = nullptr;
        has_new_frame = false;
    }
    if (leftover) {
        AImage_delete(leftover);
    }

    native_window = nullptr;
    reader_holder.reset();

    if (camera_manager) {
        ACameraManager_delete(static_cast<ACameraManager *>(camera_manager));
        camera_manager = nullptr;
    }

    if (m_initialized) {
        m_initialized = false;
        log_info("NDKCamera_Released", "device_id", device_id);
    }
}

std::unique_ptr<CameraInterface> create_platform_camera(int device_id) {
    return std::make_unique<NDKCamera>(device_id);
}

} // namespace Gaze

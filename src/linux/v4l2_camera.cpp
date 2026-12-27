#include "v4l2_camera.hpp"
#include "../core/log.hpp"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <string>
#include <vector>

namespace Gaze {

struct V4L2MappedSlot {
    void *ptr = MAP_FAILED;
    size_t length = 0;
    size_t bytesused = 0;
    double timestamp = 0.0;
};

struct V4L2DeviceState {
    int fd = -1;
    bool streaming = false;
    int width = 0;
    int height = 0;
    int32_t bytes_per_line = 0;
    V4L2FourCC fourcc = V4L2FourCC::YUYV;
    std::mutex mutex;
    std::vector<V4L2MappedSlot> slots;
    V4L2RingTracker ring;

    ~V4L2DeviceState() {
        stop_and_unmap();
    }

    void stop_and_unmap() {
        if (fd >= 0 && streaming) {
            enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            ioctl(fd, VIDIOC_STREAMOFF, &type);
            streaming = false;
        }
        for (auto &s : slots) {
            if (s.ptr != MAP_FAILED && s.ptr != nullptr && s.length > 0) {
                munmap(s.ptr, s.length);
            }
            s.ptr = MAP_FAILED;
            s.length = 0;
        }
        slots.clear();
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
    }
};

namespace {

struct V4L2LeaseHolder {
    std::shared_ptr<V4L2DeviceState> state;
    int slot_index = -1;
};

int xioctl(int fd, unsigned long request, void *arg) {
    int r = 0;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

void release_v4l2_lease(void *handle) {
    auto *holder = static_cast<V4L2LeaseHolder *>(handle);
    if (!holder) {
        return;
    }
    if (holder->state && holder->slot_index >= 0) {
        std::lock_guard<std::mutex> lock(holder->state->mutex);
        if (holder->state->ring.release_lease(holder->slot_index)) {
            if (holder->state->streaming && holder->state->fd >= 0) {
                struct v4l2_buffer buf{};
                buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                buf.memory = V4L2_MEMORY_MMAP;
                buf.index = static_cast<__u32>(holder->slot_index);
                if (xioctl(holder->state->fd, VIDIOC_QBUF, &buf) == 0) {
                    holder->state->ring.mark_queued(holder->slot_index);
                }
            }
        }
    }
    holder->state.reset();
    delete holder;
}

std::string find_v4l2_device_node(int device_id) {
    int match_idx = 0;
    for (int i = 0; i < 64; ++i) {
        std::string path = "/dev/video" + std::to_string(i);
        int fd = open(path.c_str(), O_RDWR | O_NONBLOCK);
        if (fd < 0) {
            continue;
        }
        struct v4l2_capability cap{};
        const bool ok = (xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0);
        close(fd);
        if (!ok) {
            continue;
        }
        const uint32_t caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS)
            ? cap.device_caps
            : cap.capabilities;
        if ((caps & V4L2_CAP_VIDEO_CAPTURE) && (caps & V4L2_CAP_STREAMING)) {
            if (match_idx == device_id) {
                return path;
            }
            ++match_idx;
        }
    }
    return "";
}

} // namespace

V4L2Camera::V4L2Camera(int device) : device_id(device) {}

V4L2Camera::~V4L2Camera() {
    release();
}

void V4L2Camera::set_resolution(int w, int h) {
    target_width = w;
    target_height = h;
}

bool V4L2Camera::initialize() {
    release();

    log_info("V4L2Camera_InitAttempt", "device_id", device_id);
    if (device_id < 0) {
        log_error("V4L2Camera_InvalidDeviceId", "device_id", device_id);
        return false;
    }

    const auto now = std::chrono::steady_clock::now();
    start_time = std::chrono::duration<double>(now.time_since_epoch()).count();

    std::atomic<bool> init_done{false};
    bool init_success = false;
    int init_errno = 0;
    std::mutex init_mutex;
    std::condition_variable init_cv;

    capture_running.store(true);
    capture_thread = std::thread(
        &V4L2Camera::capture_loop,
        this,
        &init_done,
        &init_success,
        &init_errno,
        &init_mutex,
        &init_cv
    );

    {
        std::unique_lock<std::mutex> lock(init_mutex);
        init_cv.wait(lock, [&]() { return init_done.load(); });
    }

    if (init_success || init_errno != 0) {
        permission_sm.apply_linux_errno(init_errno);
    }

    if (!init_success) {
        capture_running.store(false);
        if (capture_thread.joinable()) {
            capture_thread.join();
        }
        state.reset();
        return false;
    }

    m_initialized = true;
    log_info("V4L2Camera_InitSuccess", "device_id", device_id);
    return true;
}

void V4L2Camera::capture_loop(
    std::atomic<bool> *init_done,
    bool *init_success,
    int *init_errno,
    std::mutex *init_mutex,
    std::condition_variable *init_cv
) {
    auto signal_init = [&](bool ok, int err_code = 0) {
        std::lock_guard<std::mutex> lock(*init_mutex);
        *init_success = ok;
        *init_errno = err_code;
        init_done->store(true);
        init_cv->notify_one();
    };

    const std::string dev_path = find_v4l2_device_node(device_id);
    if (dev_path.empty()) {
        log_error("V4L2Camera_NoDeviceFound", "device_id", device_id);
        signal_init(false);
        return;
    }

    int fd = open(dev_path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        const int open_err = errno;
        log_error("V4L2Camera_OpenFailed", "path", dev_path, "errno", open_err);
        signal_init(false, open_err);
        return;
    }

    struct FormatAttempt {
        uint32_t v4l2_pix;
        V4L2FourCC our_fmt;
    };
    const FormatAttempt attempts[] = {
        {V4L2_PIX_FMT_NV12, V4L2FourCC::NV12},
        {V4L2_PIX_FMT_YUYV, V4L2FourCC::YUYV},
        {V4L2_PIX_FMT_BGR24, V4L2FourCC::BGR24},
        {V4L2_PIX_FMT_RGB24, V4L2FourCC::RGB24},
    };

    struct v4l2_format fmt{};
    V4L2FourCC chosen_fmt = V4L2FourCC::YUYV;
    bool fmt_ok = false;
    for (const auto &a : attempts) {
        std::memset(&fmt, 0, sizeof(fmt));
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = static_cast<__u32>(target_width > 0 ? target_width : 640);
        fmt.fmt.pix.height = static_cast<__u32>(target_height > 0 ? target_height : 480);
        fmt.fmt.pix.pixelformat = a.v4l2_pix;
        fmt.fmt.pix.field = V4L2_FIELD_ANY;
        if (xioctl(fd, VIDIOC_S_FMT, &fmt) == 0 && fmt.fmt.pix.pixelformat == a.v4l2_pix) {
            chosen_fmt = a.our_fmt;
            fmt_ok = true;
            break;
        }
    }

    if (!fmt_ok) {
        log_error("V4L2Camera_NoSupportedPixelFormat", "path", dev_path);
        close(fd);
        signal_init(false);
        return;
    }

    struct v4l2_requestbuffers req{};
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &req) != 0 || req.count < 2) {
        log_error("V4L2Camera_ReqBufsFailed", "errno", errno);
        close(fd);
        signal_init(false);
        return;
    }

    auto dev_state = std::make_shared<V4L2DeviceState>();
    dev_state->fd = fd;
    dev_state->width = static_cast<int>(fmt.fmt.pix.width);
    dev_state->height = static_cast<int>(fmt.fmt.pix.height);
    dev_state->bytes_per_line = static_cast<int32_t>(fmt.fmt.pix.bytesperline);
    dev_state->fourcc = chosen_fmt;
    dev_state->slots.resize(req.count);
    dev_state->ring.reset(static_cast<int>(req.count));

    for (unsigned int i = 0; i < req.count; ++i) {
        struct v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (xioctl(fd, VIDIOC_QUERYBUF, &buf) != 0) {
            log_error("V4L2Camera_QueryBufFailed", "index", static_cast<int>(i));
            signal_init(false);
            return;
        }
        void *mapped = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buf.m.offset);
        if (mapped == MAP_FAILED) {
            log_error("V4L2Camera_MmapFailed", "index", static_cast<int>(i), "errno", errno);
            signal_init(false);
            return;
        }
        dev_state->slots[i].ptr = mapped;
        dev_state->slots[i].length = buf.length;
    }

    for (unsigned int i = 0; i < req.count; ++i) {
        struct v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (xioctl(fd, VIDIOC_QBUF, &buf) != 0) {
            log_error("V4L2Camera_QBufFailed", "index", static_cast<int>(i));
            signal_init(false);
            return;
        }
        dev_state->ring.mark_queued(static_cast<int>(i));
    }

    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd, VIDIOC_STREAMON, &type) != 0) {
        log_error("V4L2Camera_StreamOnFailed", "errno", errno);
        signal_init(false);
        return;
    }
    dev_state->streaming = true;
    state = dev_state;

    signal_init(true);

    while (capture_running.load()) {
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int pr = poll(&pfd, 1, 100);
        if (!capture_running.load()) {
            break;
        }
        if (pr <= 0 || !(pfd.revents & POLLIN)) {
            continue;
        }

        struct v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd, VIDIOC_DQBUF, &buf) != 0) {
            if (errno == EAGAIN) {
                continue;
            }
            break;
        }

        const int idx = static_cast<int>(buf.index);
        const auto now = std::chrono::steady_clock::now();
        const double ts = std::chrono::duration<double>(now.time_since_epoch()).count() - start_time;

        int evicted = -1;
        {
            std::lock_guard<std::mutex> lock(dev_state->mutex);
            if (idx >= 0 && idx < static_cast<int>(dev_state->slots.size())) {
                dev_state->slots[idx].bytesused = buf.bytesused > 0 ? buf.bytesused : dev_state->slots[idx].length;
                dev_state->slots[idx].timestamp = ts;
                dev_state->ring.on_frame_dequeued(idx, evicted);
                if (evicted >= 0 && dev_state->streaming) {
                    struct v4l2_buffer qbuf{};
                    qbuf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                    qbuf.memory = V4L2_MEMORY_MMAP;
                    qbuf.index = static_cast<__u32>(evicted);
                    if (xioctl(fd, VIDIOC_QBUF, &qbuf) == 0) {
                        dev_state->ring.mark_queued(evicted);
                    }
                }
            }
        }
    }

    std::lock_guard<std::mutex> lock(dev_state->mutex);
    if (dev_state->streaming) {
        enum v4l2_buf_type stop_type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(fd, VIDIOC_STREAMOFF, &stop_type);
        dev_state->streaming = false;
    }
}

bool V4L2Camera::grab_frame_lease(RawFrameLease &out_lease) {
    out_lease.reset();
    if (!m_initialized || !state) {
        return false;
    }

    int slot_idx = -1;
    RawFrameView view;
    double ts = 0.0;

    {
        std::lock_guard<std::mutex> lock(state->mutex);
        slot_idx = state->ring.acquire_latest_for_lease();
        if (slot_idx < 0 || slot_idx >= static_cast<int>(state->slots.size())) {
            return false;
        }
        const auto &slot = state->slots[slot_idx];
        view = build_v4l2_raw_view(
            state->fourcc,
            static_cast<const uint8_t *>(slot.ptr),
            slot.bytesused,
            state->width,
            state->height,
            state->bytes_per_line,
            ColorRange::VIDEO_BT601,
            false
        );
        ts = slot.timestamp;
        if (!view.is_valid()) {
            state->ring.release_lease(slot_idx);
            if (state->streaming && state->fd >= 0) {
                struct v4l2_buffer qbuf{};
                qbuf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                qbuf.memory = V4L2_MEMORY_MMAP;
                qbuf.index = static_cast<__u32>(slot_idx);
                if (xioctl(state->fd, VIDIOC_QBUF, &qbuf) == 0) {
                    state->ring.mark_queued(slot_idx);
                }
            }
            return false;
        }
    }

    auto *holder = new V4L2LeaseHolder();
    holder->state = state;
    holder->slot_index = slot_idx;

    out_lease.view = view;
    out_lease.timestamp = ts;
    out_lease.native_handle = holder;
    out_lease.release_fn = release_v4l2_lease;
    return true;
}

void V4L2Camera::release() {
    capture_running.store(false);
    if (capture_thread.joinable()) {
        capture_thread.join();
    }
    if (state) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->streaming = false;
        state->ring.release_unread_latest();
    }
    state.reset();
    if (m_initialized) {
        m_initialized = false;
        log_info("V4L2Camera_Released", "device_id", device_id);
    }
}

std::unique_ptr<CameraInterface> create_platform_camera(int device_id) {
    return std::make_unique<V4L2Camera>(device_id);
}

} // namespace Gaze

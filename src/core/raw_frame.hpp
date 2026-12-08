/**
 * @file raw_frame.hpp
 * @brief Zero-copy raw camera frame view and move-only OS/Web buffer lease contract (Layer 1).
 *
 * Strictly zero external dependencies (C++17 standard library only).
 */
#pragma once

#include <climits>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace Gaze {

enum class PixelFormat : uint8_t {
    UNKNOWN = 0,
    BGR8 = 1,
    RGB8 = 2,
    BGRA8 = 3,
    RGBA8 = 4,
    R8 = 5,
    NV12 = 6,
    I420 = 7,
    YUY2 = 8
};

enum class ColorRange : uint8_t {
    FULL = 0,        // JPEG / Web / Apple 420f
    VIDEO_BT601 = 1, // Webcam / Apple 420v / WMF BT.601
    VIDEO_BT709 = 2  // HD BT.709 video range
};

/**
 * @brief Non-owning multi-planar raw pixel view with signed scanline strides.
 *
 * Convention: planes[p] ALWAYS points to visual top row y = 0, so row y resides at
 *   planes[p] + static_cast<ptrdiff_t>(y) * static_cast<ptrdiff_t>(strides[p]).
 * Negative strides handle bottom-up buffers (such as Windows DIBs) directly with zero unpack copy.
 */
struct RawFrameView {
    PixelFormat format = PixelFormat::UNKNOWN;
    ColorRange color_range = ColorRange::FULL;
    int width = 0;
    int height = 0;
    const uint8_t *planes[3] = {nullptr, nullptr, nullptr};
    int32_t strides[3] = {0, 0, 0};
    int32_t uv_pixel_stride = 1; // 2 for NV12 interleaved CbCr; 1..4 for I420 planar or semi-planar chroma
    bool horizontal_flip = false;

    const uint8_t *row_ptr(int plane_idx, int row) const {
        return planes[plane_idx] + static_cast<ptrdiff_t>(row) * static_cast<ptrdiff_t>(strides[plane_idx]);
    }

    static bool is_valid_stride(int32_t stride, size_t min_row_bytes) {
        if (stride == 0 || stride == INT32_MIN) {
            return false;
        }
        const int64_t abs_s = (stride < 0)
            ? -static_cast<int64_t>(stride)
            : static_cast<int64_t>(stride);
        return static_cast<size_t>(abs_s) >= min_row_bytes;
    }

    bool is_valid() const {
        if (width <= 0 || height <= 0 || width > 8192 || height > 8192) {
            return false;
        }
        const size_t w = static_cast<size_t>(width);
        switch (format) {
            case PixelFormat::BGR8:
            case PixelFormat::RGB8:
                return planes[0] != nullptr && is_valid_stride(strides[0], w * 3);
            case PixelFormat::BGRA8:
            case PixelFormat::RGBA8:
                return planes[0] != nullptr && is_valid_stride(strides[0], w * 4);
            case PixelFormat::R8:
                return planes[0] != nullptr && is_valid_stride(strides[0], w);
            case PixelFormat::YUY2: {
                const size_t min_bytes = ((w + 1) / 2) * 4;
                return planes[0] != nullptr && is_valid_stride(strides[0], min_bytes);
            }
            case PixelFormat::NV12: {
                const size_t uv_w = (w + 1) / 2;
                return planes[0] != nullptr && planes[1] != nullptr &&
                       is_valid_stride(strides[0], w) &&
                       is_valid_stride(strides[1], uv_w * 2);
            }
            case PixelFormat::I420: {
                if (uv_pixel_stride < 1 || uv_pixel_stride > 4) {
                    return false;
                }
                const size_t uv_w = (w + 1) / 2;
                const size_t min_uv_bytes = (uv_w > 0)
                    ? (static_cast<size_t>(uv_w - 1) * static_cast<size_t>(uv_pixel_stride) + 1)
                    : 1;
                return planes[0] != nullptr && planes[1] != nullptr && planes[2] != nullptr &&
                       is_valid_stride(strides[0], w) &&
                       is_valid_stride(strides[1], min_uv_bytes) &&
                       is_valid_stride(strides[2], min_uv_bytes);
            }
            case PixelFormat::UNKNOWN:
            default:
                return false;
        }
    }

    static RawFrameView from_packed_buffer(
        PixelFormat fmt,
        const uint8_t *base,
        size_t buffer_bytes,
        int w,
        int h,
        int32_t signed_stride = 0,
        bool hflip = false
    ) {
        RawFrameView v;
        if (!base || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
            return v;
        }
        size_t min_row = 0;
        switch (fmt) {
            case PixelFormat::BGR8:
            case PixelFormat::RGB8:
                min_row = static_cast<size_t>(w) * 3;
                break;
            case PixelFormat::BGRA8:
            case PixelFormat::RGBA8:
                min_row = static_cast<size_t>(w) * 4;
                break;
            case PixelFormat::R8:
                min_row = static_cast<size_t>(w);
                break;
            case PixelFormat::YUY2:
                min_row = ((static_cast<size_t>(w) + 1) / 2) * 4;
                break;
            default:
                return v;
        }
        if (signed_stride == 0) {
            signed_stride = static_cast<int32_t>(min_row);
        }
        if (!is_valid_stride(signed_stride, min_row)) {
            return v;
        }
        const size_t abs_stride = static_cast<size_t>(
            signed_stride < 0 ? -static_cast<int64_t>(signed_stride) : static_cast<int64_t>(signed_stride)
        );
        const size_t h_sz = static_cast<size_t>(h);
        if (abs_stride > buffer_bytes / h_sz) {
            return v;
        }
        v.format = fmt;
        v.color_range = ColorRange::FULL;
        v.width = w;
        v.height = h;
        v.horizontal_flip = hflip;
        v.strides[0] = signed_stride;
        v.planes[0] = (signed_stride < 0)
            ? (base + (h_sz - 1) * abs_stride)
            : base;
        return v;
    }

    static RawFrameView from_bgr8(
        const uint8_t *data,
        int w,
        int h,
        int32_t stride = 0,
        bool hflip = false
    ) {
        RawFrameView v;
        if (!data || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
            return v;
        }
        const int32_t eff_stride = (stride == 0) ? (w * 3) : stride;
        v.format = PixelFormat::BGR8;
        v.color_range = ColorRange::FULL;
        v.width = w;
        v.height = h;
        v.planes[0] = data;
        v.strides[0] = eff_stride;
        v.horizontal_flip = hflip;
        return v;
    }

    static RawFrameView from_nv12(
        const uint8_t *y_plane,
        int32_t y_stride,
        const uint8_t *uv_plane,
        int32_t uv_stride,
        int w,
        int h,
        ColorRange range = ColorRange::FULL,
        bool hflip = false
    ) {
        RawFrameView v;
        v.format = PixelFormat::NV12;
        v.color_range = range;
        v.width = w;
        v.height = h;
        v.planes[0] = y_plane;
        v.planes[1] = uv_plane;
        v.strides[0] = y_stride;
        v.strides[1] = uv_stride;
        v.uv_pixel_stride = 2;
        v.horizontal_flip = hflip;
        return v;
    }

    static RawFrameView from_i420(
        const uint8_t *y_plane,
        int32_t y_stride,
        const uint8_t *u_plane,
        int32_t u_stride,
        const uint8_t *v_plane,
        int32_t v_stride,
        int w,
        int h,
        int32_t uv_px_stride = 1,
        ColorRange range = ColorRange::FULL,
        bool hflip = false
    ) {
        RawFrameView v;
        v.format = PixelFormat::I420;
        v.color_range = range;
        v.width = w;
        v.height = h;
        v.planes[0] = y_plane;
        v.planes[1] = u_plane;
        v.planes[2] = v_plane;
        v.strides[0] = y_stride;
        v.strides[1] = u_stride;
        v.strides[2] = v_stride;
        v.uv_pixel_stride = uv_px_stride;
        v.horizontal_flip = hflip;
        return v;
    }
};

static_assert(std::is_standard_layout<RawFrameView>::value, "RawFrameView must be standard-layout");
static_assert(std::is_trivially_copyable<RawFrameView>::value, "RawFrameView must be trivially copyable");

/**
 * @brief Move-only RAII ownership lease over an OS/Godot camera frame buffer.
 *
 * Invokes release_fn(native_handle) at most once on destruction, move-assignment, or reset().
 */
struct RawFrameLease {
    RawFrameView view{};
    double timestamp = 0.0;
    void *native_handle = nullptr;
    void (*release_fn)(void *) = nullptr;

    RawFrameLease() = default;
    ~RawFrameLease() {
        reset();
    }

    RawFrameLease(const RawFrameLease &) = delete;
    RawFrameLease &operator=(const RawFrameLease &) = delete;

    RawFrameLease(RawFrameLease &&other) noexcept
        : view(other.view),
          timestamp(other.timestamp),
          native_handle(other.native_handle),
          release_fn(other.release_fn) {
        other.view = RawFrameView{};
        other.timestamp = 0.0;
        other.native_handle = nullptr;
        other.release_fn = nullptr;
    }

    RawFrameLease &operator=(RawFrameLease &&other) noexcept {
        if (this != &other) {
            reset();
            view = other.view;
            timestamp = other.timestamp;
            native_handle = other.native_handle;
            release_fn = other.release_fn;
            other.view = RawFrameView{};
            other.timestamp = 0.0;
            other.native_handle = nullptr;
            other.release_fn = nullptr;
        }
        return *this;
    }

    void reset() {
        void (*fn)(void *) = release_fn;
        void *handle = native_handle;
        release_fn = nullptr;
        native_handle = nullptr;
        view = RawFrameView{};
        timestamp = 0.0;
        if (fn) {
            fn(handle);
        }
    }

    bool is_valid() const {
        return view.is_valid();
    }
};

} // namespace Gaze

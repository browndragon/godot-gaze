/**
 * @file wmf_camera_layout.hpp
 * @brief Pure-C++ Windows Media Foundation buffer layout -> RawFrameView mapper.
 *
 * Zero <windows.h> dependencies so all platforms can unit-test stride/format handling.
 */
#pragma once

#include "../core/raw_frame.hpp"
#include <cstddef>
#include <cstdint>

namespace Gaze {

enum class WmfPixelFormat : uint8_t {
    NV12 = 0,
    YUY2 = 1,
    RGB24 = 2
};

inline RawFrameView build_wmf_raw_view(
    WmfPixelFormat fmt,
    const uint8_t *base,
    size_t buffer_bytes,
    int width,
    int height,
    int32_t signed_stride,
    ColorRange range = ColorRange::VIDEO_BT601,
    bool hflip = false
) {
    if (!base || width <= 0 || height <= 0 || width > 8192 || height > 8192 || signed_stride == 0) {
        return RawFrameView{};
    }

    if (fmt == WmfPixelFormat::NV12) {
        if (signed_stride <= 0 || !RawFrameView::is_valid_stride(signed_stride, static_cast<size_t>(width))) {
            return RawFrameView{};
        }
        const size_t total_rows = static_cast<size_t>(height) + static_cast<size_t>((height + 1) / 2);
        const size_t min_bytes = static_cast<size_t>(signed_stride) * total_rows;
        if (buffer_bytes < min_bytes) {
            return RawFrameView{};
        }
        const uint8_t *uv_plane = base + static_cast<size_t>(signed_stride) * static_cast<size_t>(height);
        RawFrameView view = RawFrameView::from_nv12(base, signed_stride, uv_plane, signed_stride, width, height, range, hflip);
        return view.is_valid() ? view : RawFrameView{};
    }

    const PixelFormat raw_fmt = (fmt == WmfPixelFormat::YUY2) ? PixelFormat::YUY2 : PixelFormat::BGR8;
    RawFrameView view = RawFrameView::from_packed_buffer(
        raw_fmt, base, buffer_bytes, width, height, signed_stride, hflip
    );
    if (!view.is_valid()) {
        return RawFrameView{};
    }
    if (fmt == WmfPixelFormat::YUY2) {
        view.color_range = range;
    }
    return view;
}

} // namespace Gaze

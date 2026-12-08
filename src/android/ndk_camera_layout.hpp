/**
 * @file ndk_camera_layout.hpp
 * @brief Pure-C++ Android Camera2 YUV_420_888 -> RawFrameView layout mapper.
 *
 * Strictly zero Android NDK dependencies so all platforms can unit-test layout logic.
 */
#pragma once

#include "../core/raw_frame.hpp"
#include <cstdint>

namespace Gaze {

inline RawFrameView build_android_yuv420_view(
    int width,
    int height,
    const uint8_t *y_plane,
    int32_t y_stride,
    const uint8_t *u_plane,
    int32_t u_stride,
    const uint8_t *v_plane,
    int32_t v_stride,
    int32_t uv_pixel_stride,
    ColorRange range = ColorRange::VIDEO_BT601,
    bool hflip = false
) {
    if (!y_plane || !u_plane || !v_plane || width <= 0 || height <= 0 || uv_pixel_stride < 1 || uv_pixel_stride > 4) {
        return RawFrameView{};
    }

    RawFrameView view;
    if (uv_pixel_stride == 2 && v_plane == u_plane + 1 && u_stride == v_stride) {
        view = RawFrameView::from_nv12(y_plane, y_stride, u_plane, u_stride, width, height, range, hflip);
    } else {
        view = RawFrameView::from_i420(
            y_plane, y_stride,
            u_plane, u_stride,
            v_plane, v_stride,
            width, height, uv_pixel_stride, range, hflip
        );
    }
    if (!view.is_valid()) {
        return RawFrameView{};
    }
    return view;
}

} // namespace Gaze

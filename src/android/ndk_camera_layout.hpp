/**
 * @file ndk_camera_layout.hpp
 * @brief Pure-C++ Android Camera2 YUV_420_888 -> RawFrameView layout mapper.
 *
 * Strictly zero Android NDK dependencies so all platforms can unit-test layout logic.
 */
#pragma once

#include "../core/raw_frame.hpp"
#include <climits>
#include <cmath>
#include <cstdint>

namespace Gaze {

constexpr int32_t ANDROID_YUV_420_888_FORMAT = 35; // AIMAGE_FORMAT_YUV_420_888
constexpr int32_t ANDROID_STREAM_OUTPUT = 0;       // ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT

inline void choose_closest_yuv_size_from_entries(
    const int32_t *entries,
    uint32_t count,
    int target_w,
    int target_h,
    int &out_w,
    int &out_h
) {
    out_w = target_w > 0 ? target_w : 640;
    out_h = target_h > 0 ? target_h : 480;
    if (!entries || count < 4) {
        return;
    }

    const int desired_w = out_w;
    const int desired_h = out_h;
    int best_score = INT_MAX;
    for (uint32_t i = 0; i + 3 < count; i += 4) {
        const int32_t fmt = entries[i + 0];
        const int32_t w = entries[i + 1];
        const int32_t h = entries[i + 2];
        const int32_t is_input = entries[i + 3];
        if (is_input != ANDROID_STREAM_OUTPUT || fmt != ANDROID_YUV_420_888_FORMAT || w <= 0 || h <= 0) {
            continue;
        }
        const int score = std::abs(w - desired_w) + std::abs(h - desired_h);
        if (score < best_score) {
            best_score = score;
            out_w = w;
            out_h = h;
        }
    }
}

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

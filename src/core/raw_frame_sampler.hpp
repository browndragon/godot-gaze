/**
 * @file raw_frame_sampler.hpp
 * @brief Fused uint8-quantized sparse affine sampler from RawFrameView to ONNX float32 tensors and RGB8 debug images.
 *
 * Strictly zero external dependencies (C++17 standard library only).
 */
#pragma once

#include "raw_frame.hpp"
#include <cstdint>

namespace Gaze {

/**
 * @brief Compute oriented logical dimensions after applying fixed sensor mounting roll (0/90/180/270 deg).
 */
void oriented_frame_size(int raw_w, int raw_h, double camera_roll_deg, int &out_w, int &out_h);

/**
 * @brief Sample an oriented + unrolled crop directly from any RawFrameView into integer-quantized float32 BGR tensor [0, 255].
 *
 * Fuses:
 *   1. Output (u, v) in dst_w x dst_h -> crop rect (crop_x, crop_y, crop_w, crop_h) in working oriented space
 *   2. Continuous roll unroll (+roll_unroll_rad) around oriented center
 *   3. Exact inverse orthogonal mount rotation (camera_roll_deg)
 *   4. Horizontal flip (view.horizontal_flip)
 *   5. Inline format/colorspace decode (BGR8, RGB8, BGRA8, RGBA8, R8, NV12, I420, YUY2) + bilinear interpolation
 * Writes planar NCHW [1, 3, dst_h, dst_w] or packed NHWC [1, dst_h, dst_w, 3] with uint8 truncation and zero intermediate byte buffers.
 */
bool sample_raw_to_bgr_tensor_f32(
    const RawFrameView &view,
    double camera_roll_deg,
    float crop_x,
    float crop_y,
    float crop_w,
    float crop_h,
    double roll_unroll_rad,
    float *dst_tensor,
    int dst_w,
    int dst_h,
    bool is_nhwc = false
);

/**
 * @brief Sample directly from RawFrameView into tightly packed RGB8 debug buffers (preview or face crop).
 */
bool sample_raw_to_rgb8(
    const RawFrameView &view,
    double camera_roll_deg,
    float crop_x,
    float crop_y,
    float crop_w,
    float crop_h,
    double roll_unroll_rad,
    uint8_t *dst_rgb,
    int dst_w,
    int dst_h
);

/**
 * @brief Pack an already-sampled planar BGR float32 tensor [1, 3, H, W] into packed RGB8 bytes.
 */
void pack_bgr_nchw_f32_to_rgb8(
    const float *src_bgr_nchw,
    uint8_t *dst_rgb8,
    int width,
    int height
);

/**
 * @brief Bilinearly downsample planar BGR float32 [1, 3, 60, 60] to normalized EyeState [1, 3, 32, 32].
 * Output range is (val - 127.0f) / 255.0f matching open_closed_eye.ort.
 */
void downsample_nchw_60_to_eye_state_32(
    const float *src_3x60x60,
    float *dst_3x32x32
);

} // namespace Gaze

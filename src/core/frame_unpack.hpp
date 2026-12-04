#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Gaze {

/**
 * @brief Unpack a 24-bit BGR image buffer with arbitrary signed row stride (top-down > 0, bottom-up DIB < 0)
 *        and optional 4-byte row padding into tightly packed top-down BGR8 rows.
 *
 * @param src Pointer to the locked raw source frame buffer.
 * @param src_len Total byte length of @p src.
 * @param width Image width in pixels (must be > 0).
 * @param height Image height in pixels (must be > 0).
 * @param stride_bytes Signed source row stride in bytes (> 0 for top-down, < 0 for bottom-up DIB; |stride| >= width * 3).
 * @param horizontal_flip True to mirror pixel columns horizontally while preserving BGR byte ordering.
 * @param out_bgr Output vector resized and filled with tightly packed top-down BGR8 pixels.
 * @return true on success, false if @p out_bgr is null or inputs violate size, dimension, or stride invariants.
 */
bool unpack_bgr24_strided(
    const uint8_t *src,
    size_t src_len,
    int width,
    int height,
    int32_t stride_bytes,
    bool horizontal_flip,
    std::vector<uint8_t> *out_bgr
);

} // namespace Gaze

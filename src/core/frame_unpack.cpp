#include "frame_unpack.hpp"

#include <cstring>

namespace Gaze {

bool unpack_bgr24_strided(
    const uint8_t *src,
    size_t src_len,
    int width,
    int height,
    int32_t stride_bytes,
    bool horizontal_flip,
    std::vector<uint8_t> *out_bgr
) {
    if (!src || !out_bgr || width <= 0 || height <= 0 || stride_bytes == 0) {
        return false;
    }

    const int64_t abs_stride_i64 = (stride_bytes < 0)
        ? -static_cast<int64_t>(stride_bytes)
        : static_cast<int64_t>(stride_bytes);
    const size_t abs_stride = static_cast<size_t>(abs_stride_i64);
    const size_t row_bytes = static_cast<size_t>(width) * 3;

    if (abs_stride < row_bytes) {
        return false;
    }

    const size_t h_sz = static_cast<size_t>(height);
    if (src_len < abs_stride * h_sz) {
        return false;
    }

    out_bgr->resize(row_bytes * h_sz);
    const bool bottom_up = (stride_bytes < 0);

    for (int dst_y = 0; dst_y < height; ++dst_y) {
        const int src_y = bottom_up ? (height - 1 - dst_y) : dst_y;
        const uint8_t *src_row = src + static_cast<size_t>(src_y) * abs_stride;
        uint8_t *dst_row = out_bgr->data() + static_cast<size_t>(dst_y) * row_bytes;

        if (!horizontal_flip) {
            std::memcpy(dst_row, src_row, row_bytes);
        } else {
            for (int x = 0; x < width; ++x) {
                const size_t src_off = static_cast<size_t>(width - 1 - x) * 3;
                const size_t dst_off = static_cast<size_t>(x) * 3;
                dst_row[dst_off + 0] = src_row[src_off + 0];
                dst_row[dst_off + 1] = src_row[src_off + 1];
                dst_row[dst_off + 2] = src_row[src_off + 2];
            }
        }
    }

    return true;
}

} // namespace Gaze

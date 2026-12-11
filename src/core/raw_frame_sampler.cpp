#include "raw_frame_sampler.hpp"
#include "math_defs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Gaze {

namespace {

inline void map_oriented_to_raw(
    double ox,
    double oy,
    int raw_w,
    int raw_h,
    int norm_rot_deg,
    bool hflip,
    double &out_raw_x,
    double &out_raw_y
) {
    double fx = ox;
    double fy = oy;
    if (norm_rot_deg == 90) {
        fx = oy;
        fy = static_cast<double>(raw_h - 1) - ox;
    } else if (norm_rot_deg == 180) {
        fx = static_cast<double>(raw_w - 1) - ox;
        fy = static_cast<double>(raw_h - 1) - oy;
    } else if (norm_rot_deg == 270) {
        fx = static_cast<double>(raw_w - 1) - oy;
        fy = ox;
    }
    out_raw_x = hflip ? (static_cast<double>(raw_w - 1) - fx) : fx;
    out_raw_y = fy;
}

struct YuvCoeffs {
    float y_scale = 1.0f;
    float y_offset = 0.0f;
    float cr_r = 1.402f;
    float cb_g = 0.344136f;
    float cr_g = 0.714136f;
    float cb_b = 1.772f;
};

inline YuvCoeffs make_yuv_coeffs(ColorRange range) {
    if (range == ColorRange::FULL) {
        return YuvCoeffs{1.0f, 0.0f, 1.402f, 0.344136f, 0.714136f, 1.772f};
    }
    if (range == ColorRange::VIDEO_BT601) {
        return YuvCoeffs{1.16438356f, 16.0f, 1.59602678f, 0.39176229f, 0.81296765f, 2.01723214f};
    }
    return YuvCoeffs{1.16438356f, 16.0f, 1.79274107f, 0.21324861f, 0.53290933f, 2.11240179f};
}

inline void yuv_to_bgr_fast(
    float y_val,
    float u_val,
    float v_val,
    const YuvCoeffs &c,
    float &out_b,
    float &out_g,
    float &out_r
) {
    const float y = c.y_scale * (y_val - c.y_offset);
    const float cb = u_val - 128.0f;
    const float cr = v_val - 128.0f;
    out_b = std::clamp(y + c.cb_b * cb, 0.0f, 255.0f);
    out_g = std::clamp(y - c.cb_g * cb - c.cr_g * cr, 0.0f, 255.0f);
    out_r = std::clamp(y + c.cr_r * cr, 0.0f, 255.0f);
}

struct AffineStepper {
    double origin_x = 0.0;
    double origin_y = 0.0;
    double step_x_u = 0.0;
    double step_y_u = 0.0;
    double step_x_v = 0.0;
    double step_y_v = 0.0;
};

inline void map_oriented_step_to_raw(
    double dox,
    double doy,
    int norm_rot_deg,
    bool hflip,
    double &out_drx,
    double &out_dry
) {
    double dfx = dox;
    double dfy = doy;
    if (norm_rot_deg == 90) {
        dfx = doy;
        dfy = -dox;
    } else if (norm_rot_deg == 180) {
        dfx = -dox;
        dfy = -doy;
    } else if (norm_rot_deg == 270) {
        dfx = -doy;
        dfy = dox;
    }
    out_drx = hflip ? -dfx : dfx;
    out_dry = dfy;
}

AffineStepper build_affine_stepper(
    const RawFrameView &view,
    double camera_roll_deg,
    float crop_x,
    float crop_y,
    float crop_w,
    float crop_h,
    double roll_unroll_rad,
    int dst_w,
    int dst_h
) {
    int ori_w = 0;
    int ori_h = 0;
    oriented_frame_size(view.width, view.height, camera_roll_deg, ori_w, ori_h);
    const int rot_deg = normalize_orthogonal_roll_deg(camera_roll_deg);

    const double cx_o = ori_w * 0.5;
    const double cy_o = ori_h * 0.5;
    const double scale_x = static_cast<double>(crop_w) / static_cast<double>(dst_w);
    const double scale_y = static_cast<double>(crop_h) / static_cast<double>(dst_h);
    const bool apply_unroll = std::abs(roll_unroll_rad) > 1e-6;
    const double cos_a = apply_unroll ? std::cos(roll_unroll_rad) : 1.0;
    const double sin_a = apply_unroll ? std::sin(roll_unroll_rad) : 0.0;

    const double start_dx = (static_cast<double>(crop_x) + 0.5 * scale_x - 0.5) - cx_o;
    const double start_dy = (static_cast<double>(crop_y) + 0.5 * scale_y - 0.5) - cy_o;
    const double origin_ox = apply_unroll ? (cx_o + start_dx * cos_a + start_dy * sin_a) : (cx_o + start_dx);
    const double origin_oy = apply_unroll ? (cy_o - start_dx * sin_a + start_dy * cos_a) : (cy_o + start_dy);

    AffineStepper s;
    map_oriented_to_raw(origin_ox, origin_oy, view.width, view.height, rot_deg, view.horizontal_flip, s.origin_x, s.origin_y);
    map_oriented_step_to_raw(scale_x * cos_a, -scale_x * sin_a, rot_deg, view.horizontal_flip, s.step_x_u, s.step_y_u);
    map_oriented_step_to_raw(scale_y * sin_a, scale_y * cos_a, rot_deg, view.horizontal_flip, s.step_x_v, s.step_y_v);
    return s;
}

template <PixelFormat Fmt>
inline void sample_bilinear_pixel(
    const uint8_t *p0_r0,
    const uint8_t *p0_r1,
    const uint8_t *p1_r0,
    const uint8_t *p1_r1,
    const uint8_t *p2_r0,
    const uint8_t *p2_r1,
    int x0,
    int x1,
    int uv_ps,
    const YuvCoeffs &yuv,
    float w00,
    float w10,
    float w01,
    float w11,
    float &out_b,
    float &out_g,
    float &out_r
) {
    if constexpr (Fmt == PixelFormat::BGR8 || Fmt == PixelFormat::RGB8) {
        const uint8_t *q00 = p0_r0 + static_cast<size_t>(x0) * 3;
        const uint8_t *q10 = p0_r0 + static_cast<size_t>(x1) * 3;
        const uint8_t *q01 = p0_r1 + static_cast<size_t>(x0) * 3;
        const uint8_t *q11 = p0_r1 + static_cast<size_t>(x1) * 3;
        const float c0 = std::clamp(w00 * q00[0] + w10 * q10[0] + w01 * q01[0] + w11 * q11[0], 0.0f, 255.0f);
        const float c1 = std::clamp(w00 * q00[1] + w10 * q10[1] + w01 * q01[1] + w11 * q11[1], 0.0f, 255.0f);
        const float c2 = std::clamp(w00 * q00[2] + w10 * q10[2] + w01 * q01[2] + w11 * q11[2], 0.0f, 255.0f);
        if constexpr (Fmt == PixelFormat::BGR8) {
            out_b = c0;
            out_g = c1;
            out_r = c2;
        } else {
            out_r = c0;
            out_g = c1;
            out_b = c2;
        }
    } else if constexpr (Fmt == PixelFormat::BGRA8 || Fmt == PixelFormat::RGBA8) {
        const uint8_t *q00 = p0_r0 + static_cast<size_t>(x0) * 4;
        const uint8_t *q10 = p0_r0 + static_cast<size_t>(x1) * 4;
        const uint8_t *q01 = p0_r1 + static_cast<size_t>(x0) * 4;
        const uint8_t *q11 = p0_r1 + static_cast<size_t>(x1) * 4;
        const float c0 = std::clamp(w00 * q00[0] + w10 * q10[0] + w01 * q01[0] + w11 * q11[0], 0.0f, 255.0f);
        const float c1 = std::clamp(w00 * q00[1] + w10 * q10[1] + w01 * q01[1] + w11 * q11[1], 0.0f, 255.0f);
        const float c2 = std::clamp(w00 * q00[2] + w10 * q10[2] + w01 * q01[2] + w11 * q11[2], 0.0f, 255.0f);
        if constexpr (Fmt == PixelFormat::BGRA8) {
            out_b = c0;
            out_g = c1;
            out_r = c2;
        } else {
            out_r = c0;
            out_g = c1;
            out_b = c2;
        }
    } else if constexpr (Fmt == PixelFormat::R8) {
        const float gray = std::clamp(w00 * p0_r0[x0] + w10 * p0_r0[x1] + w01 * p0_r1[x0] + w11 * p0_r1[x1], 0.0f, 255.0f);
        out_b = gray;
        out_g = gray;
        out_r = gray;
    } else if constexpr (Fmt == PixelFormat::NV12) {
        const size_t uv0 = static_cast<size_t>(x0 >> 1) * 2;
        const size_t uv1 = static_cast<size_t>(x1 >> 1) * 2;
        const float y_i = w00 * p0_r0[x0] + w10 * p0_r0[x1] + w01 * p0_r1[x0] + w11 * p0_r1[x1];
        const float u_i = w00 * p1_r0[uv0] + w10 * p1_r0[uv1] + w01 * p1_r1[uv0] + w11 * p1_r1[uv1];
        const float v_i = w00 * p1_r0[uv0 + 1] + w10 * p1_r0[uv1 + 1] + w01 * p1_r1[uv0 + 1] + w11 * p1_r1[uv1 + 1];
        yuv_to_bgr_fast(y_i, u_i, v_i, yuv, out_b, out_g, out_r);
    } else if constexpr (Fmt == PixelFormat::I420) {
        const size_t uv0 = static_cast<size_t>(x0 >> 1) * static_cast<size_t>(uv_ps);
        const size_t uv1 = static_cast<size_t>(x1 >> 1) * static_cast<size_t>(uv_ps);
        const float y_i = w00 * p0_r0[x0] + w10 * p0_r0[x1] + w01 * p0_r1[x0] + w11 * p0_r1[x1];
        const float u_i = w00 * p1_r0[uv0] + w10 * p1_r0[uv1] + w01 * p1_r1[uv0] + w11 * p1_r1[uv1];
        const float v_i = w00 * p2_r0[uv0] + w10 * p2_r0[uv1] + w01 * p2_r1[uv0] + w11 * p2_r1[uv1];
        yuv_to_bgr_fast(y_i, u_i, v_i, yuv, out_b, out_g, out_r);
    } else if constexpr (Fmt == PixelFormat::YUY2) {
        const size_t uv0 = static_cast<size_t>(x0 >> 1) * 4;
        const size_t uv1 = static_cast<size_t>(x1 >> 1) * 4;
        const float y_i = w00 * p0_r0[static_cast<size_t>(x0) * 2] + w10 * p0_r0[static_cast<size_t>(x1) * 2] +
                          w01 * p0_r1[static_cast<size_t>(x0) * 2] + w11 * p0_r1[static_cast<size_t>(x1) * 2];
        const float u_i = w00 * p0_r0[uv0 + 1] + w10 * p0_r0[uv1 + 1] + w01 * p0_r1[uv0 + 1] + w11 * p0_r1[uv1 + 1];
        const float v_i = w00 * p0_r0[uv0 + 3] + w10 * p0_r0[uv1 + 3] + w01 * p0_r1[uv0 + 3] + w11 * p0_r1[uv1 + 3];
        yuv_to_bgr_fast(y_i, u_i, v_i, yuv, out_b, out_g, out_r);
    } else {
        out_b = 0.0f;
        out_g = 0.0f;
        out_r = 0.0f;
    }
}

struct XTap {
    int x0 = 0;
    int x1 = 0;
    float dx = 0.0f;
};

template <PixelFormat Fmt, typename WritePixelFn>
void sample_raw_format(
    const RawFrameView &view,
    double camera_roll_deg,
    float crop_x,
    float crop_y,
    float crop_w,
    float crop_h,
    double roll_unroll_rad,
    int dst_w,
    int dst_h,
    WritePixelFn &&write_pixel
) {
    const int max_xi = view.width - 1;
    const int max_yi = view.height - 1;
    const float max_x = static_cast<float>(max_xi);
    const float max_y = static_cast<float>(max_yi);
    const YuvCoeffs yuv = make_yuv_coeffs(view.color_range);
    const int uv_ps = view.uv_pixel_stride;

    if (normalize_orthogonal_roll_deg(camera_roll_deg) == 0 && std::abs(roll_unroll_rad) <= 1e-6 && !view.horizontal_flip) {
        constexpr int kStackTaps = 1024;
        XTap stack_taps[kStackTaps];
        std::vector<XTap> heap_taps;
        XTap *xtaps = stack_taps;
        if (dst_w > kStackTaps) {
            heap_taps.resize(static_cast<size_t>(dst_w));
            xtaps = heap_taps.data();
        }

        const float scale_x = crop_w / static_cast<float>(dst_w);
        const float scale_y = crop_h / static_cast<float>(dst_h);
        for (int x = 0; x < dst_w; ++x) {
            const float cx = std::clamp(crop_x + (static_cast<float>(x) + 0.5f) * scale_x - 0.5f, 0.0f, max_x);
            const int x0 = static_cast<int>(cx);
            xtaps[x].x0 = x0;
            xtaps[x].x1 = std::min(x0 + 1, max_xi);
            xtaps[x].dx = cx - static_cast<float>(x0);
        }

        for (int y = 0; y < dst_h; ++y) {
            const float cy = std::clamp(crop_y + (static_cast<float>(y) + 0.5f) * scale_y - 0.5f, 0.0f, max_y);
            const int y0 = static_cast<int>(cy);
            const int y1 = std::min(y0 + 1, max_yi);
            const float dy = cy - static_cast<float>(y0);
            const float wy0 = 1.0f - dy;

            const uint8_t *p0_r0 = view.row_ptr(0, y0);
            const uint8_t *p0_r1 = view.row_ptr(0, y1);
            const uint8_t *p1_r0 = nullptr;
            const uint8_t *p1_r1 = nullptr;
            const uint8_t *p2_r0 = nullptr;
            const uint8_t *p2_r1 = nullptr;
            if constexpr (Fmt == PixelFormat::NV12) {
                p1_r0 = view.row_ptr(1, y0 >> 1);
                p1_r1 = view.row_ptr(1, y1 >> 1);
            } else if constexpr (Fmt == PixelFormat::I420) {
                const int cy0 = y0 >> 1;
                const int cy1 = y1 >> 1;
                p1_r0 = view.row_ptr(1, cy0);
                p1_r1 = view.row_ptr(1, cy1);
                p2_r0 = view.row_ptr(2, cy0);
                p2_r1 = view.row_ptr(2, cy1);
            }

            const int row_base = y * dst_w;
            for (int x = 0; x < dst_w; ++x) {
                const XTap &xt = xtaps[x];
                const float wx0 = 1.0f - xt.dx;
                const float w00 = wx0 * wy0;
                const float w10 = xt.dx * wy0;
                const float w01 = wx0 * dy;
                const float w11 = xt.dx * dy;

                float b = 0.0f, g = 0.0f, r = 0.0f;
                sample_bilinear_pixel<Fmt>(
                    p0_r0, p0_r1, p1_r0, p1_r1, p2_r0, p2_r1,
                    xt.x0, xt.x1, uv_ps, yuv,
                    w00, w10, w01, w11,
                    b, g, r
                );
                write_pixel(row_base + x, b, g, r);
            }
        }
        return;
    }

    const AffineStepper stepper = build_affine_stepper(
        view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h
    );

    double row_x = stepper.origin_x;
    double row_y = stepper.origin_y;

    for (int y = 0; y < dst_h; ++y) {
        double cur_x = row_x;
        double cur_y = row_y;
        const int row_base = y * dst_w;

        for (int x = 0; x < dst_w; ++x) {
            const float cx = std::clamp(static_cast<float>(cur_x), 0.0f, max_x);
            const float cy = std::clamp(static_cast<float>(cur_y), 0.0f, max_y);
            const int x0 = static_cast<int>(cx);
            const int y0 = static_cast<int>(cy);
            const int x1 = std::min(x0 + 1, max_xi);
            const int y1 = std::min(y0 + 1, max_yi);
            const float dx = cx - static_cast<float>(x0);
            const float dy = cy - static_cast<float>(y0);
            const float wx0 = 1.0f - dx;
            const float wy0 = 1.0f - dy;
            const float w00 = wx0 * wy0;
            const float w10 = dx * wy0;
            const float w01 = wx0 * dy;
            const float w11 = dx * dy;

            const uint8_t *p0_r0 = view.row_ptr(0, y0);
            const uint8_t *p0_r1 = view.row_ptr(0, y1);
            const uint8_t *p1_r0 = nullptr;
            const uint8_t *p1_r1 = nullptr;
            const uint8_t *p2_r0 = nullptr;
            const uint8_t *p2_r1 = nullptr;
            if constexpr (Fmt == PixelFormat::NV12) {
                p1_r0 = view.row_ptr(1, y0 >> 1);
                p1_r1 = view.row_ptr(1, y1 >> 1);
            } else if constexpr (Fmt == PixelFormat::I420) {
                const int cy0 = y0 >> 1;
                const int cy1 = y1 >> 1;
                p1_r0 = view.row_ptr(1, cy0);
                p1_r1 = view.row_ptr(1, cy1);
                p2_r0 = view.row_ptr(2, cy0);
                p2_r1 = view.row_ptr(2, cy1);
            }

            float b = 0.0f, g = 0.0f, r = 0.0f;
            sample_bilinear_pixel<Fmt>(
                p0_r0, p0_r1, p1_r0, p1_r1, p2_r0, p2_r1,
                x0, x1, uv_ps, yuv,
                w00, w10, w01, w11,
                b, g, r
            );
            write_pixel(row_base + x, b, g, r);

            cur_x += stepper.step_x_u;
            cur_y += stepper.step_y_u;
        }

        row_x += stepper.step_x_v;
        row_y += stepper.step_y_v;
    }
}

template <typename WritePixelFn>
bool sample_raw_impl(
    const RawFrameView &view,
    double camera_roll_deg,
    float crop_x,
    float crop_y,
    float crop_w,
    float crop_h,
    double roll_unroll_rad,
    int dst_w,
    int dst_h,
    WritePixelFn &&write_pixel
) {
    if (!view.is_valid() || dst_w <= 0 || dst_h <= 0 || crop_w <= 0.0f || crop_h <= 0.0f) {
        return false;
    }

    switch (view.format) {
        case PixelFormat::BGR8:
            sample_raw_format<PixelFormat::BGR8>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::RGB8:
            sample_raw_format<PixelFormat::RGB8>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::BGRA8:
            sample_raw_format<PixelFormat::BGRA8>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::RGBA8:
            sample_raw_format<PixelFormat::RGBA8>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::R8:
            sample_raw_format<PixelFormat::R8>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::NV12:
            sample_raw_format<PixelFormat::NV12>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::I420:
            sample_raw_format<PixelFormat::I420>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::YUY2:
            sample_raw_format<PixelFormat::YUY2>(view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h, write_pixel);
            return true;
        case PixelFormat::UNKNOWN:
        default:
            return false;
    }
}

} // namespace

void oriented_frame_size(int raw_w, int raw_h, double camera_roll_deg, int &out_w, int &out_h) {
    const int rot = normalize_orthogonal_roll_deg(camera_roll_deg);
    if (rot == 90 || rot == 270) {
        out_w = raw_h;
        out_h = raw_w;
    } else {
        out_w = raw_w;
        out_h = raw_h;
    }
}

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
    bool is_nhwc
) {
    if (!dst_tensor || dst_w <= 0 || dst_h <= 0) {
        return false;
    }
    const size_t plane = static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h);
    if (is_nhwc) {
        return sample_raw_impl(
            view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h,
            [dst_tensor](int idx, float b, float g, float r) {
                const size_t base = static_cast<size_t>(idx) * 3;
                dst_tensor[base + 0] = static_cast<float>(static_cast<uint8_t>(b));
                dst_tensor[base + 1] = static_cast<float>(static_cast<uint8_t>(g));
                dst_tensor[base + 2] = static_cast<float>(static_cast<uint8_t>(r));
            }
        );
    }

    float *b_plane = dst_tensor;
    float *g_plane = dst_tensor + plane;
    float *r_plane = dst_tensor + 2 * plane;
    return sample_raw_impl(
        view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h,
        [b_plane, g_plane, r_plane](int idx, float b, float g, float r) {
            b_plane[idx] = static_cast<float>(static_cast<uint8_t>(b));
            g_plane[idx] = static_cast<float>(static_cast<uint8_t>(g));
            r_plane[idx] = static_cast<float>(static_cast<uint8_t>(r));
        }
    );
}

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
) {
    if (!dst_rgb || dst_w <= 0 || dst_h <= 0) {
        return false;
    }
    return sample_raw_impl(
        view, camera_roll_deg, crop_x, crop_y, crop_w, crop_h, roll_unroll_rad, dst_w, dst_h,
        [dst_rgb](int idx, float b, float g, float r) {
            const size_t base = static_cast<size_t>(idx) * 3;
            dst_rgb[base + 0] = static_cast<uint8_t>(std::clamp(r + 0.5f, 0.0f, 255.0f));
            dst_rgb[base + 1] = static_cast<uint8_t>(std::clamp(g + 0.5f, 0.0f, 255.0f));
            dst_rgb[base + 2] = static_cast<uint8_t>(std::clamp(b + 0.5f, 0.0f, 255.0f));
        }
    );
}

void pack_bgr_nchw_f32_to_rgb8(
    const float *src_bgr_nchw,
    uint8_t *dst_rgb8,
    int width,
    int height
) {
    if (!src_bgr_nchw || !dst_rgb8 || width <= 0 || height <= 0) {
        return;
    }
    const size_t plane = static_cast<size_t>(width) * static_cast<size_t>(height);
    const float *b_plane = src_bgr_nchw;
    const float *g_plane = src_bgr_nchw + plane;
    const float *r_plane = src_bgr_nchw + 2 * plane;
    for (size_t i = 0; i < plane; ++i) {
        dst_rgb8[i * 3 + 0] = static_cast<uint8_t>(std::clamp(r_plane[i] + 0.5f, 0.0f, 255.0f));
        dst_rgb8[i * 3 + 1] = static_cast<uint8_t>(std::clamp(g_plane[i] + 0.5f, 0.0f, 255.0f));
        dst_rgb8[i * 3 + 2] = static_cast<uint8_t>(std::clamp(b_plane[i] + 0.5f, 0.0f, 255.0f));
    }
}

void downsample_nchw_60_to_eye_state_32(
    const float *src_3x60x60,
    float *dst_3x32x32
) {
    if (!src_3x60x60 || !dst_3x32x32) {
        return;
    }
    constexpr int src_w = 60;
    constexpr int src_h = 60;
    constexpr int dst_w = 32;
    constexpr int dst_h = 32;
    constexpr int src_plane = src_w * src_h;
    constexpr int dst_plane = dst_w * dst_h;
    constexpr float scale_x = static_cast<float>(src_w) / static_cast<float>(dst_w);
    constexpr float scale_y = static_cast<float>(src_h) / static_cast<float>(dst_h);
    constexpr float max_coord = static_cast<float>(src_w - 1);

    const float *src_b = src_3x60x60;
    const float *src_g = src_3x60x60 + src_plane;
    const float *src_r = src_3x60x60 + 2 * src_plane;

    float *dst_b = dst_3x32x32;
    float *dst_g = dst_3x32x32 + dst_plane;
    float *dst_r = dst_3x32x32 + 2 * dst_plane;

    for (int y = 0; y < dst_h; ++y) {
        const float src_y = std::clamp((y + 0.5f) * scale_y - 0.5f, 0.0f, max_coord);
        const int y0 = static_cast<int>(std::floor(src_y));
        const int y1 = std::min(y0 + 1, src_h - 1);
        const float dy = src_y - static_cast<float>(y0);

        for (int x = 0; x < dst_w; ++x) {
            const float src_x = std::clamp((x + 0.5f) * scale_x - 0.5f, 0.0f, max_coord);
            const int x0 = static_cast<int>(std::floor(src_x));
            const int x1 = std::min(x0 + 1, src_w - 1);
            const float dx = src_x - static_cast<float>(x0);

            const float w00 = (1.0f - dx) * (1.0f - dy);
            const float w10 = dx * (1.0f - dy);
            const float w01 = (1.0f - dx) * dy;
            const float w11 = dx * dy;

            const int i00 = y0 * src_w + x0;
            const int i10 = y0 * src_w + x1;
            const int i01 = y1 * src_w + x0;
            const int i11 = y1 * src_w + x1;

            const float b_val = w00 * src_b[i00] + w10 * src_b[i10] + w01 * src_b[i01] + w11 * src_b[i11];
            const float g_val = w00 * src_g[i00] + w10 * src_g[i10] + w01 * src_g[i01] + w11 * src_g[i11];
            const float r_val = w00 * src_r[i00] + w10 * src_r[i10] + w01 * src_r[i01] + w11 * src_r[i11];

            const int dst_idx = y * dst_w + x;
            dst_b[dst_idx] = (b_val - 127.0f) / 255.0f;
            dst_g[dst_idx] = (g_val - 127.0f) / 255.0f;
            dst_r[dst_idx] = (r_val - 127.0f) / 255.0f;
        }
    }
}

} // namespace Gaze

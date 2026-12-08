#include "doctest.h"
#include "raw_frame.hpp"
#include "raw_frame_sampler.hpp"
#include "gaze_frame_data.hpp"
#include "gaze_pipeline_core.hpp"
#include "gaze_tracking_pipeline.hpp"
#include "pipeline_config.hpp"
#include "math_defs.hpp"
#include "test_utils.hpp"

#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

using namespace Gaze;
using GazeTest::file_exists;
using GazeTest::load_test_image;
using GazeTest::TestImage;

namespace {

std::string resolve_model(const std::string &rel) {
    return GazeTest::resolve_test_path(rel);
}

void yuv_coeff_for_range(ColorRange range, double &kr, double &kb, double &y_off, double &y_scale, double &uv_scale) {
    if (range == ColorRange::FULL) {
        kr = 0.299;
        kb = 0.114;
        y_off = 0.0;
        y_scale = 255.0;
        uv_scale = 255.0;
    } else if (range == ColorRange::VIDEO_BT601) {
        kr = 0.299;
        kb = 0.114;
        y_off = 16.0;
        y_scale = 219.0;
        uv_scale = 224.0;
    } else {
        kr = 0.2126;
        kb = 0.0722;
        y_off = 16.0;
        y_scale = 219.0;
        uv_scale = 224.0;
    }
}

void encode_bgr_to_yuv_pixel(uint8_t b, uint8_t g, uint8_t r, ColorRange range, uint8_t &out_y, uint8_t &out_u, uint8_t &out_v) {
    double kr = 0.0, kb = 0.0, y_off = 0.0, y_scale = 0.0, uv_scale = 0.0;
    yuv_coeff_for_range(range, kr, kb, y_off, y_scale, uv_scale);
    const double kg = 1.0 - kr - kb;

    const double rn = r / 255.0;
    const double gn = g / 255.0;
    const double bn = b / 255.0;
    const double yp = kr * rn + kg * gn + kb * bn;
    const double pb = 0.5 * (bn - yp) / (1.0 - kb);
    const double pr = 0.5 * (rn - yp) / (1.0 - kr);

    const double yv = std::round(y_off + y_scale * yp);
    const double uv = std::round(128.0 + uv_scale * pb);
    const double vv = std::round(128.0 + uv_scale * pr);

    out_y = static_cast<uint8_t>(std::clamp(yv, 0.0, 255.0));
    out_u = static_cast<uint8_t>(std::clamp(uv, 0.0, 255.0));
    out_v = static_cast<uint8_t>(std::clamp(vv, 0.0, 255.0));
}

std::vector<uint8_t> make_gradient_bgr(int w, int h) {
    std::vector<uint8_t> bgr(static_cast<size_t>(w) * h * 3, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t b = static_cast<uint8_t>((x * 255) / std::max(1, w - 1));
            const uint8_t g = static_cast<uint8_t>((y * 255) / std::max(1, h - 1));
            const uint8_t r = static_cast<uint8_t>(((x + y) * 255) / std::max(1, w + h - 2));
            const size_t idx = (static_cast<size_t>(y) * w + x) * 3;
            bgr[idx + 0] = b;
            bgr[idx + 1] = g;
            bgr[idx + 2] = r;
        }
    }
    return bgr;
}

std::vector<uint8_t> make_checker_bgr(int w, int h) {
    std::vector<uint8_t> bgr(static_cast<size_t>(w) * h * 3, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int block = ((x / 16) + (y / 16)) & 1;
            const size_t idx = (static_cast<size_t>(y) * w + x) * 3;
            bgr[idx + 0] = block ? 220 : 35;
            bgr[idx + 1] = block ? 70 : 190;
            bgr[idx + 2] = block ? 40 : 215;
        }
    }
    return bgr;
}

void encode_bgr_to_nv12(
    const uint8_t *bgr,
    int w,
    int h,
    ColorRange range,
    int32_t y_stride,
    int32_t uv_stride,
    std::vector<uint8_t> &y_plane,
    std::vector<uint8_t> &uv_plane
) {
    const int uv_h = (h + 1) / 2;
    const int uv_w = (w + 1) / 2;
    y_plane.assign(static_cast<size_t>(y_stride) * h, 0);
    uv_plane.assign(static_cast<size_t>(uv_stride) * uv_h, 128);

    std::vector<uint8_t> full_u(static_cast<size_t>(w) * h, 128);
    std::vector<uint8_t> full_v(static_cast<size_t>(w) * h, 128);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t idx = (static_cast<size_t>(y) * w + x) * 3;
            uint8_t yy = 0, uu = 128, vv = 128;
            encode_bgr_to_yuv_pixel(bgr[idx + 0], bgr[idx + 1], bgr[idx + 2], range, yy, uu, vv);
            y_plane[static_cast<size_t>(y) * y_stride + x] = yy;
            full_u[static_cast<size_t>(y) * w + x] = uu;
            full_v[static_cast<size_t>(y) * w + x] = vv;
        }
    }

    for (int cy = 0; cy < uv_h; ++cy) {
        for (int cx = 0; cx < uv_w; ++cx) {
            int sum_u = 0;
            int sum_v = 0;
            int cnt = 0;
            for (int dy = 0; dy < 2; ++dy) {
                const int sy = std::min(h - 1, cy * 2 + dy);
                for (int dx = 0; dx < 2; ++dx) {
                    const int sx = std::min(w - 1, cx * 2 + dx);
                    sum_u += full_u[static_cast<size_t>(sy) * w + sx];
                    sum_v += full_v[static_cast<size_t>(sy) * w + sx];
                    ++cnt;
                }
            }
            const size_t off = static_cast<size_t>(cy) * uv_stride + static_cast<size_t>(cx) * 2;
            uv_plane[off + 0] = static_cast<uint8_t>((sum_u + cnt / 2) / cnt);
            uv_plane[off + 1] = static_cast<uint8_t>((sum_v + cnt / 2) / cnt);
        }
    }
}

} // namespace

TEST_CASE("RawFrameView Fail-Fast Contract Validation") {
    std::vector<uint8_t> buf(640 * 480 * 4, 42);

    // Valid packed BGR8 / RGBA8 / NV12 / I420
    RawFrameView valid_bgr = RawFrameView::from_bgr8(buf.data(), 640, 480);
    CHECK(valid_bgr.is_valid());
    CHECK(valid_bgr.strides[0] == 640 * 3);

    RawFrameView bad_unknown;
    CHECK_FALSE(bad_unknown.is_valid());

    RawFrameView bad_null = valid_bgr;
    bad_null.planes[0] = nullptr;
    CHECK_FALSE(bad_null.is_valid());

    RawFrameView bad_dims = valid_bgr;
    bad_dims.width = 0;
    CHECK_FALSE(bad_dims.is_valid());
    bad_dims.width = 9000;
    CHECK_FALSE(bad_dims.is_valid());

    RawFrameView bad_stride = valid_bgr;
    bad_stride.strides[0] = 640 * 3 - 1;
    CHECK_FALSE(bad_stride.is_valid());
    bad_stride.strides[0] = 0;
    CHECK_FALSE(bad_stride.is_valid());
    bad_stride.strides[0] = INT32_MIN;
    CHECK_FALSE(bad_stride.is_valid());

    // Negative bottom-up stride via from_packed_buffer
    RawFrameView truncated = RawFrameView::from_packed_buffer(
        PixelFormat::BGR8, buf.data(), 640 * 480 * 3 - 1, 640, 480, -(640 * 3)
    );
    CHECK_FALSE(truncated.is_valid());

    RawFrameView bottom_up = RawFrameView::from_packed_buffer(
        PixelFormat::BGR8, buf.data(), 640 * 480 * 3, 640, 480, -(640 * 3)
    );
    CHECK(bottom_up.is_valid());
    CHECK(bottom_up.strides[0] == -(640 * 3));
    CHECK(bottom_up.planes[0] == buf.data() + static_cast<size_t>(479) * (640 * 3));

    // NV12 / I420 plane validation
    std::vector<uint8_t> y(640 * 480, 128), u(320 * 240 * 2, 128), v(320 * 240 * 2, 128);
    CHECK(RawFrameView::from_nv12(y.data(), 640, u.data(), 640, 640, 480).is_valid());
    CHECK_FALSE(RawFrameView::from_nv12(y.data(), 640, nullptr, 640, 640, 480).is_valid());
    CHECK_FALSE(RawFrameView::from_nv12(y.data(), 640, u.data(), 639, 640, 480).is_valid());

    CHECK(RawFrameView::from_i420(y.data(), 640, u.data(), 320, v.data(), 320, 640, 480, 1).is_valid());
    CHECK(RawFrameView::from_i420(y.data(), 640, u.data(), 640, v.data(), 640, 640, 480, 2).is_valid());
    CHECK_FALSE(RawFrameView::from_i420(y.data(), 640, u.data(), 320, v.data(), 320, 640, 480, 0).is_valid());
    CHECK_FALSE(RawFrameView::from_i420(y.data(), 640, u.data(), 320, v.data(), 320, 640, 480, 2).is_valid()); // u_stride < 320*2-1
    CHECK_FALSE(RawFrameView::from_i420(y.data(), 640, u.data(), 320, nullptr, 320, 640, 480, 1).is_valid());

    RawFrameView bad_yuy2;
    bad_yuy2.format = PixelFormat::YUY2;
    bad_yuy2.width = 641;
    bad_yuy2.height = 480;
    bad_yuy2.planes[0] = buf.data();
    bad_yuy2.strides[0] = 642 * 2;
    CHECK(bad_yuy2.is_valid());
    bad_yuy2.strides[0] = 641 * 2; // Insufficient bytes for odd macro-pixel tail (needs 642 * 2)
    CHECK_FALSE(bad_yuy2.is_valid());
}

TEST_CASE("RawFrameLease RAII Lifecycle and Pipeline Eviction Accounting") {
    std::atomic<int> created{0};
    std::atomic<int> released{0};

    auto release_counter = [](void *handle) {
        auto *cnt = static_cast<std::atomic<int> *>(handle);
        if (cnt) {
            cnt->fetch_add(1, std::memory_order_relaxed);
        }
    };

    std::vector<uint8_t> dummy(16 * 16 * 3, 77);
    {
        RawFrameLease a;
        a.view = RawFrameView::from_bgr8(dummy.data(), 16, 16);
        a.timestamp = 1.25;
        a.native_handle = &released;
        a.release_fn = release_counter;
        created.fetch_add(1);

        RawFrameLease b(std::move(a));
        CHECK_FALSE(a.is_valid());
        CHECK(a.native_handle == nullptr);
        CHECK(b.is_valid());
        CHECK(released.load() == 0);

        RawFrameLease c;
        c.view = RawFrameView::from_bgr8(dummy.data(), 16, 16);
        c.native_handle = &released;
        c.release_fn = release_counter;
        created.fetch_add(1);

        c = std::move(b);
        CHECK(released.load() == 1); // Prior lease in c must be released on move-assign
        CHECK_FALSE(b.is_valid());
        CHECK(c.is_valid());

        c.reset();
        CHECK(released.load() == 2);
        c.reset(); // Double reset must be idempotent
        CHECK(released.load() == 2);
    }
    CHECK(created.load() == released.load());

    // Verify pipeline evictions, clear_work_queue(), and stop() never leak a RawFrameLease
    std::string yunet_path = resolve_model("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = resolve_model("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = resolve_model("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = resolve_model("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");
    REQUIRE(file_exists(yunet_path));

    created.store(0);
    released.store(0);
    {
        GazeTrackingPipeline pipeline;
        REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));
        pipeline.start();

        std::vector<uint8_t> solid(640 * 480 * 3, 128);
        for (int i = 0; i < 6; ++i) {
            GazeFrameData *slot = pipeline.frame_pool.take();
            if (!slot) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                GazeFrameData *completed = nullptr;
                if (pipeline.pop_result(&completed) && completed) {
                    pipeline.frame_pool.release(completed);
                }
                slot = pipeline.frame_pool.take();
            }
            if (!slot) {
                continue;
            }
            slot->set_cpu_frame(solid.data(), 640, 480, PixelFormat::BGR8, 0.033 * (i + 1));
            created.fetch_add(1);
            slot->raw_frame.native_handle = &released;
            slot->raw_frame.release_fn = release_counter;
            pipeline.push_frame_request(slot);
        }

        pipeline.clear_work_queue();
        GazeFrameData *rem = nullptr;
        while (pipeline.pop_result(&rem)) {
            if (rem) {
                pipeline.frame_pool.release(rem);
            }
        }
        pipeline.stop();
    }
    CHECK(created.load() > 0);
    CHECK(released.load() == created.load());
}

TEST_CASE("RawFrameSampler Multi-Format Accuracy on Even 640x480 and Odd 325x241 Fixtures") {
    const int dims[2][2] = {{640, 480}, {325, 241}};
    for (int d_idx = 0; d_idx < 2; ++d_idx) {
        const int w = dims[d_idx][0];
        const int h = dims[d_idx][1];
        const std::vector<uint8_t> gt_bgr = make_gradient_bgr(w, h);
        const size_t n_pix = static_cast<size_t>(w) * h;

        std::vector<float> gt_nchw(n_pix * 3, 0.0f);
        REQUIRE(sample_raw_to_bgr_tensor_f32(
            RawFrameView::from_bgr8(gt_bgr.data(), w, h),
            0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
            gt_nchw.data(), w, h, false));

        // 1. Padded positive BGR8 stride + negative bottom-up DIB stride
        const int32_t padded_stride = ((w * 3 + 15) / 16) * 16;
        std::vector<uint8_t> padded_bgr(static_cast<size_t>(padded_stride) * h, 0xAA);
        std::vector<uint8_t> bottom_up_bgr(static_cast<size_t>(padded_stride) * h, 0xBB);
        for (int y = 0; y < h; ++y) {
            std::memcpy(padded_bgr.data() + static_cast<size_t>(y) * padded_stride,
                        gt_bgr.data() + static_cast<size_t>(y) * w * 3,
                        static_cast<size_t>(w) * 3);
            std::memcpy(bottom_up_bgr.data() + static_cast<size_t>(h - 1 - y) * padded_stride,
                        gt_bgr.data() + static_cast<size_t>(y) * w * 3,
                        static_cast<size_t>(w) * 3);
        }

        std::vector<float> out_tensor(n_pix * 3, 0.0f);
        REQUIRE(sample_raw_to_bgr_tensor_f32(
            RawFrameView::from_packed_buffer(PixelFormat::BGR8, padded_bgr.data(), padded_bgr.size(), w, h, padded_stride),
            0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
            out_tensor.data(), w, h, false));
        for (size_t i = 0; i < out_tensor.size(); ++i) {
            CHECK(std::abs(out_tensor[i] - gt_nchw[i]) <= 1e-4f);
        }

        REQUIRE(sample_raw_to_bgr_tensor_f32(
            RawFrameView::from_packed_buffer(PixelFormat::BGR8, bottom_up_bgr.data(), bottom_up_bgr.size(), w, h, -padded_stride),
            0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
            out_tensor.data(), w, h, false));
        for (size_t i = 0; i < out_tensor.size(); ++i) {
            CHECK(std::abs(out_tensor[i] - gt_nchw[i]) <= 1e-4f);
        }

        // 2. RGB8, BGRA8, RGBA8 exactness (with non-trivial padding bytes)
        const int32_t stride4 = w * 4 + 8;
        std::vector<uint8_t> rgb8(n_pix * 3, 0);
        std::vector<uint8_t> bgra8(static_cast<size_t>(stride4) * h, 0xFF);
        std::vector<uint8_t> rgba8(static_cast<size_t>(stride4) * h, 0xFF);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t s = (static_cast<size_t>(y) * w + x) * 3;
                const uint8_t b = gt_bgr[s + 0], g = gt_bgr[s + 1], r = gt_bgr[s + 2];
                rgb8[s + 0] = r; rgb8[s + 1] = g; rgb8[s + 2] = b;
                const size_t d4 = static_cast<size_t>(y) * stride4 + static_cast<size_t>(x) * 4;
                bgra8[d4 + 0] = b; bgra8[d4 + 1] = g; bgra8[d4 + 2] = r; bgra8[d4 + 3] = 255;
                rgba8[d4 + 0] = r; rgba8[d4 + 1] = g; rgba8[d4 + 2] = b; rgba8[d4 + 3] = 255;
            }
        }

        for (PixelFormat fmt : {PixelFormat::RGB8, PixelFormat::BGRA8, PixelFormat::RGBA8}) {
            const uint8_t *ptr = (fmt == PixelFormat::RGB8) ? rgb8.data() : ((fmt == PixelFormat::BGRA8) ? bgra8.data() : rgba8.data());
            const size_t len = (fmt == PixelFormat::RGB8) ? rgb8.size() : bgra8.size();
            const int32_t st = (fmt == PixelFormat::RGB8) ? (w * 3) : stride4;
            REQUIRE(sample_raw_to_bgr_tensor_f32(
                RawFrameView::from_packed_buffer(fmt, ptr, len, w, h, st),
                0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
                out_tensor.data(), w, h, false));
            for (size_t i = 0; i < out_tensor.size(); ++i) {
                CHECK(std::abs(out_tensor[i] - gt_nchw[i]) <= 1e-4f);
            }
        }

        // 3. R8 grayscale exactness
        std::vector<uint8_t> r8(n_pix, 0);
        for (size_t i = 0; i < n_pix; ++i) r8[i] = static_cast<uint8_t>(i % 256);
        REQUIRE(sample_raw_to_bgr_tensor_f32(
            RawFrameView::from_packed_buffer(PixelFormat::R8, r8.data(), r8.size(), w, h, w),
            0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
            out_tensor.data(), w, h, false));
        for (size_t i = 0; i < n_pix; ++i) {
            CHECK(std::abs(out_tensor[i] - static_cast<float>(r8[i])) <= 1e-4f);
            CHECK(std::abs(out_tensor[n_pix + i] - static_cast<float>(r8[i])) <= 1e-4f);
            CHECK(std::abs(out_tensor[2 * n_pix + i] - static_cast<float>(r8[i])) <= 1e-4f);
        }

        // 4. NV12 across FULL, VIDEO_BT601, VIDEO_BT709 with padded strides (smooth gradient <= 2/255)
        for (ColorRange range : {ColorRange::FULL, ColorRange::VIDEO_BT601, ColorRange::VIDEO_BT709}) {
            const int32_t y_stride = w + 17;
            const int32_t uv_stride = ((w + 1) / 2) * 2 + 16;
            std::vector<uint8_t> y_plane, uv_plane;
            encode_bgr_to_nv12(gt_bgr.data(), w, h, range, y_stride, uv_stride, y_plane, uv_plane);
            REQUIRE(sample_raw_to_bgr_tensor_f32(
                RawFrameView::from_nv12(y_plane.data(), y_stride, uv_plane.data(), uv_stride, w, h, range),
                0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
                out_tensor.data(), w, h, false));
            float max_diff = 0.0f;
            for (size_t i = 0; i < out_tensor.size(); ++i) {
                max_diff = std::max(max_diff, std::abs(out_tensor[i] - gt_nchw[i]));
            }
            const float limit = (range == ColorRange::FULL) ? 3.0f : 4.0f;
            CHECK(max_diff <= limit); // Subsampled chroma + 8-bit video/full YUV quantization + u8 truncation
        }

        // 5. I420 (uv_pixel_stride = 1 and 2)
        const int uv_w = (w + 1) / 2;
        const int uv_h = (h + 1) / 2;
        std::vector<uint8_t> y_nv, uv_nv;
        encode_bgr_to_nv12(gt_bgr.data(), w, h, ColorRange::FULL, w, uv_w * 2, y_nv, uv_nv);
        std::vector<uint8_t> u_p1(static_cast<size_t>(uv_w) * uv_h), v_p1(static_cast<size_t>(uv_w) * uv_h);
        for (size_t i = 0; i < u_p1.size(); ++i) {
            u_p1[i] = uv_nv[i * 2 + 0];
            v_p1[i] = uv_nv[i * 2 + 1];
        }
        REQUIRE(sample_raw_to_bgr_tensor_f32(
            RawFrameView::from_i420(y_nv.data(), w, u_p1.data(), uv_w, v_p1.data(), uv_w, w, h, 1, ColorRange::FULL),
            0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
            out_tensor.data(), w, h, false));
        for (size_t i = 0; i < out_tensor.size(); ++i) {
            CHECK(std::abs(out_tensor[i] - gt_nchw[i]) <= 3.0f);
        }
        // I420 with uv_pixel_stride = 2 directly over NV12 interleaved planes
        REQUIRE(sample_raw_to_bgr_tensor_f32(
            RawFrameView::from_i420(y_nv.data(), w, uv_nv.data(), uv_w * 2, uv_nv.data() + 1, uv_w * 2, w, h, 2, ColorRange::FULL),
            0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
            out_tensor.data(), w, h, false));
        for (size_t i = 0; i < out_tensor.size(); ++i) {
            CHECK(std::abs(out_tensor[i] - gt_nchw[i]) <= 3.0f);
        }

        // 6. YUY2 packed 4:2:2
        const int32_t yuy2_stride = ((w + 1) / 2) * 4 + 8;
        std::vector<uint8_t> yuy2(static_cast<size_t>(yuy2_stride) * h, 0);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; x += 2) {
                const size_t i0 = (static_cast<size_t>(y) * w + x) * 3;
                const int x1 = std::min(w - 1, x + 1);
                const size_t i1 = (static_cast<size_t>(y) * w + x1) * 3;
                uint8_t y0 = 0, u0 = 128, v0 = 128, y1 = 0, u1 = 128, v1 = 128;
                encode_bgr_to_yuv_pixel(gt_bgr[i0 + 0], gt_bgr[i0 + 1], gt_bgr[i0 + 2], ColorRange::VIDEO_BT601, y0, u0, v0);
                encode_bgr_to_yuv_pixel(gt_bgr[i1 + 0], gt_bgr[i1 + 1], gt_bgr[i1 + 2], ColorRange::VIDEO_BT601, y1, u1, v1);
                const size_t d = static_cast<size_t>(y) * yuy2_stride + static_cast<size_t>(x / 2) * 4;
                yuy2[d + 0] = y0;
                yuy2[d + 1] = static_cast<uint8_t>((u0 + u1) / 2);
                yuy2[d + 2] = y1;
                yuy2[d + 3] = static_cast<uint8_t>((v0 + v1) / 2);
            }
        }
        RawFrameView yuy2_view;
        yuy2_view.format = PixelFormat::YUY2;
        yuy2_view.color_range = ColorRange::VIDEO_BT601;
        yuy2_view.width = w;
        yuy2_view.height = h;
        yuy2_view.planes[0] = yuy2.data();
        yuy2_view.strides[0] = yuy2_stride;
        REQUIRE(sample_raw_to_bgr_tensor_f32(
            yuy2_view, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0,
            out_tensor.data(), w, h, false));
        for (size_t i = 0; i < out_tensor.size(); ++i) {
            CHECK(std::abs(out_tensor[i] - gt_nchw[i]) <= 4.0f);
        }
    }
}

TEST_CASE("RawFrameSampler Fused Affine Parity Across Orthogonal Rolls, Continuous Unroll & HFlip") {
    const int w = 160, h = 120;
    const std::vector<uint8_t> bgr = make_checker_bgr(w, h);
    const RawFrameView raw = RawFrameView::from_bgr8(bgr.data(), w, h);

    for (double roll_deg : {0.0, 90.0, 180.0, 270.0}) {
        std::vector<uint8_t> ref_oriented;
        int ow = w, oh = h;
        rotate_image_orthogonal_bgr(bgr.data(), w, h, ref_oriented, normalize_orthogonal_roll_deg(roll_deg), ow, oh);

        const float hint_rad = 0.22f;
        std::vector<uint8_t> ref_crop_bgr(60 * 60 * 3, 0);
        const float cx = 20.0f, cy = 15.0f, cw = 80.0f, ch = 80.0f;
        crop_and_resize_bgr_with_unroll(ref_oriented.data(), ow, oh, cx, cy, cw, ch, +hint_rad, ref_crop_bgr.data(), 60, 60);

        std::vector<float> fused_tensor(3 * 60 * 60, 0.0f);
        REQUIRE(sample_raw_to_bgr_tensor_f32(raw, roll_deg, cx, cy, cw, ch, +hint_rad, fused_tensor.data(), 60, 60, false));

        // Direct RGB8 debug preview also matches oriented dimensions without full-frame copy
        std::vector<uint8_t> preview_rgb(static_cast<size_t>(ow) * oh * 3, 0);
        REQUIRE(sample_raw_to_rgb8(raw, roll_deg, 0.0f, 0.0f, static_cast<float>(ow), static_cast<float>(oh), 0.0, preview_rgb.data(), ow, oh));
        for (int i = 0; i < ow * oh; ++i) {
            CHECK(preview_rgb[i * 3 + 0] == ref_oriented[i * 3 + 2]);
            CHECK(preview_rgb[i * 3 + 1] == ref_oriented[i * 3 + 1]);
            CHECK(preview_rgb[i * 3 + 2] == ref_oriented[i * 3 + 0]);
        }

        // Check interior pixels against single-pass crop_and_resize_bgr_with_unroll reference
        float max_diff = 0.0f;
        for (int py = 4; py < 56; ++py) {
            for (int px = 4; px < 56; ++px) {
                const int idx = py * 60 + px;
                max_diff = std::max(max_diff, std::abs(fused_tensor[idx] - static_cast<float>(ref_crop_bgr[idx * 3 + 0])));
            }
        }
        CHECK(max_diff <= 1.0f);

        // NHWC layout parity
        std::vector<float> nhwc_tensor(3 * 60 * 60, 0.0f);
        REQUIRE(sample_raw_to_bgr_tensor_f32(raw, roll_deg, cx, cy, cw, ch, +hint_rad, nhwc_tensor.data(), 60, 60, true));
        for (int i = 0; i < 60 * 60; ++i) {
            CHECK(nhwc_tensor[i * 3 + 0] == doctest::Approx(fused_tensor[i]));
            CHECK(nhwc_tensor[i * 3 + 1] == doctest::Approx(fused_tensor[3600 + i]));
            CHECK(nhwc_tensor[i * 3 + 2] == doctest::Approx(fused_tensor[7200 + i]));
        }
    }

    // Horizontal flip verification
    RawFrameView flipped = raw;
    flipped.horizontal_flip = true;
    std::vector<uint8_t> flip_rgb(static_cast<size_t>(w) * h * 3, 0);
    REQUIRE(sample_raw_to_rgb8(flipped, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, flip_rgb.data(), w, h));
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t s = (static_cast<size_t>(y) * w + (w - 1 - x)) * 3;
            const size_t d = (static_cast<size_t>(y) * w + x) * 3;
            CHECK(flip_rgb[d + 0] == bgr[s + 2]);
            CHECK(flip_rgb[d + 1] == bgr[s + 1]);
            CHECK(flip_rgb[d + 2] == bgr[s + 0]);
        }
    }
}

TEST_CASE("RawFrameSampler 60->32 Eye Downsampler and End-to-End Multi-Format 4-Model Parity") {
    std::string yunet_path = resolve_model("project/addons/godot-gaze/models/face_detection_yunet_2023mar.ort");
    std::string gaze_path = resolve_model("project/addons/godot-gaze/models/gaze-estimation-adas-0002.ort");
    std::string eye_state_path = resolve_model("project/addons/godot-gaze/models/open_closed_eye.ort");
    std::string lm_path = resolve_model("project/addons/godot-gaze/models/facial-landmarks-35-adas-0002.ort");
    REQUIRE(file_exists(yunet_path));

    // Downsampler normalization test
    std::vector<float> solid_60(3 * 60 * 60, 0.0f);
    for (int i = 0; i < 3600; ++i) {
        solid_60[i] = 0.0f;
        solid_60[3600 + i] = 127.0f;
        solid_60[7200 + i] = 255.0f;
    }
    std::vector<float> eye_32(3 * 32 * 32, 0.0f);
    downsample_nchw_60_to_eye_state_32(solid_60.data(), eye_32.data());
    CHECK(eye_32[0] == doctest::Approx(-127.0f / 255.0f).epsilon(1e-4));
    CHECK(eye_32[1024] == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(eye_32[2048] == doctest::Approx((255.0f - 127.0f) / 255.0f).epsilon(1e-4));

    std::vector<uint8_t> solid_rgb(60 * 60 * 3, 0);
    pack_bgr_nchw_f32_to_rgb8(solid_60.data(), solid_rgb.data(), 60, 60);
    CHECK(solid_rgb[0] == 255);
    CHECK(solid_rgb[1] == 127);
    CHECK(solid_rgb[2] == 0);

    // 4-model parity: self_center.jpg across BGR8, BGRA8, and NV12 (including capture_debug_outputs gating)
    GazeTrackingPipeline pipeline;
    REQUIRE(pipeline.initialize(yunet_path, gaze_path, eye_state_path, lm_path));

    TestImage center_img = load_test_image("tests/resources/self_center.jpg");
    REQUIRE(center_img.valid());

    GazeFrameData d_bgr;
    d_bgr.set_cpu_frame(center_img.data.data(), center_img.width, center_img.height, PixelFormat::BGR8, 1.0);
    pipeline.process_frame_synchronous(&d_bgr);
    REQUIRE(d_bgr.face_detected);
    REQUIRE(d_bgr.gaze_success);
    CHECK_FALSE(d_bgr.has_debug_preview);
    CHECK_FALSE(d_bgr.has_debug_crops);

    // BGRA8
    pipeline.reset_tracker();
    std::vector<uint8_t> bgra(static_cast<size_t>(center_img.width) * center_img.height * 4, 255);
    for (int i = 0; i < center_img.width * center_img.height; ++i) {
        bgra[i * 4 + 0] = center_img.data[i * 3 + 0];
        bgra[i * 4 + 1] = center_img.data[i * 3 + 1];
        bgra[i * 4 + 2] = center_img.data[i * 3 + 2];
    }
    GazeFrameData d_bgra;
    d_bgra.set_cpu_frame(bgra.data(), center_img.width, center_img.height, PixelFormat::BGRA8, 1.0);
    pipeline.process_frame_synchronous(&d_bgra);
    REQUIRE(d_bgra.face_detected);
    REQUIRE(d_bgra.gaze_success);
    CHECK((d_bgra.gaze_direction - d_bgr.gaze_direction).length() < 0.005);

    // NV12
    pipeline.reset_tracker();
    const int uv_stride = ((center_img.width + 1) / 2) * 2;
    std::vector<uint8_t> y_plane, uv_plane;
    encode_bgr_to_nv12(center_img.data.data(), center_img.width, center_img.height, ColorRange::FULL, center_img.width, uv_stride, y_plane, uv_plane);
    GazeFrameData d_nv12;
    d_nv12.raw_frame.view = RawFrameView::from_nv12(y_plane.data(), center_img.width, uv_plane.data(), uv_stride, center_img.width, center_img.height, ColorRange::FULL);
    d_nv12.camera_width = center_img.width;
    d_nv12.camera_height = center_img.height;
    d_nv12.timestamp = 1.0;
    pipeline.process_frame_synchronous(&d_nv12);
    REQUIRE(d_nv12.face_detected);
    REQUIRE(d_nv12.gaze_success);
    CHECK((d_nv12.gaze_direction - d_bgr.gaze_direction).length() < 0.05);
    CHECK((d_nv12.head_translation - d_bgr.head_translation).length() < 10.0);

    // Eye openness strict separation in NV12
    auto eval_wink_nv12 = [&](const std::string &path, bool two_frame_tracking, float &out_l, float &out_r) {
        pipeline.reset_tracker();
        TestImage img = load_test_image(path);
        REQUIRE(img.valid());
        const int uvs = ((img.width + 1) / 2) * 2;
        std::vector<uint8_t> yp, uvp;
        encode_bgr_to_nv12(img.data.data(), img.width, img.height, ColorRange::FULL, img.width, uvs, yp, uvp);
        GazeFrameData df;
        df.raw_frame.view = RawFrameView::from_nv12(yp.data(), img.width, uvp.data(), uvs, img.width, img.height, ColorRange::FULL);
        df.camera_width = img.width;
        df.camera_height = img.height;
        df.timestamp = 1.0;
        df.auto_roll_enabled = two_frame_tracking;
        pipeline.process_frame_synchronous(&df);
        if (two_frame_tracking) {
            df.raw_frame.view = RawFrameView::from_nv12(yp.data(), img.width, uvp.data(), uvs, img.width, img.height, ColorRange::FULL);
            df.timestamp = 1.033;
            pipeline.process_frame_synchronous(&df);
        }
        REQUIRE(df.face_detected);
        out_l = df.left_eye_openness;
        out_r = df.right_eye_openness;
    };

    float l = 0, r = 0;
    eval_wink_nv12("tests/resources/eyes_both_open.jpg", false, l, r);
    CHECK(l >= 0.70f);
    CHECK(r >= 0.70f);
    eval_wink_nv12("tests/resources/eyes_both_wink.jpg", false, l, r);
    CHECK(l <= 0.20f);
    CHECK(r <= 0.20f);
    eval_wink_nv12("tests/resources/eyes_anatomical_left_wink.jpg", false, l, r);
    CHECK(l <= 0.20f);
    CHECK(r >= 0.70f);
    CHECK((r - l) >= 0.50f);
    eval_wink_nv12("tests/resources/eyes_anatomical_right_wink.jpg", true, l, r);
    CHECK(r <= 0.35f);
    CHECK(l >= 0.70f);
    CHECK((l - r) >= 0.50f);

    // Debug outputs gating + orientation on landscape_center.jpg with camera_roll_deg = -90
    pipeline.reset_tracker();
    TestImage landscape = load_test_image("tests/resources/landscape_center.jpg");
    REQUIRE(landscape.valid());

    PipelineConfig cfg;
    cfg.debug_preview_width = 180;
    cfg.debug_preview_height = 320;
    pipeline.set_config(cfg);

    std::vector<uint8_t> left_buf(EYE_CROP_BYTES, 0x3C);
    std::vector<uint8_t> right_buf(EYE_CROP_BYTES, 0x3C);
    GazeFrameData d_dbg;
    d_dbg.set_cpu_frame(landscape.data.data(), landscape.width, landscape.height, PixelFormat::BGR8, 2.0);
    d_dbg.camera_roll_deg = -90.0;
    d_dbg.camera_focal_length_px = calculate_default_focal_length(1920.0, 65.0);
    d_dbg.capture_debug_outputs = true;
    d_dbg.left_eye_buffer = left_buf.data();
    d_dbg.right_eye_buffer = right_buf.data();
    pipeline.process_frame_synchronous(&d_dbg);
    REQUIRE(d_dbg.face_detected);
    CHECK(d_dbg.camera_width == 1080);
    CHECK(d_dbg.camera_height == 1920);
    CHECK(d_dbg.has_debug_preview);
    CHECK(d_dbg.debug_preview_width == 180);
    CHECK(d_dbg.debug_preview_height == 320);
    CHECK(d_dbg.debug_preview_rgb.size() == 180 * 320 * 3);
    CHECK(d_dbg.has_debug_crops);
    CHECK(left_buf[0] != 0x3C);
    CHECK(right_buf[0] != 0x3C);
}

TEST_CASE("RawFrameSampler YUV Formats and ColorRange Parity Across Axis-Aligned and Affine Paths") {
    constexpr int W = 97;
    constexpr int H = 75;
    std::vector<uint8_t> bgr(static_cast<size_t>(W) * H * 3, 0);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const size_t idx = (static_cast<size_t>(y) * W + x) * 3;
            if (x < 24 && y < 24) {
                // Near-black clamping boundary
                bgr[idx + 0] = 2;
                bgr[idx + 1] = 1;
                bgr[idx + 2] = 0;
            } else if (x >= W - 24 && y >= H - 24) {
                // Near-white clamping boundary
                bgr[idx + 0] = 254;
                bgr[idx + 1] = 255;
                bgr[idx + 2] = 253;
            } else {
                bgr[idx + 0] = static_cast<uint8_t>((x * 255) / (W - 1));
                bgr[idx + 1] = static_cast<uint8_t>((y * 255) / (H - 1));
                bgr[idx + 2] = static_cast<uint8_t>(((x + y) * 255) / (W + H - 2));
            }
        }
    }

    const RawFrameView ref_view = RawFrameView::from_packed_buffer(PixelFormat::BGR8, bgr.data(), bgr.size(), W, H);
    REQUIRE(ref_view.is_valid());

    constexpr int DW = 48;
    constexpr int DH = 36;
    const ColorRange ranges[] = {ColorRange::FULL, ColorRange::VIDEO_BT601, ColorRange::VIDEO_BT709};

    for (ColorRange range : ranges) {
        CAPTURE(static_cast<int>(range));

        // Build NV12 (with padded strides), I420 (uv_pixel_stride=1 and 2), and YUY2 views
        const int y_stride = W + 7;
        const int uv_w = (W + 1) / 2;
        const int uv_h = (H + 1) / 2;
        const int nv12_uv_stride = uv_w * 2 + 6;
        std::vector<uint8_t> nv12_y, nv12_uv;
        encode_bgr_to_nv12(bgr.data(), W, H, range, y_stride, nv12_uv_stride, nv12_y, nv12_uv);
        RawFrameView nv12_view = RawFrameView::from_nv12(nv12_y.data(), y_stride, nv12_uv.data(), nv12_uv_stride, W, H, range);
        REQUIRE(nv12_view.is_valid());

        // I420 planar (uv_pixel_stride = 1)
        const int p_uv_stride = uv_w + 5;
        std::vector<uint8_t> i420_u(static_cast<size_t>(p_uv_stride) * uv_h, 128);
        std::vector<uint8_t> i420_v(static_cast<size_t>(p_uv_stride) * uv_h, 128);
        // I420 semi-planar (uv_pixel_stride = 2)
        const int sp_uv_stride = uv_w * 2 + 4;
        std::vector<uint8_t> i420_sp_u(static_cast<size_t>(sp_uv_stride) * uv_h, 0);
        std::vector<uint8_t> i420_sp_v(static_cast<size_t>(sp_uv_stride) * uv_h, 0);
        for (int cy = 0; cy < uv_h; ++cy) {
            for (int cx = 0; cx < uv_w; ++cx) {
                const uint8_t u_val = nv12_uv[static_cast<size_t>(cy) * nv12_uv_stride + cx * 2 + 0];
                const uint8_t v_val = nv12_uv[static_cast<size_t>(cy) * nv12_uv_stride + cx * 2 + 1];
                i420_u[static_cast<size_t>(cy) * p_uv_stride + cx] = u_val;
                i420_v[static_cast<size_t>(cy) * p_uv_stride + cx] = v_val;
                i420_sp_u[static_cast<size_t>(cy) * sp_uv_stride + cx * 2] = u_val;
                i420_sp_v[static_cast<size_t>(cy) * sp_uv_stride + cx * 2] = v_val;
            }
        }

        RawFrameView i420_p_view;
        i420_p_view.format = PixelFormat::I420;
        i420_p_view.color_range = range;
        i420_p_view.width = W;
        i420_p_view.height = H;
        i420_p_view.planes[0] = nv12_y.data();
        i420_p_view.planes[1] = i420_u.data();
        i420_p_view.planes[2] = i420_v.data();
        i420_p_view.strides[0] = y_stride;
        i420_p_view.strides[1] = p_uv_stride;
        i420_p_view.strides[2] = p_uv_stride;
        i420_p_view.uv_pixel_stride = 1;
        REQUIRE(i420_p_view.is_valid());

        RawFrameView i420_sp_view = i420_p_view;
        i420_sp_view.planes[1] = i420_sp_u.data();
        i420_sp_view.planes[2] = i420_sp_v.data();
        i420_sp_view.strides[1] = sp_uv_stride;
        i420_sp_view.strides[2] = sp_uv_stride;
        i420_sp_view.uv_pixel_stride = 2;
        REQUIRE(i420_sp_view.is_valid());

        // YUY2 (4:2:2 packed, padded stride)
        const int yuy2_stride = ((W + 1) / 2) * 4 + 8;
        std::vector<uint8_t> yuy2_buf(static_cast<size_t>(yuy2_stride) * H, 0);
        for (int y = 0; y < H; ++y) {
            for (int cx = 0; cx < (W + 1) / 2; ++cx) {
                const int x0 = cx * 2;
                const int x1 = std::min(W - 1, x0 + 1);
                const size_t i0 = (static_cast<size_t>(y) * W + x0) * 3;
                const size_t i1 = (static_cast<size_t>(y) * W + x1) * 3;
                uint8_t y0 = 0, u0 = 128, v0 = 128, y1 = 0, u1 = 128, v1 = 128;
                encode_bgr_to_yuv_pixel(bgr[i0 + 0], bgr[i0 + 1], bgr[i0 + 2], range, y0, u0, v0);
                encode_bgr_to_yuv_pixel(bgr[i1 + 0], bgr[i1 + 1], bgr[i1 + 2], range, y1, u1, v1);
                const size_t off = static_cast<size_t>(y) * yuy2_stride + static_cast<size_t>(cx) * 4;
                yuy2_buf[off + 0] = y0;
                yuy2_buf[off + 1] = static_cast<uint8_t>((static_cast<int>(u0) + u1 + 1) / 2);
                yuy2_buf[off + 2] = y1;
                yuy2_buf[off + 3] = static_cast<uint8_t>((static_cast<int>(v0) + v1 + 1) / 2);
            }
        }
        RawFrameView yuy2_view;
        yuy2_view.format = PixelFormat::YUY2;
        yuy2_view.color_range = range;
        yuy2_view.width = W;
        yuy2_view.height = H;
        yuy2_view.planes[0] = yuy2_buf.data();
        yuy2_view.strides[0] = yuy2_stride;
        REQUIRE(yuy2_view.is_valid());

        struct ModeCfg {
            const char *label;
            double roll_deg;
            double unroll_rad;
            bool hflip;
        };
        const ModeCfg modes[] = {
            {"axis_aligned", 0.0, 0.0, false},
            {"affine_rot90_unroll_hflip", 90.0, 0.35, true},
        };

        for (const auto &m : modes) {
            CAPTURE(m.label);
            int ori_w = 0, ori_h = 0;
            oriented_frame_size(W, H, m.roll_deg, ori_w, ori_h);

            std::vector<float> ref_f32(static_cast<size_t>(DW) * DH * 3);
            std::vector<uint8_t> ref_rgb(static_cast<size_t>(DW) * DH * 3);
            RawFrameView ref_mode = ref_view;
            ref_mode.horizontal_flip = m.hflip;
            REQUIRE(sample_raw_to_bgr_tensor_f32(ref_mode, m.roll_deg, 4.0f, 3.0f, static_cast<float>(ori_w - 8), static_cast<float>(ori_h - 6), m.unroll_rad, ref_f32.data(), DW, DH, false));
            REQUIRE(sample_raw_to_rgb8(ref_mode, m.roll_deg, 4.0f, 3.0f, static_cast<float>(ori_w - 8), static_cast<float>(ori_h - 6), m.unroll_rad, ref_rgb.data(), DW, DH));

            const RawFrameView views[] = {nv12_view, i420_p_view, i420_sp_view, yuy2_view};
            std::vector<std::vector<float>> outputs_f32;
            std::vector<std::vector<uint8_t>> outputs_rgb;

            for (size_t vi = 0; vi < 4; ++vi) {
                RawFrameView test_view = views[vi];
                test_view.horizontal_flip = m.hflip;
                std::vector<float> out_f32(static_cast<size_t>(DW) * DH * 3);
                std::vector<uint8_t> out_rgb(static_cast<size_t>(DW) * DH * 3);
                REQUIRE(sample_raw_to_bgr_tensor_f32(test_view, m.roll_deg, 4.0f, 3.0f, static_cast<float>(ori_w - 8), static_cast<float>(ori_h - 6), m.unroll_rad, out_f32.data(), DW, DH, false));
                REQUIRE(sample_raw_to_rgb8(test_view, m.roll_deg, 4.0f, 3.0f, static_cast<float>(ori_w - 8), static_cast<float>(ori_h - 6), m.unroll_rad, out_rgb.data(), DW, DH));

                double mae_f32 = 0.0;
                double mae_rgb = 0.0;
                for (size_t i = 0; i < ref_f32.size(); ++i) {
                    REQUIRE(std::isfinite(out_f32[i]));
                    REQUIRE(out_f32[i] >= 0.0f);
                    REQUIRE(out_f32[i] <= 255.0f);
                    mae_f32 += std::abs(static_cast<double>(out_f32[i]) - static_cast<double>(ref_f32[i]));
                    mae_rgb += std::abs(static_cast<double>(out_rgb[i]) - static_cast<double>(ref_rgb[i]));
                }
                mae_f32 /= static_cast<double>(ref_f32.size());
                mae_rgb /= static_cast<double>(ref_rgb.size());
                CHECK(mae_f32 < 3.0);
                CHECK(mae_rgb < 3.0);

                outputs_f32.push_back(std::move(out_f32));
                outputs_rgb.push_back(std::move(out_rgb));
            }

            // NV12 and both I420 layouts must match identically (0 diff)
            for (size_t i = 0; i < outputs_f32[0].size(); ++i) {
                CHECK(outputs_f32[1][i] == doctest::Approx(outputs_f32[0][i]));
                CHECK(outputs_f32[2][i] == doctest::Approx(outputs_f32[0][i]));
                CHECK(outputs_rgb[1][i] == outputs_rgb[0][i]);
                CHECK(outputs_rgb[2][i] == outputs_rgb[0][i]);
            }
        }
    }
}

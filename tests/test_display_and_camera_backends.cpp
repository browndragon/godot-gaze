#include "doctest.h"
#include "../src/core/display_metrics_math.hpp"
#include "../src/core/raw_frame.hpp"
#include "../src/core/raw_frame_sampler.hpp"
#include "../src/android/ndk_camera_layout.hpp"
#include "../src/windows/wmf_camera_layout.hpp"
#include "../src/linux/v4l2_camera_layout.hpp"

#if defined(__APPLE__)
#include "../src/apple/avf_camera.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreVideo/CoreVideo.h>
#endif

#include <cmath>
#include <cstring>
#include <vector>

using namespace Gaze;

TEST_CASE("Multi-Monitor macOS Retina Cocoa-to-Desktop Pixel Conversions")
{
    // Primary MacBook Retina: 1512x982 pt (3024x1964 win_px @ 2.0x) at Cocoa origin (0, 0).
    // External left monitor: 2560x1440 pt (2560x1440 win_px @ 1.0x) at Cocoa (-2560, 0).
    const double primary_x = 0.0;
    const double primary_y = 0.0;
    const double primary_h = 982.0;

    // 1. Window on primary Retina display at Cocoa (100, 182, 800, 600)
    // Top edge in Cocoa is 182 + 600 = 782 -> distance from primary top (982) is 200 pt -> 400 win_px.
    GazeWindowRect primary_win = cocoa_rect_to_desktop_px(
        100.0, 182.0, 800.0, 600.0,
        primary_x, primary_y, primary_h, 2.0
    );
    CHECK(primary_win.x == 200);
    CHECK(primary_win.y == 400);
    CHECK(primary_win.width == 1600);
    CHECK(primary_win.height == 1200);

    // 2. Window on external 1x monitor positioned to the left of primary at Cocoa (-1280, 100, 800, 600)
    // Must preserve negative desktop origin (-1280) instead of collapsing relative to secondary screen origin.
    GazeWindowRect ext_win = cocoa_rect_to_desktop_px(
        -1280.0, 100.0, 800.0, 600.0,
        primary_x, primary_y, primary_h, 1.0
    );
    CHECK(ext_win.x == -1280);
    CHECK(ext_win.y == 282);
    CHECK(ext_win.width == 800);
    CHECK(ext_win.height == 600);

    // 3. Cursor on external 1x monitor uses cursor_screen_scale = 1.0, not primary 2.0x.
    GazeMousePoint ext_mouse = cocoa_point_to_desktop_px(
        -640.0, 482.0,
        primary_x, primary_y, primary_h, 1.0
    );
    REQUIRE(ext_mouse.valid == true);
    CHECK(ext_mouse.x == doctest::Approx(-640.0));
    CHECK(ext_mouse.y == doctest::Approx(500.0));

    // Invalid scale fails fast
    GazeMousePoint invalid_mouse = cocoa_point_to_desktop_px(0.0, 0.0, primary_x, primary_y, primary_h, 0.0);
    CHECK(invalid_mouse.valid == false);
}

TEST_CASE("Windows Per-Monitor DPI and Asymmetric Android DisplayMetrics Conversions")
{
    // Windows 4K @ 150% DPI (144 DPI): win_px MUST remain 3840x2160 physical pixels (zero /1.5 shrinkage).
    GazeDisplayMetrics win_4k = metrics_from_dpi(3840, 2160, 144.0, 144.0, 1.5);
    CHECK(win_4k.pixel_width == 3840);
    CHECK(win_4k.pixel_height == 2160);
    CHECK(win_4k.scale_factor == doctest::Approx(1.5));
    CHECK(win_4k.width_mm == doctest::Approx((3840.0 / 144.0) * 25.4)); // 677.33 mm
    CHECK(win_4k.height_mm == doctest::Approx((2160.0 / 144.0) * 25.4));
    double win_pitch_x = win_4k.width_mm / win_4k.pixel_width;
    CHECK(win_pitch_x == doctest::Approx(25.4 / 144.0).epsilon(1e-4));

    // Android Pixel-class display with asymmetric physical xdpi != ydpi
    GazeDisplayMetrics android = metrics_from_dpi(1080, 2400, 403.0, 405.0, 2.75);
    CHECK(android.pixel_width == 1080);
    CHECK(android.pixel_height == 2400);
    CHECK(android.scale_factor == doctest::Approx(2.75));
    CHECK(android.width_mm == doctest::Approx((1080.0 / 403.0) * 25.4));
    CHECK(android.height_mm == doctest::Approx((2400.0 / 405.0) * 25.4));

    // Invalid / non-positive inputs fail fast with zeroed metrics
    GazeDisplayMetrics bad_dpi = metrics_from_dpi(1920, 1080, 0.0, 96.0, 1.0);
    CHECK(bad_dpi.pixel_width == 0);
    CHECK(bad_dpi.width_mm == doctest::Approx(0.0));
    GazeDisplayMetrics bad_dim = metrics_from_dpi(-1, 1080, 96.0, 96.0, 1.0);
    CHECK(bad_dim.pixel_height == 0);
    CHECK(bad_dim.height_mm == doctest::Approx(0.0));
}

TEST_CASE("iOS Backing-Pixel Display Metrics Match DisplayServerIOS and Pixel Pitch")
{
    // iPhone 15 Pro (393x852 pt @ 3.0x = 1179x2556 win_px, 460 PPI)
    GazeDisplayMetrics iphone = metrics_from_ios_points(393.0, 852.0, 3.0, 460.0);
    CHECK(iphone.pixel_width == 1179);
    CHECK(iphone.pixel_height == 2556);
    CHECK(iphone.scale_factor == doctest::Approx(3.0));
    CHECK(iphone.width_mm == doctest::Approx((1179.0 / 460.0) * 25.4));
    CHECK(iphone.height_mm == doctest::Approx((2556.0 / 460.0) * 25.4));
    CHECK((iphone.width_mm / iphone.pixel_width) == doctest::Approx(25.4 / 460.0).epsilon(1e-5));

    // iPad Pro 11" (834x1194 pt @ 2.0x = 1668x2388 win_px, 264 PPI)
    GazeDisplayMetrics ipad = metrics_from_ios_points(834.0, 1194.0, 2.0, 264.0);
    CHECK(ipad.pixel_width == 1668);
    CHECK(ipad.pixel_height == 2388);
    CHECK(ipad.scale_factor == doctest::Approx(2.0));
    CHECK((ipad.width_mm / ipad.pixel_width) == doctest::Approx(25.4 / 264.0).epsilon(1e-5));
}

TEST_CASE("WMFCamera Strided Top-Down and Bottom-Up BGR24 RawFrameView Sampling")
{
    // Odd width = 5, height = 3 -> 15 active bytes/row, padded to 4-byte boundary -> 16 bytes/row.
    // Encode each visual pixel (x, y) as BGR = (10*y + x + 1, 100 + 10*y + x, 200 + x).
    const int w = 5;
    const int h = 3;
    const int stride = 16;
    const int plane = w * h;

    auto make_pixel_b = [](int x, int y) -> uint8_t { return static_cast<uint8_t>(10 * y + x + 1); };
    auto make_pixel_g = [](int x, int y) -> uint8_t { return static_cast<uint8_t>(100 + 10 * y + x); };
    auto make_pixel_r = [](int x, int) -> uint8_t { return static_cast<uint8_t>(200 + x); };

    std::vector<uint8_t> bottom_up(stride * h, 0xEE); // Sentinel 0xEE in padding byte
    std::vector<uint8_t> top_down(stride * h, 0xEE);

    for (int y = 0; y < h; ++y) {
        int bu_row = h - 1 - y;
        for (int x = 0; x < w; ++x) {
            bottom_up[bu_row * stride + x * 3 + 0] = make_pixel_b(x, y);
            bottom_up[bu_row * stride + x * 3 + 1] = make_pixel_g(x, y);
            bottom_up[bu_row * stride + x * 3 + 2] = make_pixel_r(x, y);

            top_down[y * stride + x * 3 + 0] = make_pixel_b(x, y);
            top_down[y * stride + x * 3 + 1] = make_pixel_g(x, y);
            top_down[y * stride + x * 3 + 2] = make_pixel_r(x, y);
        }
    }

    RawFrameView bu_view = RawFrameView::from_packed_buffer(PixelFormat::BGR8, bottom_up.data(), bottom_up.size(), w, h, -stride, false);
    RawFrameView td_view = RawFrameView::from_packed_buffer(PixelFormat::BGR8, top_down.data(), top_down.size(), w, h, +stride, false);
    REQUIRE(bu_view.is_valid());
    REQUIRE(td_view.is_valid());

    std::vector<float> out_bu(plane * 3, 0.0f);
    std::vector<float> out_td(plane * 3, 0.0f);
    REQUIRE(sample_raw_to_bgr_tensor_f32(bu_view, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, out_bu.data(), w, h));
    REQUIRE(sample_raw_to_bgr_tensor_f32(td_view, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, out_td.data(), w, h));
    for (size_t i = 0; i < out_bu.size(); ++i) {
        CHECK(out_bu[i] == doctest::Approx(out_td[i]));
    }

    // Check top-left (0, 0) and bottom-right (4, 2) exact BGR triplets
    CHECK(out_bu[0 * plane + 0] == doctest::Approx(static_cast<float>(make_pixel_b(0, 0))));
    CHECK(out_bu[1 * plane + 0] == doctest::Approx(static_cast<float>(make_pixel_g(0, 0))));
    CHECK(out_bu[2 * plane + 0] == doctest::Approx(static_cast<float>(make_pixel_r(0, 0))));
    const int br = 2 * w + 4;
    CHECK(out_bu[0 * plane + br] == doctest::Approx(static_cast<float>(make_pixel_b(4, 2))));
    CHECK(out_bu[1 * plane + br] == doctest::Approx(static_cast<float>(make_pixel_g(4, 2))));
    CHECK(out_bu[2 * plane + br] == doctest::Approx(static_cast<float>(make_pixel_r(4, 2))));

    // Horizontal flip mirrors X cleanly within each row without touching Y or BGR channel order
    RawFrameView flip_view = RawFrameView::from_packed_buffer(PixelFormat::BGR8, top_down.data(), top_down.size(), w, h, +stride, true);
    REQUIRE(flip_view.is_valid());
    std::vector<float> out_flip(plane * 3, 0.0f);
    REQUIRE(sample_raw_to_bgr_tensor_f32(flip_view, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, out_flip.data(), w, h));
    CHECK(out_flip[0 * plane + 0] == doctest::Approx(static_cast<float>(make_pixel_b(4, 0))));
    CHECK(out_flip[1 * plane + 0] == doctest::Approx(static_cast<float>(make_pixel_g(4, 0))));
    CHECK(out_flip[2 * plane + 0] == doctest::Approx(static_cast<float>(make_pixel_r(4, 0))));

    // Contract validation: reject null pointers, zero stride, stride < width*3, bad dims, or truncated buffer
    CHECK_FALSE(RawFrameView::from_packed_buffer(PixelFormat::BGR8, nullptr, 100, w, h, stride, false).is_valid());
    CHECK_FALSE(RawFrameView::from_packed_buffer(PixelFormat::BGR8, top_down.data(), top_down.size(), w, h, 14, false).is_valid());
    CHECK_FALSE(RawFrameView::from_packed_buffer(PixelFormat::BGR8, top_down.data(), top_down.size() - 1, w, h, stride, false).is_valid());
    CHECK_FALSE(RawFrameView::from_packed_buffer(PixelFormat::BGR8, top_down.data(), top_down.size(), 0, h, stride, false).is_valid());
    RawFrameView zero_stride = td_view;
    zero_stride.strides[0] = 0;
    CHECK_FALSE(zero_stride.is_valid());
}

TEST_CASE("NDKCamera YUV_420_888 Layout Mapping (NV12, NV21, I420) and Sampling")
{
    const int w = 8;
    const int h = 6;
    const int y_stride = 12;
    const int uv_stride = 10;
    const int plane = w * h;

    // Solid color Y=128, U=96, V=160 in FULL range -> B=71, G=117, R=173 approx
    std::vector<uint8_t> y_plane(static_cast<size_t>(y_stride) * h, 128);
    std::vector<uint8_t> interleaved_uv(static_cast<size_t>(uv_stride) * (h / 2), 0);
    for (int cy = 0; cy < h / 2; ++cy) {
        for (int cx = 0; cx < w / 2; ++cx) {
            interleaved_uv[cy * uv_stride + cx * 2 + 0] = 96;
            interleaved_uv[cy * uv_stride + cx * 2 + 1] = 160;
        }
    }

    // 1. NV12 fast-path (uv_pixel_stride == 2, v == u + 1, same stride)
    RawFrameView nv12 = build_android_yuv420_view(
        w, h,
        y_plane.data(), y_stride,
        interleaved_uv.data(), uv_stride,
        interleaved_uv.data() + 1, uv_stride,
        2, ColorRange::VIDEO_BT601
    );
    REQUIRE(nv12.is_valid());
    CHECK(nv12.format == PixelFormat::NV12);
    CHECK(nv12.color_range == ColorRange::VIDEO_BT601);

    // 2. NV21 (uv_pixel_stride == 2, u == v + 1): falls back cleanly to I420 with explicit u/v pointers
    std::vector<uint8_t> nv21_vu(static_cast<size_t>(uv_stride) * (h / 2), 0);
    for (int cy = 0; cy < h / 2; ++cy) {
        for (int cx = 0; cx < w / 2; ++cx) {
            nv21_vu[cy * uv_stride + cx * 2 + 0] = 160; // V
            nv21_vu[cy * uv_stride + cx * 2 + 1] = 96;  // U
        }
    }
    RawFrameView nv21 = build_android_yuv420_view(
        w, h,
        y_plane.data(), y_stride,
        nv21_vu.data() + 1, uv_stride,
        nv21_vu.data(), uv_stride,
        2, ColorRange::VIDEO_BT601
    );
    REQUIRE(nv21.is_valid());
    CHECK(nv21.format == PixelFormat::I420);

    // 3. Planar I420 (uv_pixel_stride == 1) with padded strides
    const int p_uv_stride = 6;
    std::vector<uint8_t> u_p(static_cast<size_t>(p_uv_stride) * (h / 2), 96);
    std::vector<uint8_t> v_p(static_cast<size_t>(p_uv_stride) * (h / 2), 160);
    RawFrameView i420 = build_android_yuv420_view(
        w, h,
        y_plane.data(), y_stride,
        u_p.data(), p_uv_stride,
        v_p.data(), p_uv_stride,
        1, ColorRange::VIDEO_BT601
    );
    REQUIRE(i420.is_valid());
    CHECK(i420.format == PixelFormat::I420);

    std::vector<float> t_nv12(plane * 3, 0.0f);
    std::vector<float> t_nv21(plane * 3, 0.0f);
    std::vector<float> t_i420(plane * 3, 0.0f);
    REQUIRE(sample_raw_to_bgr_tensor_f32(nv12, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, t_nv12.data(), w, h));
    REQUIRE(sample_raw_to_bgr_tensor_f32(nv21, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, t_nv21.data(), w, h));
    REQUIRE(sample_raw_to_bgr_tensor_f32(i420, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, t_i420.data(), w, h));
    for (size_t i = 0; i < t_nv12.size(); ++i) {
        CHECK(t_nv12[i] == doctest::Approx(t_nv21[i]));
        CHECK(t_nv12[i] == doctest::Approx(t_i420[i]));
    }

    // Fail-fast checks
    CHECK_FALSE(build_android_yuv420_view(w, h, nullptr, y_stride, u_p.data(), p_uv_stride, v_p.data(), p_uv_stride, 1).is_valid());
    CHECK_FALSE(build_android_yuv420_view(w, h, y_plane.data(), w - 1, u_p.data(), p_uv_stride, v_p.data(), p_uv_stride, 1).is_valid());
    CHECK_FALSE(build_android_yuv420_view(w, h, y_plane.data(), y_stride, u_p.data(), p_uv_stride, v_p.data(), p_uv_stride, 5).is_valid());
}

TEST_CASE("NDKCamera choose_closest_yuv_size_from_entries selects closest to target")
{
    const int32_t entries[] = {
        ANDROID_YUV_420_888_FORMAT, 320, 240, ANDROID_STREAM_OUTPUT,
        ANDROID_YUV_420_888_FORMAT, 1280, 720, ANDROID_STREAM_OUTPUT,
        ANDROID_YUV_420_888_FORMAT, 640, 480, ANDROID_STREAM_OUTPUT,
        ANDROID_YUV_420_888_FORMAT, 1920, 1080, 1, // input stream should be ignored
    };
    int out_w = 0;
    int out_h = 0;
    // Target 640x480: exact match is index 2, after 320x240 and 1280x720.
    // Buggy comparison against mutated out_w/out_h previously stuck on 320x240.
    choose_closest_yuv_size_from_entries(entries, 16, 640, 480, out_w, out_h);
    CHECK(out_w == 640);
    CHECK(out_h == 480);

    // Closest match when exact target does not exist (target 700x500 -> 640x480)
    choose_closest_yuv_size_from_entries(entries, 16, 700, 500, out_w, out_h);
    CHECK(out_w == 640);
    CHECK(out_h == 480);

    // Empty fallback preserves sanitized target
    choose_closest_yuv_size_from_entries(nullptr, 0, 800, 600, out_w, out_h);
    CHECK(out_w == 800);
    CHECK(out_h == 600);
}

TEST_CASE("WMFCamera Native Format Layout Mapping (NV12, YUY2, Signed RGB24)")
{
    const int w = 6;
    const int h = 4;
    const int plane = w * h;

    // NV12 with padded stride
    const int32_t nv12_stride = 8;
    std::vector<uint8_t> nv12_buf(static_cast<size_t>(nv12_stride) * h * 3 / 2, 128);
    RawFrameView v_nv12 = build_wmf_raw_view(
        WmfPixelFormat::NV12, nv12_buf.data(), nv12_buf.size(), w, h, nv12_stride, ColorRange::VIDEO_BT601
    );
    REQUIRE(v_nv12.is_valid());
    CHECK(v_nv12.format == PixelFormat::NV12);
    CHECK(v_nv12.planes[1] == nv12_buf.data() + static_cast<size_t>(nv12_stride) * h);
    CHECK_FALSE(build_wmf_raw_view(WmfPixelFormat::NV12, nv12_buf.data(), nv12_buf.size() - 1, w, h, nv12_stride).is_valid());

    // YUY2
    const int32_t yuy2_stride = w * 2 + 4;
    std::vector<uint8_t> yuy2_buf(static_cast<size_t>(yuy2_stride) * h, 128);
    RawFrameView v_yuy2 = build_wmf_raw_view(
        WmfPixelFormat::YUY2, yuy2_buf.data(), yuy2_buf.size(), w, h, yuy2_stride, ColorRange::VIDEO_BT601
    );
    REQUIRE(v_yuy2.is_valid());
    CHECK(v_yuy2.format == PixelFormat::YUY2);

    // Bottom-up vs Top-down RGB24 (BGR8 in WMF)
    const int32_t rgb_stride = 20;
    std::vector<uint8_t> rgb_bu(static_cast<size_t>(rgb_stride) * h, 0);
    rgb_bu[(h - 1) * rgb_stride + 0] = 17;
    rgb_bu[(h - 1) * rgb_stride + 1] = 88;
    rgb_bu[(h - 1) * rgb_stride + 2] = 211;
    RawFrameView v_bu = build_wmf_raw_view(
        WmfPixelFormat::RGB24, rgb_bu.data(), rgb_bu.size(), w, h, -rgb_stride
    );
    REQUIRE(v_bu.is_valid());
    CHECK(v_bu.format == PixelFormat::BGR8);
    CHECK(v_bu.strides[0] == -rgb_stride);

    std::vector<float> t_bu(plane * 3, 0.0f);
    REQUIRE(sample_raw_to_bgr_tensor_f32(v_bu, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, t_bu.data(), w, h));
    CHECK(t_bu[0 * plane + 0] == doctest::Approx(17.0f));
    CHECK(t_bu[1 * plane + 0] == doctest::Approx(88.0f));
    CHECK(t_bu[2 * plane + 0] == doctest::Approx(211.0f));

    // Reject null, undersized stride, and zero stride
    CHECK_FALSE(build_wmf_raw_view(WmfPixelFormat::YUY2, yuy2_buf.data(), yuy2_buf.size(), w, h, 0).is_valid());
    CHECK_FALSE(build_wmf_raw_view(WmfPixelFormat::NV12, nullptr, nv12_buf.size(), w, h, nv12_stride).is_valid());
}

TEST_CASE("V4L2Camera Layout Mapping & 4-Buffer Ring State Accounting")
{
    const int w = 8;
    const int h = 4;

    std::vector<uint8_t> nv12_buf(static_cast<size_t>(w) * h * 3 / 2, 128);
    CHECK(build_v4l2_raw_view(V4L2FourCC::NV12, nv12_buf.data(), nv12_buf.size(), w, h, w).format == PixelFormat::NV12);
    CHECK_FALSE(build_v4l2_raw_view(V4L2FourCC::NV12, nv12_buf.data(), nv12_buf.size() - 1, w, h, w).is_valid());

    std::vector<uint8_t> yuyv_buf(static_cast<size_t>(w) * 2 * h, 128);
    CHECK(build_v4l2_raw_view(V4L2FourCC::YUYV, yuyv_buf.data(), yuyv_buf.size(), w, h, w * 2).format == PixelFormat::YUY2);

    std::vector<uint8_t> rgb_buf(static_cast<size_t>(w) * 3 * h, 64);
    CHECK(build_v4l2_raw_view(V4L2FourCC::BGR24, rgb_buf.data(), rgb_buf.size(), w, h, w * 3).format == PixelFormat::BGR8);
    CHECK(build_v4l2_raw_view(V4L2FourCC::RGB24, rgb_buf.data(), rgb_buf.size(), w, h, w * 3).format == PixelFormat::RGB8);

    // 4-slot ring accounting: enqueue all 4, arrive frames evicting unread LATEST back to queue,
    // acquire a lease, verify release transitions LEASED -> FREE and reports requeue index.
    V4L2RingTracker ring(4);
    for (int i = 0; i < 4; ++i) {
        CHECK(ring.mark_queued(i));
    }
    int evict0 = -1;
    CHECK(ring.on_frame_dequeued(0, evict0));
    CHECK(evict0 == -1);
    CHECK(ring.latest_index() == 0);

    int evict1 = -1;
    CHECK(ring.on_frame_dequeued(1, evict1));
    CHECK(evict1 == 0); // Old unread latest slot 0 must be immediately returned for VIDIOC_QBUF
    CHECK(ring.mark_queued(evict1));

    int leased = ring.acquire_latest_for_lease();
    CHECK(leased == 1);
    CHECK(ring.state(1) == V4L2RingTracker::SlotState::LEASED);
    CHECK(ring.active_leases() == 1);
    CHECK(ring.acquire_latest_for_lease() == -1); // No new unread frame

    CHECK(ring.release_lease(1));
    CHECK(ring.state(1) == V4L2RingTracker::SlotState::FREE);
    CHECK(ring.active_leases() == 0);
    CHECK_FALSE(ring.release_lease(1)); // Double-release prevented
}

#if defined(__APPLE__)
TEST_CASE("AVFCamera CVPixelBufferRef Zero-Copy Lease (420f, 420v, 32BGRA) Retain/Release Parity")
{
    const int w = 16;
    const int h = 12;
    const int plane = w * h;

    struct CaseSpec {
        OSType cv_fmt;
        PixelFormat exp_fmt;
        ColorRange exp_range;
    };
    const CaseSpec cases[] = {
        {kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, PixelFormat::NV12, ColorRange::FULL},
        {kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, PixelFormat::NV12, ColorRange::VIDEO_BT601},
        {kCVPixelFormatType_32BGRA, PixelFormat::BGRA8, ColorRange::FULL},
    };

    for (const auto &c : cases) {
        CVPixelBufferRef pb = nullptr;
        CVReturn rc = CVPixelBufferCreate(kCFAllocatorDefault, w, h, c.cv_fmt, nullptr, &pb);
        REQUIRE(rc == kCVReturnSuccess);
        REQUIRE(pb != nullptr);

        // Fill deterministic pixel contents
        REQUIRE(CVPixelBufferLockBaseAddress(pb, 0) == kCVReturnSuccess);
        if (c.exp_fmt == PixelFormat::NV12) {
            uint8_t *y_p = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
            size_t y_s = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
            uint8_t *uv_p = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
            size_t uv_s = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
            for (int y = 0; y < h; ++y) {
                std::memset(y_p + y * y_s, 140, w);
            }
            for (int cy = 0; cy < h / 2; ++cy) {
                for (int cx = 0; cx < w / 2; ++cx) {
                    uv_p[cy * uv_s + cx * 2 + 0] = 100;
                    uv_p[cy * uv_s + cx * 2 + 1] = 150;
                }
            }
        } else {
            uint8_t *bgra = static_cast<uint8_t *>(CVPixelBufferGetBaseAddress(pb));
            size_t stride = CVPixelBufferGetBytesPerRow(pb);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    bgra[y * stride + x * 4 + 0] = 25;
                    bgra[y * stride + x * 4 + 1] = 120;
                    bgra[y * stride + x * 4 + 2] = 210;
                    bgra[y * stride + x * 4 + 3] = 255;
                }
            }
        }
        CVPixelBufferUnlockBaseAddress(pb, 0);

        const CFIndex ref_before = CFGetRetainCount(pb);
        RawFrameLease lease;
        REQUIRE(AVFCamera::wrap_cv_pixel_buffer_lease(pb, 2.5, lease));
        CHECK(CFGetRetainCount(pb) == ref_before + 1);
        CHECK(lease.is_valid());
        CHECK(lease.timestamp == doctest::Approx(2.5));
        CHECK(lease.view.format == c.exp_fmt);
        CHECK(lease.view.color_range == c.exp_range);
        CHECK(lease.view.width == w);
        CHECK(lease.view.height == h);
        CHECK_FALSE(lease.view.horizontal_flip);

        std::vector<float> tensor(plane * 3, 0.0f);
        REQUIRE(sample_raw_to_bgr_tensor_f32(
            lease.view, 0.0, 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0, tensor.data(), w, h
        ));
        if (c.exp_fmt == PixelFormat::BGRA8) {
            CHECK(tensor[0 * plane + 0] == doctest::Approx(25.0f));
            CHECK(tensor[1 * plane + 0] == doctest::Approx(120.0f));
            CHECK(tensor[2 * plane + 0] == doctest::Approx(210.0f));
        } else {
            // Check sampled YUV channels produce expected non-zero BGR ordering (R > G > B for U=100, V=150)
            CHECK(tensor[2 * plane + 0] > tensor[1 * plane + 0]);
            CHECK(tensor[1 * plane + 0] > tensor[0 * plane + 0]);
        }

        lease.reset();
        CHECK(CFGetRetainCount(pb) == ref_before);
        CFRelease(pb);
    }
}
#endif

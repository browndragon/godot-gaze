#include "doctest.h"
#include "../src/core/display_metrics_math.hpp"
#include "../src/core/raw_frame.hpp"
#include "../src/core/raw_frame_sampler.hpp"

#include <cmath>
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

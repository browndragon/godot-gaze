#ifndef WEB_ENABLED
#include "godot_camera.hpp"
#include "../core/log.hpp"
#include <limits>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/time.hpp>

namespace Gaze {

GodotCamera::GodotCamera(int device) : device_id(device), start_time(0.0), horizontal_flip(false) {}

GodotCamera::~GodotCamera() {
    log_info(2, "GodotCamera_Destructor_Began");
    release();
    log_info(2, "GodotCamera_Destructor_Finished");
}

bool GodotCamera::initialize() {
    log_info("GodotCamera_InitAttempt", "device_id", device_id);
    if (device_id < 0) {
        log_error("GodotCamera_NoFeedsAvailable");
        return false;
    }

    godot::Engine* eng = godot::Engine::get_singleton();
    if (!eng || !eng->has_singleton("CameraServer")) {
        log_error("GodotCamera_ServerNotFound");
        return false;
    }
    godot::CameraServer* cs = godot::CameraServer::get_singleton();
    if (!cs) {
        log_error("GodotCamera_ServerNotFound");
        return false;
    }
    if (!cs->is_monitoring_feeds()) {
        cs->set_monitoring_feeds(true);
        enabled_monitoring_feeds = true;
    }
    godot::TypedArray<godot::Ref<godot::CameraFeed>> feeds = cs->feeds();
    
    // Select the camera feed matching device_id or position
    for (int i = 0; i < feeds.size(); ++i) {
        godot::Ref<godot::CameraFeed> f = feeds[i];
        if (f.is_valid()) {
            if (device_id == i || f->get_position() == godot::CameraFeed::FEED_FRONT) {
                feed = f;
                break;
            }
        }
    }

    if (feed.is_null()) {
        if (feeds.size() > 0) {
            feed = feeds[0];
        } else {
            log_error("GodotCamera_NoFeedsAvailable");
            return false;
        }
    }

    // Negotiate requested capture resolution before activating the feed.
    // Note on OS backend variability in Godot's CameraServer / CameraFeed:
    // - macOS (AVFoundation) and Linux (V4L2) typically populate feed->get_formats() with
    //   {"width": int, "height": int, ...} dictionaries so feed->set_format(idx, Dictionary()) can
    //   select the closest mode to target_width x target_height prior to set_active(true).
    // - Some OS drivers / Godot backends leave get_formats() empty or ignore format parameters; where
    //   deterministic resolution control is required on a platform (as already done with WMFCamera on Windows),
    //   per-platform native camera implementations remain the supported extension point.
    if (target_width > 0 && target_height > 0) {
        godot::Array formats = feed->get_formats();
        if (formats.is_empty()) {
            log_info("GodotCamera_FormatsEmpty_UsingDefault", "feed_id", feed->get_id(),
                     "target_w", target_width, "target_h", target_height);
        } else {
            int best_idx = -1;
            int best_w = 0;
            int best_h = 0;
            int64_t best_score = std::numeric_limits<int64_t>::max();
            for (int i = 0; i < formats.size(); ++i) {
                godot::Variant v = formats[i];
                if (v.get_type() != godot::Variant::DICTIONARY) {
                    continue;
                }
                godot::Dictionary fmt = v;
                if (!fmt.has("width") || !fmt.has("height")) {
                    continue;
                }
                int w = static_cast<int>(fmt["width"]);
                int h = static_cast<int>(fmt["height"]);
                if (w <= 0 || h <= 0) {
                    continue;
                }
                int64_t dw = static_cast<int64_t>(w) - static_cast<int64_t>(target_width);
                int64_t dh = static_cast<int64_t>(h) - static_cast<int64_t>(target_height);
                int64_t score = dw * dw + dh * dh;
                if (score < best_score) {
                    best_score = score;
                    best_idx = i;
                    best_w = w;
                    best_h = h;
                }
            }
            if (best_idx >= 0) {
                bool fmt_ok = feed->set_format(best_idx, godot::Dictionary());
                log_info("GodotCamera_SelectFormat", "index", best_idx,
                         "selected_w", best_w, "selected_h", best_h,
                         "target_w", target_width, "target_h", target_height,
                         "applied", fmt_ok);
            } else {
                log_info("GodotCamera_NoValidFormatDimensions_UsingDefault", "format_count", formats.size());
            }
        }
    }

    // Activate the feed
    feed->set_active(true);
    int datatype = feed->get_datatype();
    log_info("GodotCamera_FeedActive", "feed_id", feed->get_id(), "datatype", datatype);

    if (datatype == 2) {
        is_ycbcr = true;
        y_texture.instantiate();
        y_texture->set_camera_feed_id(feed->get_id());
        y_texture->set_camera_active(true);
        y_texture->set_which_feed(godot::CameraServer::FEED_Y_IMAGE);

        cbcr_texture.instantiate();
        cbcr_texture->set_camera_feed_id(feed->get_id());
        cbcr_texture->set_camera_active(true);
        cbcr_texture->set_which_feed(godot::CameraServer::FEED_CBCR_IMAGE);
    } else {
        is_ycbcr = false;
        camera_texture.instantiate();
        camera_texture->set_camera_feed_id(feed->get_id());
        camera_texture->set_camera_active(true);
        camera_texture->set_which_feed(godot::CameraServer::FEED_RGBA_IMAGE);
    }

    uint64_t start_usec = godot::Time::get_singleton() ? godot::Time::get_singleton()->get_ticks_usec() : 0;
    start_time = static_cast<double>(start_usec) / 1000000.0;

    log_info("GodotCamera_InitSuccess", "feed_id", feed->get_id(), "feed_name", feed->get_name().utf8().get_data());
    return true;
}

void GodotCamera::set_resolution(int w, int h) {
    target_width = w;
    target_height = h;
}

bool GodotCamera::grab_frame_lease(RawFrameLease &out_lease) {
    out_lease.reset();
    if (feed.is_null()) {
        return false;
    }
    godot::Time* time_srv = godot::Time::get_singleton();
    uint64_t t_readback_start_usec = time_srv ? time_srv->get_ticks_usec() : 0;

    struct GodotLeaseHolder {
        godot::PackedByteArray p1;
        godot::PackedByteArray p2;
    };

    auto release_holder = [](void *handle) {
        delete static_cast<GodotLeaseHolder *>(handle);
    };

    godot::Ref<godot::Image> y_img;
    godot::Ref<godot::Image> cbcr_img;
    if (is_ycbcr) {
        if (y_texture.is_null() || cbcr_texture.is_null()) {
            return false;
        }

        y_img = y_texture->get_image();
        cbcr_img = cbcr_texture->get_image();

        if (y_img.is_null() || y_img->is_empty() || cbcr_img.is_null() || cbcr_img->is_empty()) {
            int datatype = feed->get_datatype();
            if (datatype == 1) {
                log_info("GodotCamera_YCbCrFallback", "reason", "textures_empty_falling_back_to_rgb");
                is_ycbcr = false;
                camera_texture.instantiate();
                camera_texture->set_camera_feed_id(feed->get_id());
                camera_texture->set_camera_active(true);
                camera_texture->set_which_feed(godot::CameraServer::FEED_RGBA_IMAGE);
            } else {
                return false;
            }
        }
    }

    if (!is_ycbcr) {
        if (camera_texture.is_null()) {
            return false;
        }

        godot::Ref<godot::Image> img = camera_texture->get_image();
        if (img.is_null()) {
            if (null_image_count++ % 100 == 0) {
                log_warning("GodotCamera_ImageIsNull");
            }
            return false;
        }
        if (img->is_empty()) {
            if (empty_image_count++ % 100 == 0) {
                log_warning("GodotCamera_ImageIsEmpty", "w", img->get_width(), "h", img->get_height(), "data_size", (int)img->get_data().size());
            }
            return false;
        }

        godot::Image::Format format = img->get_format();
        int width = img->get_width();
        int height = img->get_height();

        if (!logged_first_frame) {
            log_info("GodotCamera_FirstFrameGrabbed", "w", width, "h", height, "format", (int)format, "data_size", (int)img->get_data().size());
            logged_first_frame = true;
        }
        log_info(4, "GodotCamera_FrameGrabbed", "w", width, "h", height, "format", (int)format);

        PixelFormat raw_fmt = PixelFormat::UNKNOWN;
        if (format == godot::Image::FORMAT_R8) {
            raw_fmt = PixelFormat::R8;
        } else if (format == godot::Image::FORMAT_RGBA8) {
            raw_fmt = PixelFormat::RGBA8;
        } else if (format == godot::Image::FORMAT_RGB8) {
            raw_fmt = PixelFormat::RGB8;
        } else {
            img = img->duplicate();
            img->convert(godot::Image::FORMAT_RGB8);
            raw_fmt = PixelFormat::RGB8;
        }

        auto *holder = new GodotLeaseHolder();
        holder->p1 = img->get_data();
        RawFrameView view = RawFrameView::from_packed_buffer(
            raw_fmt,
            holder->p1.ptr(),
            static_cast<size_t>(holder->p1.size()),
            width,
            height,
            0,
            horizontal_flip
        );
        if (!view.is_valid()) {
            delete holder;
            log_warning("GodotCamera_RGB8SizeMismatch", "data_size", (int)holder->p1.size(), "w", width, "h", height);
            return false;
        }

        uint64_t now_usec = time_srv ? time_srv->get_ticks_usec() : 0;
        double current_time = static_cast<double>(now_usec) / 1000000.0;
        latest_readback_ms = (now_usec >= t_readback_start_usec)
            ? static_cast<double>(now_usec - t_readback_start_usec) / 1000.0
            : 0.0;

        out_lease.view = view;
        out_lease.timestamp = current_time - start_time;
        out_lease.native_handle = holder;
        out_lease.release_fn = release_holder;
        return true;
    } else {
        int width = y_img->get_width();
        int height = y_img->get_height();
        int cbcr_w = cbcr_img->get_width();

        auto *holder = new GodotLeaseHolder();
        holder->p1 = y_img->get_data();
        holder->p2 = cbcr_img->get_data();

        const int uv_h = (height + 1) / 2;
        if (holder->p1.size() < static_cast<int64_t>(width) * height ||
            holder->p2.size() < static_cast<int64_t>(cbcr_w) * 2 * uv_h) {
            delete holder;
            return false;
        }

        RawFrameView view = RawFrameView::from_nv12(
            holder->p1.ptr(),
            width,
            holder->p2.ptr(),
            cbcr_w * 2,
            width,
            height,
            ColorRange::FULL,
            horizontal_flip
        );
        if (!view.is_valid()) {
            delete holder;
            return false;
        }

        uint64_t now_usec = time_srv ? time_srv->get_ticks_usec() : 0;
        double current_time = static_cast<double>(now_usec) / 1000000.0;
        latest_readback_ms = (now_usec >= t_readback_start_usec)
            ? static_cast<double>(now_usec - t_readback_start_usec) / 1000.0
            : 0.0;

        out_lease.view = view;
        out_lease.timestamp = current_time - start_time;
        out_lease.native_handle = holder;
        out_lease.release_fn = release_holder;
        return true;
    }
}

void GodotCamera::release() {
    log_info(2, "GodotCamera_Release_Began");
    if (camera_texture.is_valid()) {
        log_info(2, "GodotCamera_Release_CameraTextureActiveFalse_Began");
        camera_texture->set_camera_active(false);
        log_info(2, "GodotCamera_Release_CameraTextureActiveFalse_Finished");
        camera_texture.unref();
    }
    if (y_texture.is_valid()) {
        log_info(2, "GodotCamera_Release_YTextureActiveFalse_Began");
        y_texture->set_camera_active(false);
        log_info(2, "GodotCamera_Release_YTextureActiveFalse_Finished");
        y_texture.unref();
    }
    if (cbcr_texture.is_valid()) {
        log_info(2, "GodotCamera_Release_CbCrTextureActiveFalse_Began");
        cbcr_texture->set_camera_active(false);
        log_info(2, "GodotCamera_Release_CbCrTextureActiveFalse_Finished");
        cbcr_texture.unref();
    }
    if (feed.is_valid()) {
        log_info(2, "GodotCamera_Release_SetActiveFalse_Began", "feed_id", feed->get_id());
        feed->set_active(false);
        log_info(2, "GodotCamera_Release_SetActiveFalse_Finished");
        log_info(2, "GodotCamera_Released", "feed_id", feed->get_id());
        feed.unref();
    }
    null_image_count = 0;
    empty_image_count = 0;
    logged_first_frame = false;
    if (enabled_monitoring_feeds) {
        godot::Engine* eng = godot::Engine::get_singleton();
        if (eng && eng->has_singleton("CameraServer")) {
            godot::CameraServer* cs = godot::CameraServer::get_singleton();
            if (cs) {
                cs->set_monitoring_feeds(false);
            }
        }
        enabled_monitoring_feeds = false;
    }
    log_info(2, "GodotCamera_Release_Finished");
}

} // namespace Gaze
#endif

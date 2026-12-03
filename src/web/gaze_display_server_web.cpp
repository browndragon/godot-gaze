#include "gaze_display_server_web.hpp"

#ifdef WEB_ENABLED
#include <emscripten.h>

namespace Gaze {

GazeDisplayMetrics gaze_web_get_display_metrics(int screen_index) {
    GazeDisplayMetrics metrics;

    int screen_w = EM_ASM_INT({
        return window.screen ? window.screen.width : 1920;
    });
    int screen_h = EM_ASM_INT({
        return window.screen ? window.screen.height : 1080;
    });
    double dpr = EM_ASM_DOUBLE({
        return window.devicePixelRatio || 1.0;
    });

    metrics.pixel_width = screen_w;
    metrics.pixel_height = screen_h;
    metrics.scale_factor = dpr;

    // Standard CSS 96 DPI pixel pitch (~0.26458 mm/CSS px)
    metrics.width_mm = screen_w * 0.26458;
    metrics.height_mm = screen_h * 0.26458;

    return metrics;
}

GazeWindowRect gaze_web_get_window_rect(int window_index) {
    GazeWindowRect rect;

    int out[4] = {0, 0, 1920, 1080};
    EM_ASM(
        {
            const i32 = (typeof HEAP32 !== "undefined") ? HEAP32 : Module.HEAP32;
            const dst = ($0 >>> 2);
            let r = null;
            if (window.gazeBridge && window.gazeBridge.getCanvasScreenRect) {
                r = window.gazeBridge.getCanvasScreenRect();
            } else {
                const canvas =
                    document.getElementById("canvas") ||
                    document.querySelector("canvas#canvas") ||
                    document.querySelector("canvas");
                let cr = null;
                if (canvas) {
                    cr = canvas.getBoundingClientRect();
                } else {
                    cr = {};
                    cr.left = 0;
                    cr.top = 0;
                    cr.width = window.innerWidth || 0;
                    cr.height = window.innerHeight || 0;
                }
                const isFullscreen = !!(
                    document.fullscreenElement ||
                    document.webkitFullscreenElement ||
                    document.mozFullScreenElement ||
                    document.msFullscreenElement ||
                    (window.innerWidth &&
                     window.screen &&
                     window.innerWidth === window.screen.width &&
                     window.innerHeight === window.screen.height)
                );
                r = {};
                if (isFullscreen) {
                    r.x = 0;
                    r.y = 0;
                    r.width = Math.round(cr.width || window.innerWidth || 0);
                    r.height = Math.round(cr.height || window.innerHeight || 0);
                } else {
                    const sx = window.screenLeft !== undefined ? window.screenLeft : window.screenX;
                    const sy = window.screenTop !== undefined ? window.screenTop : window.screenY;
                    const winLeft = Number.isFinite(sx) ? sx : 0;
                    const winTop = Number.isFinite(sy) ? sy : 0;
                    const borderOffset =
                        window.outerWidth && window.innerWidth
                            ? Math.max(0, (window.outerWidth - window.innerWidth) / 2)
                            : 0;
                    const chromeOffset =
                        window.outerHeight && window.innerHeight
                            ? Math.max(0, window.outerHeight - window.innerHeight - borderOffset)
                            : 0;
                    r.x = Math.round(winLeft + borderOffset + cr.left);
                    r.y = Math.round(winTop + chromeOffset + cr.top);
                    r.width = Math.round(cr.width);
                    r.height = Math.round(cr.height);
                }
            }
            i32[dst + 0] = r ? (r.x | 0) : 0;
            i32[dst + 1] = r ? (r.y | 0) : 0;
            i32[dst + 2] = r ? (r.width | 0) : 0;
            i32[dst + 3] = r ? (r.height | 0) : 0;
        },
        out
    );

    rect.x = out[0];
    rect.y = out[1];
    rect.width = out[2];
    rect.height = out[3];
    return rect;
}

GazeMousePoint gaze_web_get_mouse_position() {
    GazeMousePoint pt;
    pt.valid = EM_ASM_INT({
        return (window.__gaze_last_mouse_x !== undefined && window.__gaze_last_mouse_y !== undefined) ? 1 : 0;
    }) != 0;
    pt.x = EM_ASM_DOUBLE({
        return (window.__gaze_last_mouse_x !== undefined) ? window.__gaze_last_mouse_x : 0.0;
    });
    pt.y = EM_ASM_DOUBLE({
        return (window.__gaze_last_mouse_y !== undefined) ? window.__gaze_last_mouse_y : 0.0;
    });
    return pt;
}

int64_t gaze_web_get_mouse_button_state() {
    return EM_ASM_INT({
        return (window.__gaze_last_mouse_buttons !== undefined) ? window.__gaze_last_mouse_buttons : 0;
    });
}

} // namespace Gaze
#else
namespace Gaze {
GazeDisplayMetrics gaze_web_get_display_metrics(int screen_index) {
    GazeDisplayMetrics metrics;
    metrics.pixel_width = 1920;
    metrics.pixel_height = 1080;
    metrics.scale_factor = 1.0;
    metrics.width_mm = 508.0;
    metrics.height_mm = 285.75;
    return metrics;
}

GazeWindowRect gaze_web_get_window_rect(int window_index) {
    GazeWindowRect rect;
    rect.x = 0;
    rect.y = 0;
    rect.width = 1920;
    rect.height = 1080;
    return rect;
}

GazeMousePoint gaze_web_get_mouse_position() {
    return {0.0, 0.0, false};
}

int64_t gaze_web_get_mouse_button_state() {
    return 0;
}

} // namespace Gaze
#endif

#include "../godot/gaze_display_server.hpp"
#include "../core/display_metrics_math.hpp"

#ifdef WEB_ENABLED
#include <emscripten.h>
#endif

namespace godot {

Gaze::GazeDisplayMetrics GazeDisplayServer::query_display_metrics(int /*p_screen*/) const {
#ifdef WEB_ENABLED
    int screen_w = EM_ASM_INT({
        return (window.screen && window.screen.width) ? window.screen.width : 0;
    });
    int screen_h = EM_ASM_INT({
        return (window.screen && window.screen.height) ? window.screen.height : 0;
    });
    double dpr = EM_ASM_DOUBLE({
        return window.devicePixelRatio || 1.0;
    });

    if (screen_w > 0 && screen_h > 0) {
        // Web canvas & pointer coordinates operate in CSS pixels (~96 CSS DPI reference).
        return Gaze::metrics_from_dpi(screen_w, screen_h, 96.0, 96.0, dpr);
    }
#endif
    return Gaze::GazeDisplayMetrics{};
}

Gaze::GazeWindowRect GazeDisplayServer::query_window_rect(int /*p_window*/) const {
    Gaze::GazeWindowRect rect;
#ifdef WEB_ENABLED
    int out[4] = {0, 0, 0, 0};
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
#endif
    return rect;
}

Gaze::GazeMousePoint GazeDisplayServer::query_mouse_position() const {
    Gaze::GazeMousePoint pt;
#ifdef WEB_ENABLED
    pt.valid = EM_ASM_INT({
        return (window.__gaze_last_mouse_x !== undefined && window.__gaze_last_mouse_y !== undefined) ? 1 : 0;
    }) != 0;
    pt.x = EM_ASM_DOUBLE({
        return (window.__gaze_last_mouse_x !== undefined) ? window.__gaze_last_mouse_x : 0.0;
    });
    pt.y = EM_ASM_DOUBLE({
        return (window.__gaze_last_mouse_y !== undefined) ? window.__gaze_last_mouse_y : 0.0;
    });
#endif
    return pt;
}

int64_t GazeDisplayServer::query_mouse_button_state() const {
#ifdef WEB_ENABLED
    return EM_ASM_INT({
        return (window.__gaze_last_mouse_buttons !== undefined) ? window.__gaze_last_mouse_buttons : 0;
    });
#else
    return 0;
#endif
}

} // namespace godot

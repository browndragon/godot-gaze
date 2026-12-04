#include "gaze_display_ios.hpp"
#include "../core/display_metrics_math.hpp"

#import <UIKit/UIKit.h>
#include <cmath>

namespace Gaze {

namespace {

UIWindowScene *find_active_window_scene() {
    UIWindowScene *fallback = nil;
    for (UIScene *scene in [UIApplication sharedApplication].connectedScenes) {
        if (![scene isKindOfClass:[UIWindowScene class]]) {
            continue;
        }
        UIWindowScene *window_scene = (UIWindowScene *)scene;
        if (scene.activationState == UISceneActivationStateForegroundActive) {
            return window_scene;
        }
        if (!fallback) {
            fallback = window_scene;
        }
    }
    return fallback;
}

UIScreen *resolve_ios_screen(UIWindowScene *window_scene) {
    if (window_scene && window_scene.screen) {
        return window_scene.screen;
    }
    return nil;
}

UIWindow *resolve_ios_key_window(UIWindowScene *window_scene) {
    if (!window_scene) {
        return nil;
    }
    if (@available(iOS 15.0, *)) {
        if (window_scene.keyWindow) {
            return window_scene.keyWindow;
        }
    }
    for (UIWindow *w in window_scene.windows) {
        if (w.isKeyWindow) {
            return w;
        }
    }
    return [window_scene.windows firstObject];
}

double estimate_ios_ppi(UIScreen *screen) {
    UIUserInterfaceIdiom idiom = [UIDevice currentDevice].userInterfaceIdiom;
    if (idiom == UIUserInterfaceIdiomPad) {
        return 264.0; // Standard iPad Retina density
    }
    double scale = screen ? (double)[screen scale] : 3.0;
    if (scale >= 2.9) {
        return 460.0; // Modern OLED iPhone Super Retina
    }
    return 326.0; // Legacy 2x Retina iPhone LCD
}

} // namespace

GazeDisplayMetrics gaze_ios_get_display_metrics(int /*screen_index*/) {
    @autoreleasepool {
        UIWindowScene *scene = find_active_window_scene();
        UIScreen *screen = resolve_ios_screen(scene);
        if (!screen) {
            return GazeDisplayMetrics{};
        }

        CGRect bounds = [screen bounds];
        double scale = (double)[screen scale];
        if (scale <= 0.0) scale = 1.0;

        double ppi = estimate_ios_ppi(screen);
        return metrics_from_ios_points(bounds.size.width, bounds.size.height, scale, ppi);
    }
}

GazeWindowRect gaze_ios_get_window_rect(int /*window_index*/) {
    GazeWindowRect rect;

    @autoreleasepool {
        UIWindowScene *scene = find_active_window_scene();
        UIWindow *window = resolve_ios_key_window(scene);
        UIScreen *screen = window ? window.screen : resolve_ios_screen(scene);
        if (!screen) {
            return rect;
        }

        double scale = (double)[screen scale];
        if (scale <= 0.0) scale = 1.0;

        CGRect bounds = window ? [window bounds] : [screen bounds];
        rect.x = static_cast<int>(std::round(bounds.origin.x * scale));
        rect.y = static_cast<int>(std::round(bounds.origin.y * scale));
        rect.width = static_cast<int>(std::round(bounds.size.width * scale));
        rect.height = static_cast<int>(std::round(bounds.size.height * scale));
    }

    return rect;
}

GazeMousePoint gaze_ios_get_mouse_position() {
    return GazeMousePoint{0.0, 0.0, false};
}

int64_t gaze_ios_get_mouse_button_state() {
    return 0;
}

} // namespace Gaze

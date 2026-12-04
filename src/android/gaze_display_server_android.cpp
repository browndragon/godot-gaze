#include "../godot/gaze_display_server.hpp"
#include "../core/display_metrics_math.hpp"
#include "../core/log.hpp"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/variant/variant.hpp>

namespace godot {

Gaze::GazeDisplayMetrics GazeDisplayServer::query_display_metrics(int p_screen) const {
    if (is_headless()) {
        return Gaze::GazeDisplayMetrics{};
    }

    Engine *engine = Engine::get_singleton();
    if (!engine || !engine->has_singleton("AndroidRuntime")) {
        Gaze::log_error("GazeDisplayServerAndroid_RuntimeMissing", "reason", "AndroidRuntime singleton unavailable");
        return default_display_metrics(p_screen);
    }

    Object *runtime = engine->get_singleton("AndroidRuntime");
    if (!runtime) {
        Gaze::log_error("GazeDisplayServerAndroid_RuntimeNull");
        return default_display_metrics(p_screen);
    }

    Variant activity_var = runtime->call("getActivity");
    Object *activity = activity_var.get_validated_object();
    if (!activity) {
        Gaze::log_error("GazeDisplayServerAndroid_ActivityNull");
        return default_display_metrics(p_screen);
    }

    Variant resources_var = activity->call("getResources");
    Object *resources = resources_var.get_validated_object();
    if (!resources) {
        Gaze::log_error("GazeDisplayServerAndroid_ResourcesNull");
        return default_display_metrics(p_screen);
    }

    Variant metrics_var = resources->call("getDisplayMetrics");
    Object *metrics_obj = metrics_var.get_validated_object();
    if (!metrics_obj) {
        Gaze::log_error("GazeDisplayServerAndroid_DisplayMetricsNull");
        return default_display_metrics(p_screen);
    }

    int width_px = static_cast<int>(metrics_obj->get("widthPixels"));
    int height_px = static_cast<int>(metrics_obj->get("heightPixels"));
    double xdpi = static_cast<double>(metrics_obj->get("xdpi"));
    double ydpi = static_cast<double>(metrics_obj->get("ydpi"));
    double density = static_cast<double>(metrics_obj->get("density"));
    if (density <= 0.0) {
        density = 1.0;
    }

    Gaze::GazeDisplayMetrics metrics = Gaze::metrics_from_dpi(width_px, height_px, xdpi, ydpi, density);
    if (metrics.pixel_width <= 0 || metrics.width_mm <= 0.0) {
        Gaze::log_warning(
            "GazeDisplayServerAndroid_InvalidDisplayMetrics",
            "width_px", width_px,
            "height_px", height_px,
            "xdpi", xdpi,
            "ydpi", ydpi
        );
        return default_display_metrics(p_screen);
    }

    return metrics;
}

Gaze::GazeWindowRect GazeDisplayServer::query_window_rect(int p_window) const {
    return default_window_rect(p_window);
}

Gaze::GazeMousePoint GazeDisplayServer::query_mouse_position() const {
    return Gaze::GazeMousePoint{0.0, 0.0, false};
}

int64_t GazeDisplayServer::query_mouse_button_state() const {
    return 0;
}

} // namespace godot

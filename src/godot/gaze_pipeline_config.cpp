#include "gaze_pipeline_config.hpp"
#include <godot_cpp/core/class_db.hpp>
#include <cmath>

namespace godot {

void GazePipelineConfig::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_desired_camera_size", "size"), &GazePipelineConfig::set_desired_camera_size);
    ClassDB::bind_method(D_METHOD("get_desired_camera_size"), &GazePipelineConfig::get_desired_camera_size);
    ADD_PROPERTY(PropertyInfo(Variant::VECTOR2I, "desired_camera_size"), "set_desired_camera_size", "get_desired_camera_size");

    ClassDB::bind_method(D_METHOD("set_debug_preview_size", "size"), &GazePipelineConfig::set_debug_preview_size);
    ClassDB::bind_method(D_METHOD("get_debug_preview_size"), &GazePipelineConfig::get_debug_preview_size);
    ADD_PROPERTY(PropertyInfo(Variant::VECTOR2I, "debug_preview_size"), "set_debug_preview_size", "get_debug_preview_size");

    ClassDB::bind_method(D_METHOD("set_debug_image_throttle_interval", "val"), &GazePipelineConfig::set_debug_image_throttle_interval);
    ClassDB::bind_method(D_METHOD("get_debug_image_throttle_interval"), &GazePipelineConfig::get_debug_image_throttle_interval);
    ADD_PROPERTY(PropertyInfo(Variant::INT, "debug_image_throttle_interval"), "set_debug_image_throttle_interval", "get_debug_image_throttle_interval");

    ClassDB::bind_method(D_METHOD("set_roll_hint_hysteresis_deg", "val"), &GazePipelineConfig::set_roll_hint_hysteresis_deg);
    ClassDB::bind_method(D_METHOD("get_roll_hint_hysteresis_deg"), &GazePipelineConfig::get_roll_hint_hysteresis_deg);
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "roll_hint_hysteresis_deg"), "set_roll_hint_hysteresis_deg", "get_roll_hint_hysteresis_deg");

    ClassDB::bind_method(D_METHOD("set_tracking_roi_lm_ratio_min", "val"), &GazePipelineConfig::set_tracking_roi_lm_ratio_min);
    ClassDB::bind_method(D_METHOD("get_tracking_roi_lm_ratio_min"), &GazePipelineConfig::get_tracking_roi_lm_ratio_min);
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "tracking_roi_lm_ratio_min"), "set_tracking_roi_lm_ratio_min", "get_tracking_roi_lm_ratio_min");

    ClassDB::bind_method(D_METHOD("set_tracking_roi_lm_ratio_max", "val"), &GazePipelineConfig::set_tracking_roi_lm_ratio_max);
    ClassDB::bind_method(D_METHOD("get_tracking_roi_lm_ratio_max"), &GazePipelineConfig::get_tracking_roi_lm_ratio_max);
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "tracking_roi_lm_ratio_max"), "set_tracking_roi_lm_ratio_max", "get_tracking_roi_lm_ratio_max");
}

void GazePipelineConfig::set_desired_camera_size(Vector2i size) {
    ERR_FAIL_COND_MSG(size.x <= 0 || size.y <= 0, "GazePipelineConfig: desired_camera_size must be positive.");
    config.desired_camera_width = size.x;
    config.desired_camera_height = size.y;
}

Vector2i GazePipelineConfig::get_desired_camera_size() const {
    return Vector2i(config.desired_camera_width, config.desired_camera_height);
}

void GazePipelineConfig::set_debug_preview_size(Vector2i size) {
    ERR_FAIL_COND_MSG(size.x <= 0 || size.y <= 0, "GazePipelineConfig: debug_preview_size must be positive.");
    config.debug_preview_width = size.x;
    config.debug_preview_height = size.y;
}

Vector2i GazePipelineConfig::get_debug_preview_size() const {
    return Vector2i(config.debug_preview_width, config.debug_preview_height);
}

void GazePipelineConfig::set_debug_image_throttle_interval(int val) {
    ERR_FAIL_COND_MSG(val < 1, "GazePipelineConfig: debug_image_throttle_interval must be >= 1.");
    config.debug_image_throttle_interval = val;
}
int GazePipelineConfig::get_debug_image_throttle_interval() const { return config.debug_image_throttle_interval; }

void GazePipelineConfig::set_roll_hint_hysteresis_deg(float val) {
    ERR_FAIL_COND_MSG(!std::isfinite(val) || val < 0.0f, "GazePipelineConfig: roll_hint_hysteresis_deg must be finite and >= 0.0.");
    config.roll_hint_hysteresis_deg = val;
}
float GazePipelineConfig::get_roll_hint_hysteresis_deg() const { return config.roll_hint_hysteresis_deg; }

void GazePipelineConfig::set_tracking_roi_lm_ratio_min(float val) {
    ERR_FAIL_COND_MSG(!std::isfinite(val) || val <= 0.0f || val >= config.tracking_roi_lm_ratio_max,
                      "GazePipelineConfig: tracking_roi_lm_ratio_min must be finite, > 0.0, and < tracking_roi_lm_ratio_max.");
    config.tracking_roi_lm_ratio_min = val;
}
float GazePipelineConfig::get_tracking_roi_lm_ratio_min() const { return config.tracking_roi_lm_ratio_min; }

void GazePipelineConfig::set_tracking_roi_lm_ratio_max(float val) {
    ERR_FAIL_COND_MSG(!std::isfinite(val) || val <= config.tracking_roi_lm_ratio_min,
                      "GazePipelineConfig: tracking_roi_lm_ratio_max must be finite and > tracking_roi_lm_ratio_min.");
    config.tracking_roi_lm_ratio_max = val;
}
float GazePipelineConfig::get_tracking_roi_lm_ratio_max() const { return config.tracking_roi_lm_ratio_max; }

} // namespace godot

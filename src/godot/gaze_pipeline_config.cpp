#include "gaze_pipeline_config.hpp"
#include <godot_cpp/core/class_db.hpp>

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

} // namespace godot

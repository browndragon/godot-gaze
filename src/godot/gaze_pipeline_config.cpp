#include "gaze_pipeline_config.hpp"
#include <godot_cpp/core/class_db.hpp>

namespace godot {

void GazePipelineConfig::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_desired_camera_size", "size"), &GazePipelineConfig::set_desired_camera_size);
    ClassDB::bind_method(D_METHOD("get_desired_camera_size"), &GazePipelineConfig::get_desired_camera_size);
    ADD_PROPERTY(PropertyInfo(Variant::VECTOR2I, "desired_camera_size"), "set_desired_camera_size", "get_desired_camera_size");

    ClassDB::bind_method(D_METHOD("set_debug_image_throttle_interval", "val"), &GazePipelineConfig::set_debug_image_throttle_interval);
    ClassDB::bind_method(D_METHOD("get_debug_image_throttle_interval"), &GazePipelineConfig::get_debug_image_throttle_interval);
    ADD_PROPERTY(PropertyInfo(Variant::INT, "debug_image_throttle_interval"), "set_debug_image_throttle_interval", "get_debug_image_throttle_interval");
}

void GazePipelineConfig::set_desired_camera_size(Vector2i size) {
    config.desired_camera_width = size.x;
    config.desired_camera_height = size.y;
}

Vector2i GazePipelineConfig::get_desired_camera_size() const {
    return Vector2i(config.desired_camera_width, config.desired_camera_height);
}

void GazePipelineConfig::set_debug_image_throttle_interval(int val) { config.debug_image_throttle_interval = val; }
int GazePipelineConfig::get_debug_image_throttle_interval() const { return config.debug_image_throttle_interval; }

} // namespace godot

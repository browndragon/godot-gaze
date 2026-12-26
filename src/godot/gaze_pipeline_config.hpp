/**
 * @file gaze_pipeline_config.hpp
 * @brief Godot Resource for pipeline configurations
 *
 * Exposes camera capture resolution hints and debug preview throttling
 * to Godot scripts as a serializable resource object.
 */
#pragma once
#include <godot_cpp/classes/resource.hpp>
#include "pipeline_config.hpp"

namespace godot {

class GazePipelineConfig : public Resource {
    GDCLASS(GazePipelineConfig, Resource);
private:
    Gaze::PipelineConfig config;
protected:
    static void _bind_methods();
public:
    GazePipelineConfig() = default;
    virtual ~GazePipelineConfig() = default;

    void set_desired_camera_size(Vector2i size);
    Vector2i get_desired_camera_size() const;

    /** Maximum aspect-preserving bounding box (pixels) for debug camera previews. */
    void set_debug_preview_size(Vector2i size);
    Vector2i get_debug_preview_size() const;

    void set_debug_image_throttle_interval(int val);
    int get_debug_image_throttle_interval() const;

    /** Hysteresis deadzone (degrees) for auto-roll hint updates; 0.0 disables hysteresis. */
    void set_roll_hint_hysteresis_deg(float val);
    float get_roll_hint_hysteresis_deg() const;

    /** Minimum acceptable landmark-span / face-bbox ratio during temporal TRACKING. */
    void set_tracking_roi_lm_ratio_min(float val);
    float get_tracking_roi_lm_ratio_min() const;

    /** Maximum acceptable landmark-span / face-bbox ratio during temporal TRACKING. */
    void set_tracking_roi_lm_ratio_max(float val);
    float get_tracking_roi_lm_ratio_max() const;

    Gaze::PipelineConfig get_config() const { return config; }
};

} // namespace godot

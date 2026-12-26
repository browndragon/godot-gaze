/**
 * @file pipeline_config.hpp
 * @brief Pipeline Configurations configuration struct (Layer 2)
 *
 * Defines camera capture resolution hints and debug preview throttling intervals
 * shared across native and web pipelines.
 */
#pragma once

namespace Gaze {

struct PipelineConfig {
    // Desired camera capture resolution (default 640x480)
    int desired_camera_width = 640;
    int desired_camera_height = 480;

    // Maximum bounding box for the aspect-preserving debug camera preview (when debug outputs are requested)
    int debug_preview_width = 320;
    int debug_preview_height = 240;

    // Throttling interval (emit debug outputs every Nth frame on both Native and Web)
    int debug_image_throttle_interval = 1;

    // Hysteresis deadzone (degrees) for auto-roll hint updates; 0.0 disables hysteresis
    float roll_hint_hysteresis_deg = 1.0f;

    // Acceptable landmark-span / face-bbox ratio bounds during temporal TRACKING before SEEKING fallback
    float tracking_roi_lm_ratio_min = 0.55f;
    float tracking_roi_lm_ratio_max = 1.15f;
};

} // namespace Gaze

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

    // Throttling interval for sending debug image/crop data (currently utilized by the web sidecar)
    int debug_image_throttle_interval = 1;
};

} // namespace Gaze

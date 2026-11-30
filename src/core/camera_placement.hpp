/**
 * @file camera_placement.hpp
 * @brief Camera Placement configuration (Layer 4)
 *
 * Defines the physical position of the display screen center relative to the
 * hardware camera optical center (0, 0, 0) in Display-Aligned GodotCamera space.
 * Used by the projection engine to map camera-space coordinates to display coordinates.
 */
#pragma once

#include "opencv_space_conversions.hpp"

namespace Gaze {

struct CameraPlacement {
    // Physical display screen center position relative to camera optical center (0, 0, 0)
    // in Display-Aligned GodotCamera space (in mm):
    //   +X = display left, +Y = display up, -Z = forward toward user
    // Examples (coplanar Z = 0):
    //   (0, 0, 0)       = virtual center anchor (standard default)
    //   (+W/2, 0, 0)    = camera on right bezel
    //   (-W/2, 0, 0)    = camera on left bezel
    //   (0, +H/2, 0)    = camera on bottom bezel
    //   (0, -H/2, 0)    = camera on top bezel
    GodotCameraVector3 offset = GodotCameraVector3(0.0, 0.0, 0.0);

    CameraPlacement() = default;
    explicit CameraPlacement(const GodotCameraVector3& off) : offset(off) {}
};

} // namespace Gaze

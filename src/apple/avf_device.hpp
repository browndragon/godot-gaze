/**
 * @file avf_device.hpp
 * @brief Platform-specific AVFoundation capture device selection (macOS vs iOS).
 */
#pragma once

#import <AVFoundation/AVFoundation.h>

namespace Gaze {

AVCaptureDevice *select_avf_device(int device_id);

} // namespace Gaze

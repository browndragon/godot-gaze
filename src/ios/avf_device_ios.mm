#import "avf_device.hpp"

namespace Gaze {

AVCaptureDevice *select_avf_device(int device_id) {
    AVCaptureDeviceDiscoverySession *discovery = [AVCaptureDeviceDiscoverySession
        discoverySessionWithDeviceTypes:@[AVCaptureDeviceTypeBuiltInWideAngleCamera]
                              mediaType:AVMediaTypeVideo
                               position:AVCaptureDevicePositionFront];
    NSArray<AVCaptureDevice *> *devices = discovery.devices;
    if (devices.count == 0) {
        AVCaptureDevice *fallback = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
        return (device_id == 0) ? fallback : nil;
    }
    if (device_id < 0 || static_cast<NSUInteger>(device_id) >= devices.count) {
        return nil;
    }
    return devices[static_cast<NSUInteger>(device_id)];
}

} // namespace Gaze

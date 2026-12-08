#import "avf_camera.hpp"
#include "../core/log.hpp"

#import <AVFoundation/AVFoundation.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <TargetConditionals.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace Gaze {

namespace {

PixelFormat map_cv_pixel_format(OSType cv_fmt, ColorRange &out_range) {
    switch (cv_fmt) {
        case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange:
            out_range = ColorRange::FULL;
            return PixelFormat::NV12;
        case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
            out_range = ColorRange::VIDEO_BT601;
            return PixelFormat::NV12;
        case kCVPixelFormatType_32BGRA:
            out_range = ColorRange::FULL;
            return PixelFormat::BGRA8;
        case kCVPixelFormatType_422YpCbCr8_yuvs:
            out_range = ColorRange::VIDEO_BT601;
            return PixelFormat::YUY2;
        default:
            out_range = ColorRange::FULL;
            return PixelFormat::UNKNOWN;
    }
}

void release_cv_pixel_buffer_lease(void *handle) {
    CVPixelBufferRef pb = static_cast<CVPixelBufferRef>(handle);
    if (pb) {
        CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        CFRelease(pb);
    }
}

bool ensure_camera_authorization() {
    AVAuthorizationStatus status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
    if (status == AVAuthorizationStatusAuthorized) {
        return true;
    }
    if (status == AVAuthorizationStatusDenied || status == AVAuthorizationStatusRestricted) {
        log_error("AVFCamera_PermissionDenied", "status", static_cast<int>(status));
        return false;
    }

    __block BOOL granted = NO;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL g) {
        granted = g;
        dispatch_semaphore_signal(sem);
    }];
    dispatch_time_t timeout = dispatch_time(DISPATCH_TIME_NOW, 10LL * NSEC_PER_SEC);
    if (dispatch_semaphore_wait(sem, timeout) != 0) {
        log_error("AVFCamera_PermissionTimeout");
        return false;
    }
    if (!granted) {
        log_error("AVFCamera_PermissionRejected");
        return false;
    }
    return true;
}

AVCaptureDevice *select_avf_device(int device_id) {
#if TARGET_OS_IPHONE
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
#else
    NSMutableArray<AVCaptureDeviceType> *types = [NSMutableArray arrayWithObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
    if (@available(macOS 14.0, *)) {
        [types addObject:AVCaptureDeviceTypeExternal];
    } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [types addObject:AVCaptureDeviceTypeExternalUnknown];
#pragma clang diagnostic pop
    }
    AVCaptureDeviceDiscoverySession *discovery = [AVCaptureDeviceDiscoverySession
        discoverySessionWithDeviceTypes:types
                              mediaType:AVMediaTypeVideo
                               position:AVCaptureDevicePositionUnspecified];
    NSArray<AVCaptureDevice *> *devices = discovery.devices;
    if (devices.count == 0 || device_id < 0 || static_cast<NSUInteger>(device_id) >= devices.count) {
        return nil;
    }
    return devices[static_cast<NSUInteger>(device_id)];
#endif
}

AVCaptureSessionPreset pick_session_preset(AVCaptureSession *session, int target_w, int target_h) {
    struct PresetCandidate {
        AVCaptureSessionPreset preset;
        int w;
        int h;
    };
    const PresetCandidate candidates[] = {
        {AVCaptureSessionPreset640x480, 640, 480},
        {AVCaptureSessionPreset1280x720, 1280, 720},
#if !TARGET_OS_IPHONE || __IPHONE_OS_VERSION_MAX_ALLOWED >= 90000
        {AVCaptureSessionPreset1920x1080, 1920, 1080},
#endif
    };

    AVCaptureSessionPreset best = nil;
    int best_score = INT32_MAX;
    for (const auto &c : candidates) {
        if ([session canSetSessionPreset:c.preset]) {
            const int score = std::abs(c.w - target_w) + std::abs(c.h - target_h);
            if (score < best_score) {
                best_score = score;
                best = c.preset;
            }
        }
    }
    return best;
}

} // namespace

} // namespace Gaze

@interface GazeAVFCaptureDelegate : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
@property (nonatomic, assign) void *ownerImpl;
@end

namespace Gaze {

struct AVFCamera::Impl {
    int device_id = 0;
    int target_width = 640;
    int target_height = 480;
    bool initialized = false;
    double start_time = 0.0;

    AVCaptureSession *session = nil;
    AVCaptureVideoDataOutput *output = nil;
    GazeAVFCaptureDelegate *delegate = nil;
    dispatch_queue_t sample_queue = nil;

    std::mutex frame_mutex;
    CVPixelBufferRef latest_pb = nullptr;
    double latest_timestamp = 0.0;
    bool has_new_frame = false;

    void on_sample_buffer(CMSampleBufferRef sample_buffer) {
        if (!sample_buffer) {
            return;
        }
        CVImageBufferRef img = CMSampleBufferGetImageBuffer(sample_buffer);
        if (!img || CFGetTypeID(img) != CVPixelBufferGetTypeID()) {
            return;
        }
        CVPixelBufferRef pb = static_cast<CVPixelBufferRef>(img);
        const size_t w = CVPixelBufferGetWidth(pb);
        const size_t h = CVPixelBufferGetHeight(pb);
        if (w < 16 || h < 16) {
            // Skip tiny placeholder buffers emitted right after session startup.
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        const double ts = std::chrono::duration<double>(now.time_since_epoch()).count() - start_time;

        CFRetain(pb);
        CVPixelBufferRef evicted = nullptr;
        {
            std::lock_guard<std::mutex> lock(frame_mutex);
            evicted = latest_pb;
            latest_pb = pb;
            latest_timestamp = ts;
            has_new_frame = true;
        }
        if (evicted) {
            CFRelease(evicted);
        }
    }
};

} // namespace Gaze

@implementation GazeAVFCaptureDelegate
- (void)captureOutput:(AVCaptureOutput *)captureOutput
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
       fromConnection:(AVCaptureConnection *)connection {
    (void)captureOutput;
    (void)connection;
    auto *impl = static_cast<Gaze::AVFCamera::Impl *>(self.ownerImpl);
    if (impl) {
        impl->on_sample_buffer(sampleBuffer);
    }
}
@end

namespace Gaze {

AVFCamera::AVFCamera(int device) : impl(std::make_unique<Impl>()) {
    impl->device_id = device;
}

AVFCamera::~AVFCamera() {
    release();
}

void AVFCamera::set_resolution(int w, int h) {
    impl->target_width = w;
    impl->target_height = h;
}

bool AVFCamera::wrap_cv_pixel_buffer_lease(
    void *cv_pixel_buffer_ref,
    double timestamp,
    RawFrameLease &out_lease
) {
    out_lease.reset();
    if (!cv_pixel_buffer_ref) {
        return false;
    }
    CVPixelBufferRef pb = static_cast<CVPixelBufferRef>(cv_pixel_buffer_ref);
    if (CFGetTypeID(pb) != CVPixelBufferGetTypeID()) {
        return false;
    }

    if (CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        return false;
    }

    ColorRange range = ColorRange::FULL;
    const OSType cv_fmt = CVPixelBufferGetPixelFormatType(pb);
    const PixelFormat fmt = map_cv_pixel_format(cv_fmt, range);
    const int width = static_cast<int>(CVPixelBufferGetWidth(pb));
    const int height = static_cast<int>(CVPixelBufferGetHeight(pb));

    RawFrameView view;
    if (fmt == PixelFormat::NV12) {
        if (CVPixelBufferGetPlaneCount(pb) >= 2) {
            const uint8_t *y_p = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
            const int32_t y_s = static_cast<int32_t>(CVPixelBufferGetBytesPerRowOfPlane(pb, 0));
            const uint8_t *uv_p = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
            const int32_t uv_s = static_cast<int32_t>(CVPixelBufferGetBytesPerRowOfPlane(pb, 1));
            view = RawFrameView::from_nv12(y_p, y_s, uv_p, uv_s, width, height, range, false);
        }
    } else if (fmt == PixelFormat::BGRA8 || fmt == PixelFormat::YUY2) {
        const uint8_t *base = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(pb));
        const int32_t stride = static_cast<int32_t>(CVPixelBufferGetBytesPerRow(pb));
        const size_t total_bytes = (stride > 0 && height > 0) ? static_cast<size_t>(stride) * static_cast<size_t>(height) : 0;
        view = RawFrameView::from_packed_buffer(fmt, base, total_bytes, width, height, stride, false);
        view.color_range = range;
    }

    if (!view.is_valid()) {
        CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        return false;
    }

    CFRetain(pb);
    out_lease.view = view;
    out_lease.timestamp = timestamp;
    out_lease.native_handle = pb;
    out_lease.release_fn = release_cv_pixel_buffer_lease;
    return true;
}

bool AVFCamera::initialize() {
    release();

    @autoreleasepool {
        log_info("AVFCamera_InitAttempt", "device_id", impl->device_id);
        if (impl->device_id < 0) {
            log_error("AVFCamera_InvalidDeviceId", "device_id", impl->device_id);
            return false;
        }
        if (!ensure_camera_authorization()) {
            return false;
        }

        AVCaptureDevice *device = select_avf_device(impl->device_id);
        if (!device) {
            log_error("AVFCamera_DeviceNotFound", "device_id", impl->device_id);
            return false;
        }

        NSError *err = nil;
        AVCaptureDeviceInput *input = [AVCaptureDeviceInput deviceInputWithDevice:device error:&err];
        if (!input || err) {
            log_error("AVFCamera_DeviceInputFailed", "device_id", impl->device_id);
            return false;
        }

        AVCaptureSession *session = [[AVCaptureSession alloc] init];
        [session beginConfiguration];

        AVCaptureSessionPreset preset = pick_session_preset(session, impl->target_width, impl->target_height);
        if (preset) {
            [session setSessionPreset:preset];
        }
        if (![session canAddInput:input]) {
            [session commitConfiguration];
            log_error("AVFCamera_CannotAddInput");
            return false;
        }
        [session addInput:input];

        AVCaptureVideoDataOutput *output = [[AVCaptureVideoDataOutput alloc] init];
        output.alwaysDiscardsLateVideoFrames = YES;

        NSArray<NSNumber *> *supported = output.availableVideoCVPixelFormatTypes;
        NSNumber *chosen_fmt = @(kCVPixelFormatType_32BGRA);
        const OSType preferred[] = {
            kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,
            kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
            kCVPixelFormatType_32BGRA
        };
        for (OSType p : preferred) {
            if ([supported containsObject:@(p)]) {
                chosen_fmt = @(p);
                break;
            }
        }
        output.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey : chosen_fmt};

        if (![session canAddOutput:output]) {
            [session commitConfiguration];
            log_error("AVFCamera_CannotAddOutput");
            return false;
        }
        [session addOutput:output];

        AVCaptureConnection *conn = [output connectionWithMediaType:AVMediaTypeVideo];
        if (conn) {
            if (conn.supportsVideoMirroring) {
                conn.automaticallyAdjustsVideoMirroring = NO;
                conn.videoMirrored = NO;
            }
        }

        GazeAVFCaptureDelegate *delegate = [[GazeAVFCaptureDelegate alloc] init];
        delegate.ownerImpl = impl.get();
        dispatch_queue_t queue = dispatch_queue_create("com.godotgaze.avfcamera.sample", DISPATCH_QUEUE_SERIAL);
        [output setSampleBufferDelegate:delegate queue:queue];

        [session commitConfiguration];

        const auto now = std::chrono::steady_clock::now();
        impl->start_time = std::chrono::duration<double>(now.time_since_epoch()).count();
        impl->session = session;
        impl->output = output;
        impl->delegate = delegate;
        impl->sample_queue = queue;

        [session startRunning];
        if (!session.running) {
            log_error("AVFCamera_SessionFailedToStart");
            release();
            return false;
        }

        impl->initialized = true;
        log_info("AVFCamera_InitSuccess", "device_id", impl->device_id, "cv_fmt", static_cast<int>(chosen_fmt.unsignedIntValue));
        return true;
    }
}

bool AVFCamera::grab_frame_lease(RawFrameLease &out_lease) {
    out_lease.reset();
    if (!impl->initialized) {
        return false;
    }

    CVPixelBufferRef pb = nullptr;
    double ts = 0.0;
    {
        std::lock_guard<std::mutex> lock(impl->frame_mutex);
        if (!impl->has_new_frame || !impl->latest_pb) {
            return false;
        }
        pb = impl->latest_pb;
        impl->latest_pb = nullptr;
        ts = impl->latest_timestamp;
        impl->has_new_frame = false;
    }

    const bool ok = wrap_cv_pixel_buffer_lease(pb, ts, out_lease);
    CFRelease(pb);
    return ok;
}

void AVFCamera::release() {
    @autoreleasepool {
        if (impl->delegate) {
            impl->delegate.ownerImpl = nullptr;
        }
        if (impl->output) {
            [impl->output setSampleBufferDelegate:nil queue:nil];
        }
        if (impl->session) {
            if (impl->session.running) {
                [impl->session stopRunning];
            }
        }
        if (impl->sample_queue) {
            dispatch_sync(impl->sample_queue, ^{});
        }

        CVPixelBufferRef leftover = nullptr;
        {
            std::lock_guard<std::mutex> lock(impl->frame_mutex);
            leftover = impl->latest_pb;
            impl->latest_pb = nullptr;
            impl->has_new_frame = false;
        }
        if (leftover) {
            CFRelease(leftover);
        }

        impl->output = nil;
        impl->delegate = nil;
        impl->session = nil;
        impl->sample_queue = nil;

        if (impl->initialized) {
            impl->initialized = false;
            log_info("AVFCamera_Released", "device_id", impl->device_id);
        }
    }
}

} // namespace Gaze

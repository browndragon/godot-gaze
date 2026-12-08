#include "wmf_camera.hpp"
#include "../core/log.hpp"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <combaseapi.h>

#ifdef _MSC_VER
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace Gaze {

namespace {

bool negotiate_best_frame_size(
    IMFSourceReader *reader,
    int target_width,
    int target_height,
    UINT32 &out_width,
    UINT32 &out_height
) {
    out_width = 0;
    out_height = 0;
    int best_score = INT_MAX;

    for (DWORD idx = 0;; ++idx) {
        IMFMediaType *pNative = nullptr;
        HRESULT hr = reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, idx, &pNative);
        if (hr == MF_E_NO_MORE_TYPES || FAILED(hr) || !pNative) {
            break;
        }
        UINT32 w = 0;
        UINT32 h = 0;
        if (SUCCEEDED(MFGetAttributeSize(pNative, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
            int score = std::abs(static_cast<int>(w) - target_width) +
                        std::abs(static_cast<int>(h) - target_height);
            if (score < best_score) {
                best_score = score;
                out_width = w;
                out_height = h;
            }
        }
        pNative->Release();
        if (best_score == 0) {
            break;
        }
    }
    return (out_width > 0 && out_height > 0);
}

int32_t read_current_stride(IMFSourceReader *reader, UINT32 width) {
    IMFMediaType *pCurrentType = nullptr;
    HRESULT hr = reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &pCurrentType);
    if (SUCCEEDED(hr) && pCurrentType) {
        UINT32 stride_u32 = 0;
        HRESULT hr_stride = pCurrentType->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride_u32);
        pCurrentType->Release();
        if (SUCCEEDED(hr_stride) && stride_u32 != 0) {
            return static_cast<int32_t>(stride_u32);
        }
    }
    // WMF DIB RGB24 defaults to bottom-up with 4-byte aligned rows when MF_MT_DEFAULT_STRIDE is absent.
    const int32_t packed_row = static_cast<int32_t>(width) * 3;
    const int32_t aligned_row = (packed_row + 3) & ~3;
    return -aligned_row;
}

} // namespace

WMFCamera::WMFCamera(int device) : device_id(device) {}

WMFCamera::~WMFCamera() {
    release();
}

void WMFCamera::set_resolution(int w, int h) {
    target_width = w;
    target_height = h;
}

bool WMFCamera::initialize() {
    release();

    log_info("WMFCamera_InitAttempt", "device_id", device_id);
    if (device_id < 0) {
        log_error("WMFCamera_InvalidDeviceId", "device_id", device_id);
        return false;
    }

    auto now = std::chrono::steady_clock::now();
    start_time = std::chrono::duration<double>(now.time_since_epoch()).count();

    std::atomic<bool> init_done{false};
    bool init_success = false;
    std::mutex init_mutex;
    std::condition_variable init_cv;

    capture_running.store(true);
    capture_thread = std::thread(
        &WMFCamera::capture_loop,
        this,
        &init_done,
        &init_success,
        &init_mutex,
        &init_cv
    );

    {
        std::unique_lock<std::mutex> lock(init_mutex);
        init_cv.wait(lock, [&]() { return init_done.load(); });
    }

    if (!init_success) {
        capture_running.store(false);
        if (capture_thread.joinable()) {
            capture_thread.join();
        }
        return false;
    }

    m_initialized = true;
    log_info("WMFCamera_InitSuccess", "device_id", device_id);
    return true;
}

void WMFCamera::capture_loop(
    std::atomic<bool> *init_done,
    bool *init_success,
    std::mutex *init_mutex,
    std::condition_variable *init_cv
) {
    auto signal_init = [&](bool ok) {
        std::lock_guard<std::mutex> lock(*init_mutex);
        *init_success = ok;
        init_done->store(true);
        init_cv->notify_one();
    };

    bool com_initialized = false;
    bool mf_started = false;
    IMFSourceReader *reader = nullptr;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(hr)) {
        com_initialized = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        log_error("WMFCamera_CoInitializeFailed", "hr", hr);
        signal_init(false);
        return;
    }

    auto cleanup = [&]() {
        if (reader) {
            reader->Release();
            reader = nullptr;
        }
        if (mf_started) {
            MFShutdown();
            mf_started = false;
        }
        if (com_initialized) {
            CoUninitialize();
            com_initialized = false;
        }
    };

    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) {
        log_error("WMFCamera_MFStartupFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }
    mf_started = true;

    IMFAttributes *pEnumAttrs = nullptr;
    hr = MFCreateAttributes(&pEnumAttrs, 1);
    if (FAILED(hr)) {
        log_error("WMFCamera_CreateAttributesFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }

    hr = pEnumAttrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) {
        pEnumAttrs->Release();
        log_error("WMFCamera_SetGUIDFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }

    IMFActivate **ppDevices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(pEnumAttrs, &ppDevices, &count);
    pEnumAttrs->Release();
    if (FAILED(hr)) {
        log_error("WMFCamera_EnumDevicesFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }

    if (device_id < 0 || count == 0 || static_cast<UINT32>(device_id) >= count) {
        for (UINT32 i = 0; i < count; ++i) {
            ppDevices[i]->Release();
        }
        CoTaskMemFree(ppDevices);
        log_error("WMFCamera_DeviceNotFound", "device_id", device_id, "count", count);
        cleanup();
        signal_init(false);
        return;
    }

    IMFMediaSource *pSource = nullptr;
    hr = ppDevices[device_id]->ActivateObject(IID_PPV_ARGS(&pSource));
    for (UINT32 i = 0; i < count; ++i) {
        ppDevices[i]->Release();
    }
    CoTaskMemFree(ppDevices);

    if (FAILED(hr) || !pSource) {
        log_error("WMFCamera_ActivateObjectFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }

    IMFAttributes *pReaderAttrs = nullptr;
    hr = MFCreateAttributes(&pReaderAttrs, 1);
    if (SUCCEEDED(hr) && pReaderAttrs) {
        pReaderAttrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }
    hr = MFCreateSourceReaderFromMediaSource(pSource, pReaderAttrs, &reader);
    if (pReaderAttrs) {
        pReaderAttrs->Release();
    }
    pSource->Release();
    if (FAILED(hr) || !reader) {
        log_error("WMFCamera_CreateReaderFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }

    UINT32 best_w = 0;
    UINT32 best_h = 0;
    bool has_size = negotiate_best_frame_size(reader, target_width, target_height, best_w, best_h);

    IMFMediaType *pType = nullptr;
    hr = MFCreateMediaType(&pType);
    if (FAILED(hr) || !pType) {
        log_error("WMFCamera_CreateMediaTypeFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }

    hr = pType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) {
        hr = pType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB24);
    }
    if (SUCCEEDED(hr) && has_size) {
        hr = MFSetAttributeSize(pType, MF_MT_FRAME_SIZE, best_w, best_h);
    }
    if (SUCCEEDED(hr)) {
        hr = reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, pType);
    }
    pType->Release();

    if (FAILED(hr)) {
        log_error("WMFCamera_SetMediaTypeFailed", "hr", hr);
        cleanup();
        signal_init(false);
        return;
    }

    signal_init(true);

    std::vector<unsigned char> staging_bgr;
    while (capture_running.load()) {
        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        IMFSample *pSample = nullptr;

        hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIndex, &flags, &timestamp, &pSample);
        if (!capture_running.load()) {
            if (pSample) pSample->Release();
            break;
        }
        if ((flags & MF_SOURCE_READERF_STREAMTICK) || (SUCCEEDED(hr) && !pSample && !(flags & MF_SOURCE_READERF_ENDOFSTREAM))) {
            if (pSample) pSample->Release();
            continue;
        }
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
            if (pSample) pSample->Release();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (!pSample) {
            continue;
        }

        IMFMediaBuffer *pBuffer = nullptr;
        hr = pSample->GetBufferByIndex(0, &pBuffer);
        if (SUCCEEDED(hr) && pBuffer) {
            BYTE *pData = nullptr;
            DWORD currentLen = 0;
            hr = pBuffer->Lock(&pData, nullptr, &currentLen);
            if (SUCCEEDED(hr) && pData) {
                IMFMediaType *pCurrentType = nullptr;
                UINT32 w = best_w;
                UINT32 h = best_h;
                if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &pCurrentType)) && pCurrentType) {
                    MFGetAttributeSize(pCurrentType, MF_MT_FRAME_SIZE, &w, &h);
                    pCurrentType->Release();
                }
                if (w == 0 || h == 0) {
                    w = static_cast<UINT32>(target_width);
                    h = static_cast<UINT32>(target_height);
                }

                const int32_t stride_bytes = read_current_stride(reader, w);
                RawFrameView test_view = RawFrameView::from_packed_buffer(
                    PixelFormat::BGR8,
                    reinterpret_cast<const uint8_t *>(pData),
                    static_cast<size_t>(currentLen),
                    static_cast<int>(w),
                    static_cast<int>(h),
                    stride_bytes,
                    false
                );
                const bool valid_raw = test_view.is_valid();
                if (valid_raw) {
                    staging_bgr.assign(
                        reinterpret_cast<const uint8_t *>(pData),
                        reinterpret_cast<const uint8_t *>(pData) + static_cast<size_t>(currentLen)
                    );
                }

                pBuffer->Unlock();

                if (valid_raw) {
                    auto now_sample = std::chrono::steady_clock::now();
                    double current_time = std::chrono::duration<double>(now_sample.time_since_epoch()).count();
                    std::lock_guard<std::mutex> lock(frame_mutex);
                    std::swap(latest_frame_buffer, staging_bgr);
                    latest_width = static_cast<int>(w);
                    latest_height = static_cast<int>(h);
                    latest_stride = stride_bytes;
                    latest_timestamp = current_time - start_time;
                    has_new_frame = true;
                }
            }
            pBuffer->Release();
        }
        pSample->Release();
    }

    cleanup();
}

bool WMFCamera::grab_frame_lease(RawFrameLease &out_lease) {
    out_lease.reset();
    if (!m_initialized) {
        return false;
    }

    struct WmfLeaseHolder {
        std::vector<uint8_t> data;
    };
    auto *holder = new WmfLeaseHolder();
    int w = 0;
    int h = 0;
    int32_t stride = 0;
    double ts = 0.0;

    {
        std::lock_guard<std::mutex> lock(frame_mutex);
        if (!has_new_frame || latest_frame_buffer.empty() || latest_width <= 0 || latest_height <= 0) {
            delete holder;
            return false;
        }
        std::swap(holder->data, latest_frame_buffer);
        w = latest_width;
        h = latest_height;
        stride = latest_stride;
        ts = latest_timestamp;
        has_new_frame = false;
    }

    RawFrameView view = RawFrameView::from_packed_buffer(
        PixelFormat::BGR8,
        holder->data.data(),
        holder->data.size(),
        w,
        h,
        stride,
        false
    );
    if (!view.is_valid()) {
        delete holder;
        return false;
    }

    out_lease.view = view;
    out_lease.timestamp = ts;
    out_lease.native_handle = holder;
    out_lease.release_fn = [](void *handle) {
        delete static_cast<WmfLeaseHolder *>(handle);
    };
    return true;
}

void WMFCamera::release() {
    capture_running.store(false);
    if (capture_thread.joinable()) {
        capture_thread.join();
    }
    {
        std::lock_guard<std::mutex> lock(frame_mutex);
        latest_frame_buffer.clear();
        has_new_frame = false;
        latest_width = 0;
        latest_height = 0;
    }
    if (m_initialized) {
        m_initialized = false;
        log_info("WMFCamera_Released", "device_id", device_id);
    }
}

} // namespace Gaze

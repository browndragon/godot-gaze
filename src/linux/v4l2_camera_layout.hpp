/**
 * @file v4l2_camera_layout.hpp
 * @brief Pure-C++ Linux V4L2 buffer layout mapper & 4-slot MMAP ring state tracker.
 *
 * Zero Linux kernel headers so all platforms can unit-test format and ring-slot contracts.
 */
#pragma once

#include "../core/raw_frame.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Gaze {

enum class V4L2FourCC : uint8_t {
    NV12 = 0,
    YUYV = 1,
    BGR24 = 2,
    RGB24 = 3
};

inline RawFrameView build_v4l2_raw_view(
    V4L2FourCC fmt,
    const uint8_t *base,
    size_t buffer_bytes,
    int width,
    int height,
    int32_t bytes_per_line,
    ColorRange range = ColorRange::VIDEO_BT601,
    bool hflip = false
) {
    if (!base || width <= 0 || height <= 0 || width > 8192 || height > 8192 || bytes_per_line <= 0) {
        return RawFrameView{};
    }

    if (fmt == V4L2FourCC::NV12) {
        if (!RawFrameView::is_valid_stride(bytes_per_line, static_cast<size_t>(width))) {
            return RawFrameView{};
        }
        const size_t total_rows = static_cast<size_t>(height) + static_cast<size_t>((height + 1) / 2);
        const size_t min_bytes = static_cast<size_t>(bytes_per_line) * total_rows;
        if (buffer_bytes < min_bytes) {
            return RawFrameView{};
        }
        const uint8_t *uv_plane = base + static_cast<size_t>(bytes_per_line) * static_cast<size_t>(height);
        RawFrameView view = RawFrameView::from_nv12(base, bytes_per_line, uv_plane, bytes_per_line, width, height, range, hflip);
        return view.is_valid() ? view : RawFrameView{};
    }

    PixelFormat raw_fmt = PixelFormat::BGR8;
    if (fmt == V4L2FourCC::YUYV) {
        raw_fmt = PixelFormat::YUY2;
    } else if (fmt == V4L2FourCC::RGB24) {
        raw_fmt = PixelFormat::RGB8;
    }

    RawFrameView view = RawFrameView::from_packed_buffer(
        raw_fmt, base, buffer_bytes, width, height, bytes_per_line, hflip
    );
    if (!view.is_valid()) {
        return RawFrameView{};
    }
    if (fmt == V4L2FourCC::YUYV) {
        view.color_range = range;
    }
    return view;
}

class V4L2RingTracker {
public:
    enum class SlotState : uint8_t {
        FREE = 0,
        QUEUED = 1,
        LATEST = 2,
        LEASED = 3
    };

private:
    std::vector<SlotState> slots;
    int m_latest_slot = -1;
    int m_active_leases = 0;

    bool valid_index(int idx) const {
        return idx >= 0 && idx < static_cast<int>(slots.size());
    }

public:
    explicit V4L2RingTracker(int num_slots = 4)
        : slots(num_slots > 0 ? static_cast<size_t>(num_slots) : 0, SlotState::FREE) {}

    void reset(int num_slots = 4) {
        slots.assign(num_slots > 0 ? static_cast<size_t>(num_slots) : 0, SlotState::FREE);
        m_latest_slot = -1;
        m_active_leases = 0;
    }

    int slot_count() const {
        return static_cast<int>(slots.size());
    }

    SlotState state(int idx) const {
        return valid_index(idx) ? slots[idx] : SlotState::FREE;
    }

    int latest_index() const {
        return m_latest_slot;
    }

    int active_leases() const {
        return m_active_leases;
    }

    bool mark_queued(int idx) {
        if (!valid_index(idx) || slots[idx] != SlotState::FREE) {
            return false;
        }
        slots[idx] = SlotState::QUEUED;
        return true;
    }

    bool on_frame_dequeued(int idx, int &out_evicted_slot) {
        out_evicted_slot = -1;
        if (!valid_index(idx) || slots[idx] != SlotState::QUEUED) {
            return false;
        }
        if (m_latest_slot >= 0 && m_latest_slot != idx && slots[m_latest_slot] == SlotState::LATEST) {
            slots[m_latest_slot] = SlotState::FREE;
            out_evicted_slot = m_latest_slot;
        }
        slots[idx] = SlotState::LATEST;
        m_latest_slot = idx;
        return true;
    }

    int acquire_latest_for_lease() {
        if (!valid_index(m_latest_slot) || slots[m_latest_slot] != SlotState::LATEST) {
            return -1;
        }
        const int idx = m_latest_slot;
        m_latest_slot = -1;
        slots[idx] = SlotState::LEASED;
        ++m_active_leases;
        return idx;
    }

    bool release_lease(int idx) {
        if (!valid_index(idx) || slots[idx] != SlotState::LEASED) {
            return false;
        }
        slots[idx] = SlotState::FREE;
        if (m_active_leases > 0) {
            --m_active_leases;
        }
        return true;
    }

    int release_unread_latest() {
        if (!valid_index(m_latest_slot) || slots[m_latest_slot] != SlotState::LATEST) {
            return -1;
        }
        const int idx = m_latest_slot;
        m_latest_slot = -1;
        slots[idx] = SlotState::FREE;
        return idx;
    }
};

} // namespace Gaze

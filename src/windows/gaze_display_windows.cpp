#include "gaze_display_windows.hpp"
#include "../core/display_metrics_math.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shcore.lib")
#endif

namespace Gaze {

namespace {

struct WinMonitorEntry {
    HMONITOR hmon = nullptr;
    RECT rc_monitor{};
    bool is_primary = false;
    double scale_factor = 1.0;
    double dpi_x = 96.0;
    double dpi_y = 96.0;
};

BOOL CALLBACK enum_monitors_proc(HMONITOR hmon, HDC /*hdc*/, LPRECT /*lprc*/, LPARAM dw_data) {
    auto *monitors = reinterpret_cast<std::vector<WinMonitorEntry> *>(dw_data);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hmon, &mi)) {
        return TRUE;
    }

    WinMonitorEntry entry;
    entry.hmon = hmon;
    entry.rc_monitor = mi.rcMonitor;
    entry.is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

    int px_w = mi.rcMonitor.right - mi.rcMonitor.left;
    int px_h = mi.rcMonitor.bottom - mi.rcMonitor.top;

    UINT eff_x = 96;
    UINT eff_y = 96;
    if (SUCCEEDED(GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &eff_x, &eff_y)) && eff_x > 0) {
        entry.scale_factor = static_cast<double>(eff_x) / 96.0;
    }

    UINT raw_x = 0;
    UINT raw_y = 0;
    if (SUCCEEDED(GetDpiForMonitor(hmon, MDT_RAW_DPI, &raw_x, &raw_y)) && raw_x > 0 && raw_y > 0) {
        entry.dpi_x = static_cast<double>(raw_x);
        entry.dpi_y = static_cast<double>(raw_y);
    } else {
        double edid_dpi_x = 0.0;
        double edid_dpi_y = 0.0;
        HDC mdc = CreateDCW(L"DISPLAY", mi.szDevice, nullptr, nullptr);
        if (mdc) {
            int horz_mm = GetDeviceCaps(mdc, HORZSIZE);
            int vert_mm = GetDeviceCaps(mdc, VERTSIZE);
            if (horz_mm > 0 && vert_mm > 0 && px_w > 0 && px_h > 0) {
                edid_dpi_x = (static_cast<double>(px_w) * 25.4) / static_cast<double>(horz_mm);
                edid_dpi_y = (static_cast<double>(px_h) * 25.4) / static_cast<double>(vert_mm);
            }
            DeleteDC(mdc);
        }
        if (edid_dpi_x > 0.0 && edid_dpi_y > 0.0) {
            entry.dpi_x = edid_dpi_x;
            entry.dpi_y = edid_dpi_y;
        } else {
            entry.dpi_x = (eff_x > 0) ? static_cast<double>(eff_x) : 96.0;
            entry.dpi_y = (eff_y > 0) ? static_cast<double>(eff_y) : 96.0;
        }
    }

    monitors->push_back(entry);
    return TRUE;
}

std::vector<WinMonitorEntry> collect_monitors_primary_first() {
    std::vector<WinMonitorEntry> monitors;
    EnumDisplayMonitors(nullptr, nullptr, enum_monitors_proc, reinterpret_cast<LPARAM>(&monitors));
    std::stable_sort(monitors.begin(), monitors.end(), [](const WinMonitorEntry &a, const WinMonitorEntry &b) {
        return a.is_primary && !b.is_primary;
    });
    return monitors;
}

} // namespace

GazeDisplayMetrics gaze_windows_get_display_metrics(int screen_index) {
    std::vector<WinMonitorEntry> monitors = collect_monitors_primary_first();
    if (!monitors.empty()) {
        size_t idx = (screen_index >= 0 && static_cast<size_t>(screen_index) < monitors.size())
            ? static_cast<size_t>(screen_index)
            : 0;
        const WinMonitorEntry &target = monitors[idx];
        int px_w = target.rc_monitor.right - target.rc_monitor.left;
        int px_h = target.rc_monitor.bottom - target.rc_monitor.top;
        return metrics_from_dpi(px_w, px_h, target.dpi_x, target.dpi_y, target.scale_factor);
    }

    HDC hdc = GetDC(nullptr);
    if (!hdc) {
        return GazeDisplayMetrics{};
    }
    int px_w = GetDeviceCaps(hdc, HORZRES);
    int px_h = GetDeviceCaps(hdc, VERTRES);
    int log_x = GetDeviceCaps(hdc, LOGPIXELSX);
    int log_y = GetDeviceCaps(hdc, LOGPIXELSY);
    int horz_mm = GetDeviceCaps(hdc, HORZSIZE);
    int vert_mm = GetDeviceCaps(hdc, VERTSIZE);
    ReleaseDC(nullptr, hdc);

    double scale = (log_x > 0) ? (static_cast<double>(log_x) / 96.0) : 1.0;
    double dpi_x = (horz_mm > 0 && px_w > 0) ? (static_cast<double>(px_w) * 25.4 / horz_mm) : (log_x > 0 ? log_x : 96.0);
    double dpi_y = (vert_mm > 0 && px_h > 0) ? (static_cast<double>(px_h) * 25.4 / vert_mm) : (log_y > 0 ? log_y : 96.0);
    return metrics_from_dpi(px_w, px_h, dpi_x, dpi_y, scale);
}

GazeWindowRect gaze_windows_get_window_rect(int /*window_index*/, uintptr_t native_hwnd) {
    GazeWindowRect rect;

    HWND hwnd = reinterpret_cast<HWND>(native_hwnd);
    if (!hwnd || !IsWindow(hwnd)) {
        hwnd = GetActiveWindow();
        if (!hwnd) {
            hwnd = GetForegroundWindow();
        }
    }

    // Per-Monitor DPI-Aware v2 client rect is already in physical desktop win_px (no /scale_factor).
    if (hwnd && IsWindow(hwnd)) {
        RECT rc{};
        if (GetClientRect(hwnd, &rc)) {
            POINT pt = { rc.left, rc.top };
            if (ClientToScreen(hwnd, &pt)) {
                rect.x = static_cast<int>(pt.x);
                rect.y = static_cast<int>(pt.y);
                rect.width = static_cast<int>(rc.right - rc.left);
                rect.height = static_cast<int>(rc.bottom - rc.top);
            }
        }
    }

    if (rect.width <= 0 || rect.height <= 0) {
        std::vector<WinMonitorEntry> monitors = collect_monitors_primary_first();
        if (!monitors.empty()) {
            const RECT &r = monitors[0].rc_monitor;
            rect.x = static_cast<int>(r.left);
            rect.y = static_cast<int>(r.top);
            rect.width = static_cast<int>(r.right - r.left);
            rect.height = static_cast<int>(r.bottom - r.top);
        }
    }

    return rect;
}

GazeMousePoint gaze_windows_get_mouse_position() {
    GazeMousePoint pt;
    POINT p{};
    if (GetCursorPos(&p)) {
        // Per-Monitor DPI-Aware cursor coordinates are already physical desktop win_px.
        pt.x = static_cast<double>(p.x);
        pt.y = static_cast<double>(p.y);
        pt.valid = true;
    }
    return pt;
}

int64_t gaze_windows_get_mouse_button_state() {
    int64_t mask = 0;
    if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) mask |= 1;
    if (GetAsyncKeyState(VK_RBUTTON) & 0x8000) mask |= 2;
    if (GetAsyncKeyState(VK_MBUTTON) & 0x8000) mask |= 4;
    return mask;
}

} // namespace Gaze
#else
namespace Gaze {
GazeDisplayMetrics gaze_windows_get_display_metrics(int) { return GazeDisplayMetrics{}; }
GazeWindowRect gaze_windows_get_window_rect(int, uintptr_t) { return GazeWindowRect{}; }
GazeMousePoint gaze_windows_get_mouse_position() { return GazeMousePoint{}; }
int64_t gaze_windows_get_mouse_button_state() { return 0; }
} // namespace Gaze
#endif

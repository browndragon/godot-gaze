/**
 * @dir src/windows
 * @brief Windows-specific display geometry and camera capture implementations.
 *
 * This directory isolates Windows-only APIs from the cross-platform codebase and is compiled
 * selectively when targeting Windows:
 * - `gaze_display_windows.{hpp,cpp}` & `gaze_display_server_windows.cpp`: Per-Monitor DPI-Aware v2
 *   monitor enumeration (`EnumDisplayMonitors`, `Shcore` `GetDpiForMonitor`) and border-free client
 *   `HWND` geometry in physical Godot Window Pixels (`win_px`).
 * - `wmf_camera.{hpp,cpp}`: Non-blocking dedicated-thread Windows Media Foundation (`WMF`) camera
 *   capture with video processor normalization (`NV12`/`YUY2`/`MJPG` -> `MFVideoFormat_RGB24`),
 *   native resolution negotiation, and signed/padded BGR24 stride unpacking.
 */

# Windows Native Platform Layer

This directory contains Windows-only implementations for display geometry (`gaze_display_windows.cpp`, `gaze_display_server_windows.cpp`) and Windows Media Foundation camera capture (`wmf_camera.cpp/hpp`).

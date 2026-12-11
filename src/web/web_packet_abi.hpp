/**
 * @file web_packet_abi.hpp
 * @brief Canonical 128-float Web Worker packet layout shared between gaze_worker_core and gaze_pipeline_runner_web.
 */
#pragma once

namespace Gaze::WebABI {

constexpr int kPacketFloatCount = 128;

enum PacketIndex : int {
    FACE_DETECTED = 0,
    GAZE_SUCCESS = 1,
    TRACKING_MODE = 2,
    CAMERA_WIDTH = 3,
    CAMERA_HEIGHT = 4,
    ROLL_HINT_RAD = 5,
    LEFT_EYE_OPENNESS = 6,
    RIGHT_EYE_OPENNESS = 7,
    FACE_SCORE = 8,
    LANDMARK_RMSE_PX = 9,
    LANDMARK_QUALITY = 10,

    HEAD_BASIS_XX = 11, // 9 floats: 11..19
    HEAD_TRANSLATION_X = 20, // 3 floats: 20..22
    HEAD_ROTATION_X = 23, // 3 floats: 23..25
    GAZE_ORIGIN_X = 26, // 3 floats: 26..28
    GAZE_DIRECTION_X = 29, // 3 floats: 29..31
    FACE_BBOX_X = 32, // 4 floats: 32..35
    FACE_OBB_BASE = 36, // 8 floats: 36..43
    LANDMARKS_2D_BASE = 44, // 70 floats: 44..113

    TIMING_ROLL_PREWARP_MS = 114,
    TIMING_FACE_YUNET_MS = 115,
    TIMING_LANDMARK_ADAS_MS = 116,
    TIMING_PNP_SOLVE_MS = 117,
    TIMING_EYE_CROP_WARP_MS = 118,
    TIMING_EYE_STATE_MS = 119,
    TIMING_GAZE_DIRECTION_MS = 120,
    TIMING_UNROLL_MS = 121,
    TIMING_TOTAL_MS = 122,
};

} // namespace Gaze::WebABI

/**
 * @file ort_session_utils.hpp
 * @brief Shared ONNX Runtime session and CPU memory-info helpers.
 */
#pragma once

#include <onnxruntime_cxx_api.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Gaze {

inline Ort::MemoryInfo create_cpu_memory_info() {
    return Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
}

/**
 * @brief Creates an Ort::Session from either an in-memory buffer or a filesystem path.
 *
 * When loading from memory (`load_from_buffer == true`), clears and releases `model_buffer`
 * immediately after session construction because ONNX Runtime copies ORT format bytes internally
 * unless `use_ort_model_bytes_directly` is enabled.
 */
std::unique_ptr<Ort::Session> init_ort_session_from_source(
    bool load_from_buffer,
    std::vector<uint8_t> &model_buffer,
    const std::string &model_path,
    const char *log_prefix
);

} // namespace Gaze

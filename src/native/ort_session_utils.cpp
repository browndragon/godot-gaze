#include "ort_session_utils.hpp"
#include "platform_ort.hpp"
#include "../core/log.hpp"

namespace Gaze {

std::unique_ptr<Ort::Session> init_ort_session_from_source(
    bool load_from_buffer,
    std::vector<uint8_t> &model_buffer,
    const std::string &model_path,
    const char *log_prefix
) {
    const std::string prefix = log_prefix ? log_prefix : "ORTModel";

    Ort::Env &ort_env = get_ort_env();
    Ort::SessionOptions session_options;
    session_options.SetIntraOpNumThreads(1);
    session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_BASIC);

    std::unique_ptr<Ort::Session> session;
    if (load_from_buffer) {
        if (model_buffer.empty()) {
            log_error(prefix + "InitFailed", "reason", "Buffer is empty");
            return nullptr;
        }
        log_info(prefix + "InitBuffer", "size", static_cast<int>(model_buffer.size()));
        session = platform_create_ort_session(ort_env, model_buffer, &session_options);
        if (session) {
            std::vector<uint8_t>().swap(model_buffer);
        }
    } else {
        if (model_path.empty()) {
            log_error(prefix + "InitFailed", "reason", "Model path is empty");
            return nullptr;
        }
        log_info(prefix + "InitPath", "model_path", model_path);
        session = platform_create_ort_session(ort_env, model_path, &session_options);
    }

    if (!session) {
        log_error(prefix + "SessionNull");
        return nullptr;
    }
    return session;
}

} // namespace Gaze

/**
 * @file web_binding_state.hpp
 * @brief Web Emscripten JavaScript bindings bridging Godot C++ and gaze_bridge.js (Web only).
 */
#pragma once

#include "../core/raw_frame.hpp"
#include <godot_cpp/classes/java_script_object.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <cstdint>
#include <functional>
#include <vector>

namespace godot {

struct WebResultPayload {
    double timestamp = 0.0;
    float packet[128] = {0.0f};
    bool has_packet = false;
    std::vector<uint8_t> preview_rgb;
    int preview_w = 0;
    int preview_h = 0;
    std::vector<uint8_t> left_eye_rgb;
    std::vector<uint8_t> right_eye_rgb;
};

class WebBindingState : public RefCounted {
    GDCLASS(WebBindingState, RefCounted);

private:
    Ref<JavaScriptObject> permission_callback;
    Ref<JavaScriptObject> feed_callback;
    Ref<JavaScriptObject> ready_callback;
    Ref<JavaScriptObject> error_callback;
    std::vector<uint8_t> raw_scratch;
    std::function<void(const WebResultPayload &)> result_handler;
    bool callbacks_initialized = false;

protected:
    static void _bind_methods();

public:
    WebBindingState() = default;
    virtual ~WebBindingState();

    void set_result_handler(std::function<void(const WebResultPayload &)> handler);
    void setup_callbacks();
    bool init_models(
        const std::vector<uint8_t> &yunet,
        const std::vector<uint8_t> &landmarks,
        const std::vector<uint8_t> &eye_state,
        const std::vector<uint8_t> &gaze
    );
    void set_flags(
        double focal_length_px,
        double camera_roll_deg,
        bool auto_roll_enabled,
        float roll_hint_rad,
        bool debug_outputs_requested,
        int debug_preview_width,
        int debug_preview_height,
        int debug_image_throttle_interval,
        float roll_hint_hysteresis_deg,
        float tracking_roi_lm_ratio_min,
        float tracking_roi_lm_ratio_max
    );
    bool submit_raw_frame(const Gaze::RawFrameView &view, double timestamp_sec);
    void reset_worker();
    bool is_worker_ready() const;
    bool is_worker_busy() const;
    void cleanup();

    static bool extract_latest_result(WebResultPayload &out_payload);

    // Web callbacks invoked from JavaScript
    void feed_gaze_web_raw(const Array &args);
    void on_sidecar_ready(const Array &args);
    void on_permission_result(const Array &args);
    void on_worker_error(const Array &args);
};

} // namespace godot

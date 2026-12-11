/**
 * @file web_bridge_helpers.hpp
 * @brief Shared Web JS script-injection helper (Web only).
 */
#pragma once

#include <emscripten.h>

namespace godot {

inline void ensure_web_bridge_script_injected() {
    EM_ASM({
        if (!window.gazeBridge && !document.querySelector('script[data-gaze-bridge="1"]')) {
            const s = document.createElement("script");
            s.src = "web/gaze_bridge.js";
            s.dataset.gazeBridge = "1";
            document.head.appendChild(s);
        }
    });
}

} // namespace godot

/**
 * @file camera_permission.hpp
 * @brief Pure C++ Camera Permission State Machine & Platform Error Classification (Layer 0)
 *
 * Centralizes camera authorization state transitions, callback deduplication,
 * and platform error-to-permission mappings across Apple, Android, Windows, Linux, and Web.
 */
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <functional>
#include <utility>

namespace Gaze {

enum class CameraPermissionStatus : int {
    UNKNOWN = 0,
    PROMPTING = 1,
    GRANTED = 2,
    DENIED = 3,
    RESTRICTED = 4,
    TIMED_OUT = 5
};

enum class AppleAuthStatus : int {
    NOT_DETERMINED = 0,
    RESTRICTED = 1,
    DENIED = 2,
    AUTHORIZED = 3
};

enum class ApplePromptOutcome : int {
    GRANTED = 0,
    REJECTED = 1,
    TIMED_OUT = 2
};

// Fixed platform ABI constants (verified by static_assert in each platform unit).
constexpr int32_t ANDROID_ACAMERA_OK = 0;
constexpr int32_t ANDROID_ACAMERA_ERROR_CAMERA_DISABLED = -10006;
constexpr int32_t ANDROID_ACAMERA_ERROR_PERMISSION_DENIED = -10009;
constexpr int32_t WINDOWS_E_ACCESSDENIED = static_cast<int32_t>(0x80070005u);

class CameraPermissionStateMachine {
public:
    using Callback = std::function<void(CameraPermissionStatus, CameraPermissionStatus)>;

private:
    CameraPermissionStatus status = CameraPermissionStatus::UNKNOWN;
    Callback on_change;

public:
    CameraPermissionStateMachine() = default;

    CameraPermissionStatus get_status() const {
        return status;
    }

    void set_on_change(Callback cb) {
        on_change = std::move(cb);
    }

    bool set_status(CameraPermissionStatus next) {
        if (next == status) {
            return false;
        }
        const CameraPermissionStatus prev = status;
        status = next;
        if (on_change) {
            on_change(prev, next);
        }
        return true;
    }

    bool reset() {
        return set_status(CameraPermissionStatus::UNKNOWN);
    }

    bool begin_prompt() {
        if (status == CameraPermissionStatus::PROMPTING) {
            return false;
        }
        return set_status(CameraPermissionStatus::PROMPTING);
    }

    bool on_granted() {
        return set_status(CameraPermissionStatus::GRANTED);
    }

    bool on_denied() {
        return set_status(CameraPermissionStatus::DENIED);
    }

    bool on_restricted() {
        return set_status(CameraPermissionStatus::RESTRICTED);
    }

    bool on_timed_out() {
        if (status != CameraPermissionStatus::PROMPTING) {
            return false;
        }
        return set_status(CameraPermissionStatus::TIMED_OUT);
    }

    CameraPermissionStatus evaluate_apple_authorization(
        AppleAuthStatus os_status,
        const std::function<ApplePromptOutcome()> &request_prompt
    ) {
        switch (os_status) {
            case AppleAuthStatus::AUTHORIZED:
                on_granted();
                return status;
            case AppleAuthStatus::DENIED:
                on_denied();
                return status;
            case AppleAuthStatus::RESTRICTED:
                on_restricted();
                return status;
            case AppleAuthStatus::NOT_DETERMINED:
                break;
        }

        if (!request_prompt) {
            on_denied();
            return status;
        }

        begin_prompt();
        const ApplePromptOutcome outcome = request_prompt();
        switch (outcome) {
            case ApplePromptOutcome::GRANTED:
                on_granted();
                break;
            case ApplePromptOutcome::TIMED_OUT:
                on_timed_out();
                break;
            case ApplePromptOutcome::REJECTED:
            default:
                on_denied();
                break;
        }
        return status;
    }

    bool apply_android_open_status(int32_t acamera_status) {
        if (acamera_status == ANDROID_ACAMERA_OK) {
            on_granted();
            return true;
        }
        if (acamera_status == ANDROID_ACAMERA_ERROR_PERMISSION_DENIED) {
            on_denied();
            return true;
        }
        if (acamera_status == ANDROID_ACAMERA_ERROR_CAMERA_DISABLED) {
            on_restricted();
            return true;
        }
        return false;
    }

    bool apply_windows_hresult(int32_t hr) {
        if (hr == 0) {
            on_granted();
            return true;
        }
        if (hr == WINDOWS_E_ACCESSDENIED) {
            on_denied();
            return true;
        }
        return false;
    }

    bool apply_linux_errno(int err_no) {
        if (err_no == 0) {
            on_granted();
            return true;
        }
        if (err_no == EACCES || err_no == EPERM) {
            on_denied();
            return true;
        }
        return false;
    }

    bool on_web_permission_result(bool granted, const char *error_name = nullptr) {
        if (granted) {
            return on_granted();
        }

        const bool is_permission_error =
            (error_name == nullptr || error_name[0] == '\0') ||
            std::strcmp(error_name, "NotAllowedError") == 0 ||
            std::strcmp(error_name, "PermissionDeniedError") == 0 ||
            std::strcmp(error_name, "SecurityError") == 0;

        if (is_permission_error) {
            return on_denied();
        }

        if (status == CameraPermissionStatus::PROMPTING) {
            return reset();
        }
        return false;
    }

    static const char *status_name(CameraPermissionStatus s) {
        switch (s) {
            case CameraPermissionStatus::UNKNOWN:
                return "unknown";
            case CameraPermissionStatus::PROMPTING:
                return "prompting";
            case CameraPermissionStatus::GRANTED:
                return "granted";
            case CameraPermissionStatus::DENIED:
                return "denied";
            case CameraPermissionStatus::RESTRICTED:
                return "restricted";
            case CameraPermissionStatus::TIMED_OUT:
                return "timed_out";
            default:
                return "unknown";
        }
    }
};

} // namespace Gaze

#include "doctest.h"
#include "../src/core/camera_permission.hpp"
#include "../src/core/camera_interface.hpp"

#include <cerrno>
#include <string>
#include <utility>
#include <vector>

using namespace Gaze;

namespace {

using Transition = std::pair<CameraPermissionStatus, CameraPermissionStatus>;

class TestCamera : public CameraInterface {
public:
    bool initialize() override { return true; }
    bool grab_frame_lease(RawFrameLease &out_lease) override {
        out_lease.reset();
        return false;
    }
    void release() override {}

    void trigger_granted() { permission_sm.on_granted(); }
    void trigger_denied() { permission_sm.on_denied(); }
};

} // namespace

TEST_CASE("CameraPermissionStateMachine: Core Transitions, Deduplication, and Status Names") {
    CameraPermissionStateMachine sm;
    std::vector<Transition> log;
    sm.set_on_change([&](CameraPermissionStatus prev, CameraPermissionStatus next) {
        log.emplace_back(prev, next);
    });

    CHECK(sm.get_status() == CameraPermissionStatus::UNKNOWN);

    // Status names
    CHECK(std::string(CameraPermissionStateMachine::status_name(CameraPermissionStatus::UNKNOWN)) == "unknown");
    CHECK(std::string(CameraPermissionStateMachine::status_name(CameraPermissionStatus::PROMPTING)) == "prompting");
    CHECK(std::string(CameraPermissionStateMachine::status_name(CameraPermissionStatus::GRANTED)) == "granted");
    CHECK(std::string(CameraPermissionStateMachine::status_name(CameraPermissionStatus::DENIED)) == "denied");
    CHECK(std::string(CameraPermissionStateMachine::status_name(CameraPermissionStatus::RESTRICTED)) == "restricted");
    CHECK(std::string(CameraPermissionStateMachine::status_name(CameraPermissionStatus::TIMED_OUT)) == "timed_out");

    // on_timed_out only transitions from PROMPTING
    CHECK_FALSE(sm.on_timed_out());
    CHECK(sm.get_status() == CameraPermissionStatus::UNKNOWN);
    CHECK(log.empty());

    // begin_prompt transitions once and deduplicates repeats
    CHECK(sm.begin_prompt());
    CHECK(sm.get_status() == CameraPermissionStatus::PROMPTING);
    CHECK_FALSE(sm.begin_prompt());
    REQUIRE(log.size() == 1);
    CHECK(log[0] == Transition{CameraPermissionStatus::UNKNOWN, CameraPermissionStatus::PROMPTING});

    // on_timed_out transitions from PROMPTING
    CHECK(sm.on_timed_out());
    CHECK(sm.get_status() == CameraPermissionStatus::TIMED_OUT);
    CHECK_FALSE(sm.on_timed_out());
    REQUIRE(log.size() == 2);
    CHECK(log[1] == Transition{CameraPermissionStatus::PROMPTING, CameraPermissionStatus::TIMED_OUT});

    // on_granted deduplicates repeats and ignores on_timed_out
    CHECK(sm.on_granted());
    CHECK_FALSE(sm.on_granted());
    CHECK_FALSE(sm.on_timed_out());
    CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);

    // on_denied and on_restricted deduplicate repeats and ignore on_timed_out
    CHECK(sm.on_denied());
    CHECK_FALSE(sm.on_denied());
    CHECK_FALSE(sm.on_timed_out());
    CHECK(sm.get_status() == CameraPermissionStatus::DENIED);

    CHECK(sm.on_restricted());
    CHECK_FALSE(sm.on_restricted());
    CHECK_FALSE(sm.on_timed_out());
    CHECK(sm.get_status() == CameraPermissionStatus::RESTRICTED);

    // reset returns to UNKNOWN and deduplicates
    CHECK(sm.reset());
    CHECK(sm.get_status() == CameraPermissionStatus::UNKNOWN);
    CHECK_FALSE(sm.reset());

    REQUIRE(log.size() == 6);
    CHECK(log[2] == Transition{CameraPermissionStatus::TIMED_OUT, CameraPermissionStatus::GRANTED});
    CHECK(log[3] == Transition{CameraPermissionStatus::GRANTED, CameraPermissionStatus::DENIED});
    CHECK(log[4] == Transition{CameraPermissionStatus::DENIED, CameraPermissionStatus::RESTRICTED});
    CHECK(log[5] == Transition{CameraPermissionStatus::RESTRICTED, CameraPermissionStatus::UNKNOWN});
}

TEST_CASE("CameraPermissionStateMachine: Apple Authorization Flow") {
    // 1. Authorized -> GRANTED without prompting
    {
        CameraPermissionStateMachine sm;
        int prompts = 0;
        auto res = sm.evaluate_apple_authorization(AppleAuthStatus::AUTHORIZED, [&]() {
            prompts++;
            return ApplePromptOutcome::REJECTED;
        });
        CHECK(res == CameraPermissionStatus::GRANTED);
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);
        CHECK(prompts == 0);
    }

    // 2. Denied -> DENIED without prompting
    {
        CameraPermissionStateMachine sm;
        int prompts = 0;
        auto res = sm.evaluate_apple_authorization(AppleAuthStatus::DENIED, [&]() {
            prompts++;
            return ApplePromptOutcome::GRANTED;
        });
        CHECK(res == CameraPermissionStatus::DENIED);
        CHECK(sm.get_status() == CameraPermissionStatus::DENIED);
        CHECK(prompts == 0);
    }

    // 3. Restricted -> RESTRICTED without prompting
    {
        CameraPermissionStateMachine sm;
        int prompts = 0;
        auto res = sm.evaluate_apple_authorization(AppleAuthStatus::RESTRICTED, [&]() {
            prompts++;
            return ApplePromptOutcome::GRANTED;
        });
        CHECK(res == CameraPermissionStatus::RESTRICTED);
        CHECK(sm.get_status() == CameraPermissionStatus::RESTRICTED);
        CHECK(prompts == 0);
    }

    // 4. NotDetermined + GRANTED
    {
        CameraPermissionStateMachine sm;
        std::vector<Transition> log;
        sm.set_on_change([&](CameraPermissionStatus p, CameraPermissionStatus n) { log.emplace_back(p, n); });
        int prompts = 0;
        auto res = sm.evaluate_apple_authorization(AppleAuthStatus::NOT_DETERMINED, [&]() {
            prompts++;
            return ApplePromptOutcome::GRANTED;
        });
        CHECK(res == CameraPermissionStatus::GRANTED);
        CHECK(prompts == 1);
        REQUIRE(log.size() == 2);
        CHECK(log[0] == Transition{CameraPermissionStatus::UNKNOWN, CameraPermissionStatus::PROMPTING});
        CHECK(log[1] == Transition{CameraPermissionStatus::PROMPTING, CameraPermissionStatus::GRANTED});
    }

    // 5. NotDetermined + REJECTED
    {
        CameraPermissionStateMachine sm;
        std::vector<Transition> log;
        sm.set_on_change([&](CameraPermissionStatus p, CameraPermissionStatus n) { log.emplace_back(p, n); });
        auto res = sm.evaluate_apple_authorization(AppleAuthStatus::NOT_DETERMINED, []() {
            return ApplePromptOutcome::REJECTED;
        });
        CHECK(res == CameraPermissionStatus::DENIED);
        REQUIRE(log.size() == 2);
        CHECK(log[0] == Transition{CameraPermissionStatus::UNKNOWN, CameraPermissionStatus::PROMPTING});
        CHECK(log[1] == Transition{CameraPermissionStatus::PROMPTING, CameraPermissionStatus::DENIED});
    }

    // 6. NotDetermined + TIMED_OUT, followed by retry -> GRANTED
    {
        CameraPermissionStateMachine sm;
        std::vector<Transition> log;
        sm.set_on_change([&](CameraPermissionStatus p, CameraPermissionStatus n) { log.emplace_back(p, n); });
        auto res1 = sm.evaluate_apple_authorization(AppleAuthStatus::NOT_DETERMINED, []() {
            return ApplePromptOutcome::TIMED_OUT;
        });
        CHECK(res1 == CameraPermissionStatus::TIMED_OUT);
        REQUIRE(log.size() == 2);
        CHECK(log[0] == Transition{CameraPermissionStatus::UNKNOWN, CameraPermissionStatus::PROMPTING});
        CHECK(log[1] == Transition{CameraPermissionStatus::PROMPTING, CameraPermissionStatus::TIMED_OUT});

        auto res2 = sm.evaluate_apple_authorization(AppleAuthStatus::NOT_DETERMINED, []() {
            return ApplePromptOutcome::GRANTED;
        });
        CHECK(res2 == CameraPermissionStatus::GRANTED);
        REQUIRE(log.size() == 4);
        CHECK(log[2] == Transition{CameraPermissionStatus::TIMED_OUT, CameraPermissionStatus::PROMPTING});
        CHECK(log[3] == Transition{CameraPermissionStatus::PROMPTING, CameraPermissionStatus::GRANTED});
    }

    // 7. NotDetermined + null prompt callback fails fast to DENIED
    {
        CameraPermissionStateMachine sm;
        auto res = sm.evaluate_apple_authorization(AppleAuthStatus::NOT_DETERMINED, {});
        CHECK(res == CameraPermissionStatus::DENIED);
        CHECK(sm.get_status() == CameraPermissionStatus::DENIED);
    }
}

TEST_CASE("CameraPermissionStateMachine: Android, Windows, and Linux Error Classification") {
    // Android NDK
    {
        CameraPermissionStateMachine sm;
        CHECK(sm.apply_android_open_status(ANDROID_ACAMERA_OK));
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);

        // Non-permission errors must not overwrite prior status
        CHECK_FALSE(sm.apply_android_open_status(-10002));
        CHECK_FALSE(sm.apply_android_open_status(-10004));
        CHECK_FALSE(sm.apply_android_open_status(-10007));
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);

        CHECK(sm.apply_android_open_status(ANDROID_ACAMERA_ERROR_PERMISSION_DENIED));
        CHECK(sm.get_status() == CameraPermissionStatus::DENIED);

        CHECK(sm.apply_android_open_status(ANDROID_ACAMERA_ERROR_CAMERA_DISABLED));
        CHECK(sm.get_status() == CameraPermissionStatus::RESTRICTED);
    }

    // Windows WMF
    {
        CameraPermissionStateMachine sm;
        CHECK(sm.apply_windows_hresult(0));
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);

        CHECK_FALSE(sm.apply_windows_hresult(static_cast<int32_t>(0x80004005u))); // E_FAIL
        CHECK_FALSE(sm.apply_windows_hresult(static_cast<int32_t>(0xC00D3EA2u))); // MF_E_HW_MFT_FAILED_START_STREAMING
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);

        CHECK(sm.apply_windows_hresult(WINDOWS_E_ACCESSDENIED));
        CHECK(sm.get_status() == CameraPermissionStatus::DENIED);
    }

    // Linux V4L2
    {
        CameraPermissionStateMachine sm;
        CHECK(sm.apply_linux_errno(0));
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);

        CHECK_FALSE(sm.apply_linux_errno(EBUSY));
        CHECK_FALSE(sm.apply_linux_errno(ENOENT));
        CHECK_FALSE(sm.apply_linux_errno(ENODEV));
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);

        CHECK(sm.apply_linux_errno(EACCES));
        CHECK(sm.get_status() == CameraPermissionStatus::DENIED);

        sm.reset();
        CHECK(sm.apply_linux_errno(EPERM));
        CHECK(sm.get_status() == CameraPermissionStatus::DENIED);
    }
}

TEST_CASE("CameraPermissionStateMachine: Web getUserMedia Callback Classification") {
    // 1. Granted
    {
        CameraPermissionStateMachine sm;
        sm.begin_prompt();
        CHECK(sm.on_web_permission_result(true, ""));
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);
    }

    // 2. Permission-denied error names & empty/null -> DENIED
    for (const char *err : {"NotAllowedError", "PermissionDeniedError", "SecurityError", "", static_cast<const char *>(nullptr)}) {
        CameraPermissionStateMachine sm;
        sm.begin_prompt();
        CHECK(sm.on_web_permission_result(false, err));
        CHECK(sm.get_status() == CameraPermissionStatus::DENIED);
    }

    // 3. Hardware/constraint errors from PROMPTING reset back to UNKNOWN (not DENIED, not stuck in PROMPTING)
    for (const char *err : {"NotFoundError", "NotReadableError", "OverconstrainedError"}) {
        CameraPermissionStateMachine sm;
        sm.begin_prompt();
        CHECK(sm.on_web_permission_result(false, err));
        CHECK(sm.get_status() == CameraPermissionStatus::UNKNOWN);
    }

    // 4. Hardware error while already GRANTED leaves status GRANTED
    {
        CameraPermissionStateMachine sm;
        sm.on_granted();
        CHECK_FALSE(sm.on_web_permission_result(false, "NotReadableError"));
        CHECK(sm.get_status() == CameraPermissionStatus::GRANTED);
    }
}

TEST_CASE("CameraInterface: Base Permission Status and Callback Contract") {
    TestCamera cam;
    CHECK(cam.get_permission_status() == CameraPermissionStatus::UNKNOWN);

    std::vector<Transition> log;
    cam.set_permission_callback([&](CameraPermissionStatus p, CameraPermissionStatus n) {
        log.emplace_back(p, n);
    });

    cam.trigger_granted();
    CHECK(cam.get_permission_status() == CameraPermissionStatus::GRANTED);
    cam.trigger_granted();
    cam.trigger_denied();
    CHECK(cam.get_permission_status() == CameraPermissionStatus::DENIED);

    REQUIRE(log.size() == 2);
    CHECK(log[0] == Transition{CameraPermissionStatus::UNKNOWN, CameraPermissionStatus::GRANTED});
    CHECK(log[1] == Transition{CameraPermissionStatus::GRANTED, CameraPermissionStatus::DENIED});
}

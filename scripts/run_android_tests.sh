#!/usr/bin/env bash
# scripts/run_android_tests.sh
# Android E2E Godot test execution script.

set -euo pipefail

SDK_ROOT=""
for cand in \
    "${ANDROID_HOME:-}" \
    "${ANDROID_SDK_ROOT:-}" \
    "$HOME/Library/Android/sdk" \
    "$HOME/Android/Sdk" \
    "/usr/local/lib/android/sdk"; do
    if [[ -n "$cand" && -d "$cand/platform-tools" ]]; then
        SDK_ROOT="$cand"
        export PATH="$SDK_ROOT/platform-tools:$PATH"
        break
    fi
done

find_active_device() {
    adb devices | grep -v "List" | grep "device" | head -n 1 | awk '{print $1}' || true
}

device_id=$(find_active_device)
if [[ -z "$device_id" ]]; then
    echo "Error: No active Android device/emulator found via adb." >&2
    exit 1
fi
echo "Using active Android device: $device_id"

apk_path="project/exports/android/godot-gaze.apk"
if [[ ! -f "$apk_path" ]]; then
    echo "Error: Android debug APK not found at $apk_path. Please run ./scripts/export_android_test.sh first." >&2
    exit 1
fi

echo "Installing APK to emulator..."
adb -s "$device_id" install --no-incremental -r "$apk_path"

echo "Pre-granting camera permission..."
adb -s "$device_id" shell pm grant org.github.browndragon.godotgaze android.permission.CAMERA || true

echo "Clearing logcat..."
adb -s "$device_id" logcat -c

# Launch the Godot app E2E tests
echo "Launching Godot App E2E tests..."
adb -s "$device_id" shell am start -n org.github.browndragon.godotgaze/com.godot.game.GodotAppLauncher --esa cmdline "run-tests"

log_file="build/tests/logs/android_logcat_raw.log"
mkdir -p "$(dirname "$log_file")"
rm -f "$log_file"

# Stream logcat in background
adb -s "$device_id" logcat godot:I AndroidRuntime:E DEBUG:V *:S > "$log_file" &
logcat_pid=$!

# Tail logs to stdout in real-time
tail -f "$log_file" &
tail_pid=$!

cleanup() {
    set +e
    if [[ -n "${tail_pid:-}" ]]; then
        kill "$tail_pid" 2>/dev/null || true
    fi
    if [[ -n "${logcat_pid:-}" ]]; then
        kill "$logcat_pid" 2>/dev/null || true
    fi
    # Uninstall to keep emulator clean
    adb -s "$device_id" shell pm uninstall org.github.browndragon.godotgaze >/dev/null 2>&1 || true
}
trap cleanup EXIT

echo "Monitoring logs for test completion..."
timeout=180
elapsed=0
test_passed=0
test_completed=0

while [[ $elapsed -lt $timeout ]]; do
    if [[ -f "$log_file" ]]; then
        if grep -q "ALL Headless Integration & E2E tests have passed successfully\!" "$log_file" || \
           grep -q "ALL Windowed GPU integration tests have passed successfully\!" "$log_file" || \
           grep -q "ALL Headless Integration & E2E tests have passed successfully" "$log_file"; then
            test_passed=1
            test_completed=1
            break
        elif grep -q "FAIL:" "$log_file" || grep -q "FATAL:" "$log_file" || grep -q "GazeDisplayServerAndroid_RuntimeMissing" "$log_file"; then
            test_passed=0
            test_completed=1
            break
        fi
    fi
    sleep 1
    elapsed=$((elapsed + 1))
done

# Mirror captured logs to stdout
if [[ -f "$log_file" ]]; then
    echo "=== ANDROID LOGS ==="
    cat "$log_file"
    if [[ $test_passed -eq 1 ]] && grep -q "GazeDisplayServerAndroid_RuntimeMissing" "$log_file"; then
        echo "Error: GazeDisplayServerAndroid_RuntimeMissing detected in logcat!" >&2
        test_passed=0
    fi
    if [[ $test_passed -eq 1 ]] && ! grep -q "\[DisplayRuntime\]" "$log_file"; then
        echo "Error: [DisplayRuntime] metrics verification line missing from Android logcat!" >&2
        test_passed=0
    fi
fi

if [[ $test_passed -eq 1 ]]; then
    echo "==== Android automated E2E tests PASSED ===="
    exit 0
else
    if [[ $test_completed -eq 0 ]]; then
        echo "Error: Timeout reached waiting for Android tests to complete." >&2
    else
        echo "Error: Android automated E2E tests FAILED." >&2
    fi
    exit 1
fi

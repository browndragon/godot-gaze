#!/usr/bin/env bash
# scripts/run_android_tests_managed.sh
# Automated Android test script with managed emulator lifecycle.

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
        export PATH="$SDK_ROOT/cmdline-tools/latest/bin:$SDK_ROOT/emulator:$SDK_ROOT/platform-tools:$PATH"
        break
    fi
done

AVD_NAME="${AVD_NAME:-Medium_Phone_API_36}"

# Ensure requested AVD exists if no device is already booted
active_device=$(adb devices | grep -v "List" | grep "device" | head -n 1 | awk '{print $1}' || true)
if [[ -z "$active_device" ]] && command -v avdmanager >/dev/null 2>&1; then
    if ! avdmanager list avd 2>/dev/null | grep -q "Name: $AVD_NAME"; then
        SYS_IMG=""
        for candidate in \
            "system-images;android-36;google_apis;arm64-v8a" \
            "system-images;android-34;google_apis;arm64-v8a" \
            "system-images;android-31;google_apis;arm64-v8a"; do
            candidate_dir="${SDK_ROOT:-$HOME/Library/Android/sdk}/$(echo "$candidate" | tr ';' '/')"
            if [[ -d "$candidate_dir" ]]; then
                SYS_IMG="$candidate"
                break
            fi
        done
        if [[ -z "$SYS_IMG" ]]; then
            echo "Error: AVD '$AVD_NAME' missing and no arm64-v8a system image found." >&2
            exit 1
        fi
        echo "Creating missing AVD '$AVD_NAME' using $SYS_IMG..."
        echo "no" | avdmanager create avd -n "$AVD_NAME" -k "$SYS_IMG" --device "medium_phone" --force
    fi
fi

# Find active device (re-check)
active_device=$(adb devices | grep -v "List" | grep "device" | head -n 1 | awk '{print $1}' || true)

emulator_pid=""
if [[ -z "$active_device" ]]; then
    emulator_flags="-no-audio -gpu host"
    if [[ "${HEADLESS:-}" == "true" ]]; then
        echo "Running emulator in HEADLESS mode..."
        emulator_flags="$emulator_flags -no-window"
    fi
    echo "No running emulator found. Launching AVD: $AVD_NAME in the background..."
    emulator -avd "$AVD_NAME" $emulator_flags &
    emulator_pid=$!
    
    echo "Waiting for device to connect via adb..."
    adb wait-for-device
    
    echo "Waiting for Android system boot..."
    while [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" != "1" ]; do
        sleep 1
    done
    echo "Emulator booted and online."
else
    echo "Using existing active device/emulator: $active_device"
fi

cleanup() {
    set +e
    if [[ -n "$emulator_pid" ]]; then
        echo "Shutting down managed emulator (PID: $emulator_pid)..."
        adb emu kill || kill "$emulator_pid" || true
        # Wait for the process to exit
        wait "$emulator_pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT

echo "Executing Android E2E tests..."
./scripts/run_android_tests.sh

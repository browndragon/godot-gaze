#!/usr/bin/env bash
# scripts/export_ios_test.sh
# Stages JPEG fixtures, exports the iOS Xcode project using the local Godot 4.8.rc1 template,
# builds for iphonesimulator arm64, installs and runs on an idempotently booted iOS Simulator,
# and verifies [DisplayRuntime] UIWindowScene metrics + E2E test completion.
#
# NOTE (Godot 4.8.rc1 upstream limitation):
# Step 2 (--export-debug "iOS") succeeds cleanly, producing godot-gaze.xcodeproj with
# libgaze.ios.template_debug.xcframework and onnxruntime.xcframework.
# Step 3 (xcodebuild -sdk iphonesimulator) is currently blocked upstream because Godot
# 4.8.rc1's ios.zip template ships an x86_64-only libgodot.a alongside an arm64-only
# AccessKit.xcframework inside the simulator slice. Once an upstream Godot template ships
# matching simulator slices, running this script end-to-end completes Steps 3-5 as written.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

IOS_SIM_DEVICE_PREFIX="${IOS_SIM_DEVICE_PREFIX:-iPhone}"
HOST_ARCH="$(uname -m)"

find_active_device() {
    xcrun simctl list devices available | grep "(Booted)" | head -n 1 | sed -E 's/.* \(([0-9A-Fa-f-]+)\) \(Booted\).*/\1/' || true
}

find_available_simulator() {
    xcrun simctl list devices available | awk -v prefix="$IOS_SIM_DEVICE_PREFIX" '
        /^[[:space:]]*-- iOS/ { in_ios = 1; next }
        /^[[:space:]]*-- / { in_ios = 0; next }
        in_ios && index($0, prefix) > 0 && /\(([0-9A-Fa-f-]+)\)/ {
            if (match($0, /\(([0-9A-Fa-f-]+)\)/)) {
                print substr($0, RSTART + 1, RLENGTH - 2)
                exit
            }
        }
    '
}

echo "=== 1. Staging JPEG test fixtures into project/test_resources/ ==="
mkdir -p project/test_resources
find project/test_resources -mindepth 1 -delete
for f in "$REPO_ROOT"/tests/resources/*.jpg; do
    cp "$f" "$REPO_ROOT/project/test_resources/$(basename "$f")"
done

echo "=== 2. Exporting Godot iOS Xcode project ==="
mkdir -p project/exports/ios
rm -rf project/exports/ios/godot-gaze.xcodeproj project/exports/ios/godot-gaze
./scripts/godot.sh --headless --notest --timeout 180 --path "$REPO_ROOT/project" --export-debug "iOS"

if [[ ! -d "project/exports/ios/godot-gaze.xcodeproj" ]]; then
    echo "Error: Exported Xcode project not found at project/exports/ios/godot-gaze.xcodeproj" >&2
    exit 1
fi

SCHEME_NAME=$(xcodebuild -list -project project/exports/ios/godot-gaze.xcodeproj | awk '/Schemes:/{getline; gsub(/^[ \t]+|[ \t]+$/, "", $0); print; exit}')
if [[ -z "$SCHEME_NAME" ]]; then
    SCHEME_NAME="godot-gaze"
fi
echo "Using Xcode scheme: $SCHEME_NAME"

echo "=== 3. Building iOS Simulator app ($HOST_ARCH) via xcodebuild ==="
DERIVED_DATA="$REPO_ROOT/build/ios_sim"
rm -rf "$DERIVED_DATA"
xcodebuild \
    -project "$REPO_ROOT/project/exports/ios/godot-gaze.xcodeproj" \
    -scheme "$SCHEME_NAME" \
    -sdk iphonesimulator \
    -arch "$HOST_ARCH" \
    -configuration Debug \
    -derivedDataPath "$DERIVED_DATA" \
    CODE_SIGNING_ALLOWED=NO \
    ONLY_ACTIVE_ARCH=YES \
    build

APP_PATH=$(find "$DERIVED_DATA/Build/Products/Debug-iphonesimulator" -maxdepth 2 -name "*.app" | head -n 1)
if [[ -z "$APP_PATH" || ! -d "$APP_PATH" ]]; then
    echo "Error: Built .app bundle not found in $DERIVED_DATA/Build/Products/Debug-iphonesimulator" >&2
    exit 1
fi
echo "Built simulator app: $APP_PATH"

echo "=== 4. Booting / attaching iOS Simulator ==="
device_id="$(find_active_device)"
booted_by_script=0
if [[ -z "$device_id" ]]; then
    device_id="$(find_available_simulator)"
    if [[ -z "$device_id" ]]; then
        echo "Error: No available iOS Simulator matching '$IOS_SIM_DEVICE_PREFIX' found." >&2
        exit 1
    fi
    echo "Booting iOS Simulator $device_id..."
    xcrun simctl boot "$device_id" || true
    xcrun simctl bootstatus "$device_id" -b
    booted_by_script=1
else
    echo "Using already-booted iOS Simulator: $device_id"
fi

cleanup() {
    set +e
    if [[ -n "${device_id:-}" ]]; then
        xcrun simctl terminate "$device_id" org.github.browndragon.godotgaze >/dev/null 2>&1 || true
        xcrun simctl uninstall "$device_id" org.github.browndragon.godotgaze >/dev/null 2>&1 || true
    fi
    if [[ "$booted_by_script" -eq 1 && -n "${device_id:-}" ]]; then
        echo "Shutting down managed iOS Simulator: $device_id..."
        xcrun simctl shutdown "$device_id" >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT

echo "=== 5. Installing and running Godot iOS Simulator E2E test app ==="
xcrun simctl uninstall "$device_id" org.github.browndragon.godotgaze >/dev/null 2>&1 || true
xcrun simctl install "$device_id" "$APP_PATH"

mkdir -p "$REPO_ROOT/build/tests/logs"
LOG_FILE="$REPO_ROOT/build/tests/logs/ios_godot_sim_run.log"
rm -f "$LOG_FILE"

set +e
xcrun simctl launch --console-pty "$device_id" org.github.browndragon.godotgaze --mock-camera > "$LOG_FILE" 2>&1 &
LAUNCH_PID=$!
set -e

timeout=180
elapsed=0
passed=0
failed=0
while [[ $elapsed -lt $timeout ]]; do
    if [[ -f "$LOG_FILE" ]]; then
        if grep -qF "ALL Headless Integration & E2E tests have passed successfully!" "$LOG_FILE"; then
            passed=1
            break
        fi
        if grep -qF "FAIL:" "$LOG_FILE" || grep -qF "FATAL:" "$LOG_FILE"; then
            failed=1
            break
        fi
    fi
    if ! kill -0 "$LAUNCH_PID" 2>/dev/null; then
        break
    fi
    sleep 1
    elapsed=$((elapsed + 1))
done

kill "$LAUNCH_PID" >/dev/null 2>&1 || true
wait "$LAUNCH_PID" 2>/dev/null || true

echo "=== iOS SIMULATOR GODOT LOGS ==="
cat "$LOG_FILE"

if [[ $passed -eq 1 && $failed -eq 0 ]]; then
    grep -F "[DisplayRuntime] driver=iOS" "$LOG_FILE"
    grep -F "PASS: Non-headless GazeDisplayServer runtime metrics verified on driver iOS." "$LOG_FILE"
    echo "==== Godot iOS Simulator E2E tests PASSED ===="
    exit 0
fi

echo "==== Godot iOS Simulator E2E tests FAILED ====" >&2
exit 1

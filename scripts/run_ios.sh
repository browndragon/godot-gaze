#!/usr/bin/env bash
# scripts/run_ios.sh
# iOS device/simulator setup, build, deployment, and test runner script.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

IOS_SIM_DEVICE_PREFIX="${IOS_SIM_DEVICE_PREFIX:-iPhone}"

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

export_debug() {
    echo "==== Starting export-debug pipeline for iOS Simulator ===="
    local host_arch
    host_arch=$(uname -m)
    local test_bin="build/tests/test_native.ios.simulator.$host_arch"
    rm -f build/tests/test_native.ios.*

    echo "Building iOS Simulator native test binary via SCons ($test_bin)..."
    scons platform=ios target=template_debug ios_simulator=yes arch="$host_arch" "$test_bin"
    echo "iOS test binary built successfully: $test_bin"
}

run_mobile_tests() {
    local device_id
    local booted_by_script=0
    device_id=$(find_active_device)

    if [[ -z "$device_id" ]]; then
        device_id=$(find_available_simulator)
        if [[ -z "$device_id" ]]; then
            echo "Error: No available iOS Simulator matching prefix '$IOS_SIM_DEVICE_PREFIX' found." >&2
            exit 1
        fi
        echo "No booted simulator found. Booting iOS Simulator $device_id..."
        xcrun simctl boot "$device_id" || true
        xcrun simctl bootstatus "$device_id" -b
        booted_by_script=1
    else
        echo "Using already-booted iOS Simulator: $device_id"
    fi

    cleanup() {
        set +e
        if [[ "$booted_by_script" -eq 1 && -n "${device_id:-}" ]]; then
            echo "Shutting down managed iOS Simulator: $device_id..."
            xcrun simctl shutdown "$device_id" >/dev/null 2>&1 || true
        fi
    }
    trap cleanup EXIT

    local host_arch
    host_arch=$(uname -m)
    local test_bin="$REPO_ROOT/build/tests/test_native.ios.simulator.$host_arch"

    if [[ ! -f "$test_bin" ]]; then
        echo "Error: Native test binary not found: $test_bin" >&2
        exit 1
    fi

    echo "Starting native tests on iOS Simulator: $device_id..."
    mkdir -p "$REPO_ROOT/build/tests/logs"
    local log_file="$REPO_ROOT/build/tests/logs/ios_native_sim_run.log"
    rm -f "$log_file"

    set +e
    SIMCTL_CHILD_GAZE_TEST_CWD="$REPO_ROOT" xcrun simctl spawn "$device_id" "$test_bin" > "$log_file" 2>&1
    local exit_code=$?
    set -e

    cat "$log_file"

    if [[ $exit_code -eq 0 ]] && (grep -q "SUCCESS" "$log_file" || grep -q "all test cases passed" "$log_file"); then
        echo "==== iOS Simulator native tests PASSED ===="
        exit 0
    else
        echo "==== iOS Simulator native tests FAILED (exit code: $exit_code) ===="
        exit 1
    fi
}

# Command dispatching
if [[ "${1:-}" == "--export" ]]; then
    export_debug
elif [[ "${1:-}" == "--run" ]]; then
    run_mobile_tests
elif [[ "${1:-}" == "--all" ]]; then
    export_debug
    run_mobile_tests
else
    echo "Usage: $0 [--export | --run | --all]" >&2
    exit 1
fi

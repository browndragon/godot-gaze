"""Android platform test runner (build, APK export, managed headless AVD, and logcat E2E)."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import os
import subprocess
import sys
import time

from tools.scons import android_toolchain
from tools.testing.common import (
    REPO_ROOT,
    assert_e2e_log,
    export_godot_preset,
    find_binary,
    run_cli_main,
    run_scons_subbuild,
    stage_test_resources,
    stream_process_until_markers,
)


APP_ID = "org.github.browndragon.godotgaze"
LAUNCHER_ACTIVITY = f"{APP_ID}/com.godot.game.GodotAppLauncher"
DEFAULT_AVD_NAME = "Medium_Phone_API_36"
SYSTEM_IMAGE_CANDIDATES = (
    "system-images;android-36;google_apis;arm64-v8a",
    "system-images;android-34;google_apis;arm64-v8a",
    "system-images;android-31;google_apis;arm64-v8a",
)


def _configure_android_env() -> tuple[str, dict[str, str]]:
    sdk_root, _ = android_toolchain.resolve_android_sdk_and_ndk({})
    env = os.environ.copy()
    sdk_bins = [
        os.path.join(sdk_root, "cmdline-tools", "latest", "bin"),
        os.path.join(sdk_root, "emulator"),
        os.path.join(sdk_root, "platform-tools"),
    ]
    existing_path = env.get("PATH", "")
    env["PATH"] = os.pathsep.join([p for p in sdk_bins if os.path.isdir(p)] + ([existing_path] if existing_path else []))
    return sdk_root, env


def _find_active_adb_device(adb_bin: str, env: dict[str, str]) -> str:
    proc = subprocess.run([adb_bin, "devices"], env=env, capture_output=True, text=True, check=True)
    for line in proc.stdout.splitlines():
        line = line.strip()
        if not line or line.startswith("List of devices"):
            continue
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "device":
            return parts[0]
    return ""


def _ensure_avd_exists(avd_name: str, sdk_root: str, env: dict[str, str]) -> None:
    avdmanager = find_binary("avdmanager", extra_dirs=[os.path.join(sdk_root, "cmdline-tools", "latest", "bin")], env=env)
    proc = subprocess.run([avdmanager, "list", "avd"], env=env, capture_output=True, text=True, check=True)
    if f"Name: {avd_name}" in proc.stdout:
        return

    chosen_img = ""
    for candidate in SYSTEM_IMAGE_CANDIDATES:
        if os.path.isdir(os.path.join(sdk_root, *candidate.split(";"))):
            chosen_img = candidate
            break
    if not chosen_img:
        raise RuntimeError(
            f"AVD '{avd_name}' missing and no arm64-v8a system image found in {sdk_root}."
        )

    print(f"[TestRunner] Creating missing AVD '{avd_name}' using {chosen_img}...")
    subprocess.run(
        [avdmanager, "create", "avd", "-n", avd_name, "-k", chosen_img, "--device", "medium_phone", "--force"],
        input="no\n",
        text=True,
        env=env,
        check=True,
    )


@contextmanager
def _managed_android_device(sdk_root: str, env: dict[str, str]):
    adb_bin = find_binary("adb", extra_dirs=[os.path.join(sdk_root, "platform-tools")], env=env)
    device_id = _find_active_adb_device(adb_bin, env)
    emulator_proc: subprocess.Popen[bytes] | None = None

    try:
        if not device_id:
            avd_name = env.get("AVD_NAME", DEFAULT_AVD_NAME)
            _ensure_avd_exists(avd_name, sdk_root, env)

            emulator_bin = find_binary("emulator", extra_dirs=[os.path.join(sdk_root, "emulator")], env=env)
            emu_cmd = [emulator_bin, "-avd", avd_name, "-no-audio", "-gpu", "host"]
            headless_val = env.get("HEADLESS", "true").strip().lower()
            if headless_val != "false":
                print("[TestRunner] Booting Android emulator in headless mode (-no-window)...")
                emu_cmd.append("-no-window")
            else:
                print("[TestRunner] Booting Android emulator with GUI window...")

            emulator_proc = subprocess.Popen(emu_cmd, env=env)
            subprocess.run([adb_bin, "wait-for-device"], env=env, check=True)

            deadline = time.monotonic() + 180.0
            while time.monotonic() < deadline:
                prop = subprocess.run(
                    [adb_bin, "shell", "getprop", "sys.boot_completed"],
                    env=env,
                    capture_output=True,
                    text=True,
                )
                if prop.returncode == 0 and prop.stdout.strip() == "1":
                    break
                time.sleep(1.0)
            else:
                raise TimeoutError("Timed out waiting for Android emulator sys.boot_completed == 1.")

            device_id = _find_active_adb_device(adb_bin, env)
            if not device_id:
                raise RuntimeError("Android emulator booted but no active adb device was reported.")
            print(f"[TestRunner] Android emulator online: {device_id}")
        else:
            print(f"[TestRunner] Using active Android device/emulator: {device_id}")

        yield adb_bin, device_id
    finally:
        if emulator_proc is not None:
            print(f"[TestRunner] Shutting down managed Android emulator (PID: {emulator_proc.pid})...")
            subprocess.run([adb_bin, "emu", "kill"], env=env, check=False)
            try:
                emulator_proc.wait(timeout=15)
            except subprocess.TimeoutExpired:
                emulator_proc.kill()
                emulator_proc.wait()


def run_godot() -> int:
    """Build Android arm64 binary, export debug APK, run E2E on managed AVD, and assert logcat."""
    sdk_root, env = _configure_android_env()
    run_scons_subbuild("android", target="template_debug", arch="arm64")
    stage_test_resources()

    apk_path = REPO_ROOT / "project" / "exports" / "android" / "godot-gaze.apk"
    if apk_path.exists():
        apk_path.unlink()
    export_godot_preset("Android", apk_path)

    log_file = REPO_ROOT / "build" / "tests" / "logs" / "android_logcat_raw.log"
    log_file.parent.mkdir(parents=True, exist_ok=True)
    if log_file.exists():
        log_file.unlink()

    with _managed_android_device(sdk_root, env) as (adb_bin, device_id):
        logcat_proc: subprocess.Popen[bytes] | None = None
        try:
            print(f"[TestRunner] Installing APK onto {device_id}...")
            subprocess.run([adb_bin, "-s", device_id, "install", "--no-incremental", "-r", str(apk_path)], env=env, check=True)
            subprocess.run(
                [adb_bin, "-s", device_id, "shell", "pm", "grant", APP_ID, "android.permission.CAMERA"],
                env=env,
                check=False,
            )
            subprocess.run([adb_bin, "-s", device_id, "logcat", "-c"], env=env, check=True)

            print("[TestRunner] Launching Godot App E2E tests...")
            subprocess.run(
                [adb_bin, "-s", device_id, "shell", "am", "start", "-n", LAUNCHER_ACTIVITY, "--esa", "cmdline", "run-tests"],
                env=env,
                check=True,
            )

            logcat_proc = subprocess.Popen(
                [adb_bin, "-s", device_id, "logcat", "godot:I", "AndroidRuntime:E", "DEBUG:V", "*:S"],
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )
            log_text = stream_process_until_markers(
                logcat_proc,
                log_file,
                stop_markers=(
                    "ALL Headless Integration & E2E tests have passed successfully!",
                    "ALL Windowed GPU integration tests have passed successfully!",
                    "FAIL:",
                    "FATAL:",
                    "GazeDisplayServerAndroid_RuntimeMissing",
                ),
                timeout_sec=180.0,
                require_marker=True,
            )
        finally:
            if logcat_proc is not None:
                logcat_proc.terminate()
                try:
                    logcat_proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    logcat_proc.kill()
                    logcat_proc.wait()
            subprocess.run(
                [adb_bin, "-s", device_id, "shell", "pm", "uninstall", APP_ID],
                env=env,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )

    assert_e2e_log(
        log_text,
        expected_driver="Android",
        require_display_runtime=True,
        forbidden_markers=("GazeDisplayServerAndroid_RuntimeMissing",),
    )
    print("[TestRunner] Android automated E2E tests PASSED.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run godot-gaze Android tests.")
    parser.add_argument("suite", choices=("godot",), help="Android test suite to execute.")
    parser.parse_args(argv)
    return run_cli_main(run_godot, "android/godot")


if __name__ == "__main__":
    sys.exit(main())

"""iOS Simulator test runner (native doctest, Xcode project export, and E2E app run)."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys

from tools.testing.common import (
    REPO_ROOT,
    assert_doctest_log,
    assert_e2e_log,
    export_godot_preset,
    run_cli_main,
    run_scons_subbuild,
    stage_test_resources,
    stream_process_until_markers,
)


BUNDLE_ID = "org.github.browndragon.godotgaze"
_UUID_RE = re.compile(r"\(([0-9A-Fa-f-]+)\)")


def _require_macos() -> None:
    if sys.platform != "darwin":
        raise RuntimeError("iOS Simulator tests require macOS with Xcode.")


def _find_active_simulator() -> str:
    proc = subprocess.run(["xcrun", "simctl", "list", "devices", "available"], capture_output=True, text=True, check=True)
    for line in proc.stdout.splitlines():
        if "(Booted)" in line:
            match = _UUID_RE.search(line)
            if match:
                return match.group(1)
    return ""


def _find_available_simulator(prefix: str) -> str:
    proc = subprocess.run(["xcrun", "simctl", "list", "devices", "available"], capture_output=True, text=True, check=True)
    in_ios = False
    for line in proc.stdout.splitlines():
        stripped = line.strip()
        if stripped.startswith("-- iOS"):
            in_ios = True
            continue
        if stripped.startswith("-- "):
            in_ios = False
            continue
        if in_ios and prefix in line:
            match = _UUID_RE.search(line)
            if match:
                return match.group(1)
    return ""


@contextmanager
def managed_simulator(prefix: str | None = None):
    """Attach to a booted iOS Simulator or boot and tear down an available one."""
    _require_macos()
    sim_prefix = prefix or os.environ.get("IOS_SIM_DEVICE_PREFIX", "iPhone")
    device_id = _find_active_simulator()
    booted_by_runner = False

    if not device_id:
        device_id = _find_available_simulator(sim_prefix)
        if not device_id:
            raise RuntimeError(f"No available iOS Simulator matching prefix '{sim_prefix}' found.")
        print(f"[TestRunner] Booting iOS Simulator {device_id}...")
        subprocess.run(["xcrun", "simctl", "boot", device_id], check=False)
        subprocess.run(["xcrun", "simctl", "bootstatus", device_id, "-b"], check=True)
        booted_by_runner = True
    else:
        print(f"[TestRunner] Using already-booted iOS Simulator: {device_id}")

    try:
        yield device_id
    finally:
        if booted_by_runner:
            print(f"[TestRunner] Shutting down managed iOS Simulator: {device_id}...")
            subprocess.run(["xcrun", "simctl", "shutdown", device_id], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)


def run_native() -> int:
    """Build and run native C++ doctests inside the iOS Simulator."""
    _require_macos()
    host_arch = platform.machine()
    test_bin_rel = f"build/tests/test_native.ios.simulator.{host_arch}"
    test_bin = REPO_ROOT / test_bin_rel
    for stale in (REPO_ROOT / "build" / "tests").glob("test_native.ios.*"):
        stale.unlink()

    run_scons_subbuild("ios", target="template_debug", arch=host_arch, extra_args=["ios_simulator=yes", test_bin_rel])
    if not test_bin.is_file():
        raise FileNotFoundError(f"Expected iOS Simulator native binary missing: {test_bin}")

    log_file = REPO_ROOT / "build" / "tests" / "logs" / "ios_native_sim_run.log"
    log_file.parent.mkdir(parents=True, exist_ok=True)
    if log_file.exists():
        log_file.unlink()

    with managed_simulator() as device_id:
        env = os.environ.copy()
        env["SIMCTL_CHILD_GAZE_TEST_CWD"] = str(REPO_ROOT)
        proc = subprocess.run(
            ["xcrun", "simctl", "spawn", device_id, str(test_bin)],
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        log_file.write_text(proc.stdout, encoding="utf-8")
        sys.stdout.write(proc.stdout)
        sys.stdout.flush()
        if proc.returncode != 0:
            raise subprocess.CalledProcessError(proc.returncode, proc.args)

    assert_doctest_log(proc.stdout)
    print("[TestRunner] iOS Simulator native tests PASSED.")
    return 0


def run_export() -> Path:
    """Build iOS Simulator XCFrameworks, stage fixtures, and export godot-gaze.xcodeproj."""
    _require_macos()
    host_arch = platform.machine()
    run_scons_subbuild("ios", target="template_debug", arch=host_arch, extra_args=["ios_simulator=yes"])
    stage_test_resources()

    ios_export_dir = REPO_ROOT / "project" / "exports" / "ios"
    for target in (ios_export_dir / "godot-gaze.xcodeproj", ios_export_dir / "godot-gaze"):
        if target.exists():
            shutil.rmtree(target)

    xcodeproj = export_godot_preset("iOS", ios_export_dir / "godot-gaze.xcodeproj")
    print(f"[TestRunner] iOS Xcode project exported cleanly: {xcodeproj}")
    return xcodeproj


def _detect_scheme(xcodeproj: Path) -> str:
    proc = subprocess.run(["xcodebuild", "-list", "-project", str(xcodeproj)], capture_output=True, text=True, check=False)
    lines = proc.stdout.splitlines()
    for idx, line in enumerate(lines):
        if "Schemes:" in line and idx + 1 < len(lines):
            scheme = lines[idx + 1].strip()
            if scheme:
                return scheme
    return "godot-gaze"


def run_godot() -> int:
    """Export iOS project, compile iphonesimulator app via xcodebuild, and run E2E on Simulator."""
    xcodeproj = run_export()
    host_arch = platform.machine()
    scheme = _detect_scheme(xcodeproj)
    derived_data = REPO_ROOT / "build" / "ios_sim"
    if derived_data.exists():
        shutil.rmtree(derived_data)

    print(f"[TestRunner] Building iOS Simulator app ({host_arch}, scheme={scheme}) via xcodebuild...")
    build_proc = subprocess.run(
        [
            "xcodebuild",
            "-project",
            str(xcodeproj),
            "-scheme",
            scheme,
            "-sdk",
            "iphonesimulator",
            "-arch",
            host_arch,
            "-configuration",
            "Debug",
            "-derivedDataPath",
            str(derived_data),
            "CODE_SIGNING_ALLOWED=NO",
            "ONLY_ACTIVE_ARCH=YES",
            "build",
        ],
        check=False,
    )
    if build_proc.returncode != 0:
        raise RuntimeError(
            "xcodebuild -sdk iphonesimulator failed (known Godot 4.8.rc1 ios.zip upstream blocker: "
            "x86_64-only libgodot.a vs arm64-only AccessKit.xcframework)."
        )

    products_dir = derived_data / "Build" / "Products" / "Debug-iphonesimulator"
    app_bundles = list(products_dir.glob("*.app"))
    if not app_bundles:
        raise FileNotFoundError(f"Built .app bundle not found in {products_dir}")
    app_path = app_bundles[0]

    log_file = REPO_ROOT / "build" / "tests" / "logs" / "ios_godot_sim_run.log"
    log_file.parent.mkdir(parents=True, exist_ok=True)
    if log_file.exists():
        log_file.unlink()

    with managed_simulator() as device_id:
        launch_proc: subprocess.Popen[bytes] | None = None
        try:
            subprocess.run(["xcrun", "simctl", "uninstall", device_id, BUNDLE_ID], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
            subprocess.run(["xcrun", "simctl", "install", device_id, str(app_path)], check=True)

            launch_proc = subprocess.Popen(
                ["xcrun", "simctl", "launch", "--console-pty", device_id, BUNDLE_ID, "--mock-camera"],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )
            log_text = stream_process_until_markers(
                launch_proc,
                log_file,
                stop_markers=(
                    "ALL Headless Integration & E2E tests have passed successfully!",
                    "FAIL:",
                    "FATAL:",
                ),
                timeout_sec=180.0,
                require_marker=False,
            )
        finally:
            if launch_proc is not None and launch_proc.poll() is None:
                launch_proc.terminate()
                try:
                    launch_proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    launch_proc.kill()
                    launch_proc.wait()
            subprocess.run(["xcrun", "simctl", "terminate", device_id, BUNDLE_ID], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
            subprocess.run(["xcrun", "simctl", "uninstall", device_id, BUNDLE_ID], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)

    assert_e2e_log(log_text, expected_driver="iOS", require_display_runtime=True)
    print("[TestRunner] Godot iOS Simulator E2E tests PASSED.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run godot-gaze iOS Simulator tests.")
    parser.add_argument("suite", choices=("native", "export", "godot"), help="iOS test suite to execute.")
    args = parser.parse_args(argv)
    handlers = {
        "native": lambda: run_native(),
        "export": lambda: (run_export(), 0)[1],
        "godot": lambda: run_godot(),
    }
    return run_cli_main(handlers[args.suite], f"ios/{args.suite}")


if __name__ == "__main__":
    sys.exit(main())

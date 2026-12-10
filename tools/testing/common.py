"""Shared helpers for staging fixtures, exporting Godot presets, sub-builds, and E2E log validation."""

from __future__ import annotations

import codecs
import os
from pathlib import Path
import selectors
import shutil
import subprocess
import sys
import time
from typing import Mapping, Sequence


REPO_ROOT = Path(__file__).resolve().parent.parent.parent

_E2E_SUCCESS_MARKERS = (
    "ALL Headless Integration & E2E tests have passed successfully!",
    "ALL Windowed GPU integration tests have passed successfully!",
)
_DOCTEST_SUCCESS_MARKERS = ("all test cases passed", "SUCCESS")


def find_binary(name: str, extra_dirs: Sequence[str | os.PathLike[str]] = (), env: Mapping[str, str] | None = None) -> str:
    """Resolve an executable cleanly across explicit dirs, Homebrew prefixes, and PATH."""
    if os.path.isabs(name):
        if os.path.isfile(name) and os.access(name, os.X_OK):
            return name
        raise FileNotFoundError(f"Executable not found or not executable: {name}")

    search_env = env or os.environ
    home = os.path.expanduser("~")
    candidates = list(extra_dirs) + [
        "/opt/homebrew/bin",
        "/usr/local/bin",
        os.path.join(home, ".pyenv/shims"),
    ]
    for directory in candidates:
        cand = os.path.join(os.fspath(directory), name)
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand

    path_value = search_env.get("PATH", "")
    for directory in path_value.split(os.pathsep):
        if not directory or "shims" in directory:
            continue
        cand = os.path.join(directory, name)
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand

    found = shutil.which(name, path=path_value)
    if found:
        return found
    raise FileNotFoundError(f"Required executable '{name}' not found on PATH.")


def stage_test_resources(repo_root: Path = REPO_ROOT) -> list[Path]:
    """Mirror tests/resources/*.jpg into gitignored project/test_resources/."""
    src_dir = Path(repo_root) / "tests" / "resources"
    dst_dir = Path(repo_root) / "project" / "test_resources"
    if not src_dir.is_dir():
        raise FileNotFoundError(f"Test resources directory not found: {src_dir}")

    jpg_files = sorted(src_dir.glob("*.jpg"))
    if not jpg_files:
        raise FileNotFoundError(f"No *.jpg fixtures found in {src_dir}")

    if dst_dir.exists():
        shutil.rmtree(dst_dir)
    dst_dir.mkdir(parents=True, exist_ok=True)

    staged: list[Path] = []
    for src in jpg_files:
        dst = dst_dir / src.name
        shutil.copy2(src, dst)
        staged.append(dst)
    return staged


def run_scons_subbuild(
    platform: str,
    target: str = "template_debug",
    arch: str | None = None,
    extra_args: Sequence[str] = (),
    repo_root: Path = REPO_ROOT,
) -> None:
    """Invoke SCons for a target platform/variant, raising immediately on failure."""
    scons_bin = find_binary("scons")
    cmd = [scons_bin, f"platform={platform}", f"target={target}"]
    if arch:
        cmd.append(f"arch={arch}")
    cmd.extend(extra_args)

    print(f"[TestRunner] Building target: {' '.join(cmd)}")
    subprocess.run(cmd, cwd=str(repo_root), check=True)


def export_godot_preset(
    preset_name: str,
    expected_output: Path,
    export_arg: str | None = None,
    timeout: int = 180,
    repo_root: Path = REPO_ROOT,
) -> Path:
    """Run ./scripts/godot.sh --export-debug for a preset and verify its output exists."""
    repo_root = Path(repo_root)
    expected_output = Path(expected_output)
    expected_output.parent.mkdir(parents=True, exist_ok=True)

    cmd = [
        "bash",
        str(repo_root / "scripts" / "godot.sh"),
        "--headless",
        "--notest",
        "--timeout",
        str(timeout),
        "--path",
        str(repo_root / "project"),
        "--export-debug",
        preset_name,
    ]
    if export_arg:
        cmd.append(export_arg)

    print(f"[TestRunner] Exporting preset '{preset_name}': {' '.join(cmd)}")
    subprocess.run(cmd, cwd=str(repo_root), check=True)

    if not expected_output.exists():
        raise FileNotFoundError(f"Expected Godot export artifact missing after '{preset_name}': {expected_output}")
    return expected_output


def assert_e2e_log(
    log_text: str,
    expected_driver: str | None = None,
    require_display_runtime: bool = True,
    forbidden_markers: Sequence[str] = (),
) -> None:
    """Validate captured E2E log output for success, runtime driver metrics, and zero failures."""
    if "FAIL:" in log_text or "FATAL:" in log_text:
        raise ValueError("E2E log contains FAIL:/FATAL: failure marker.")

    for marker in forbidden_markers:
        if marker in log_text:
            raise ValueError(f"E2E log contains forbidden marker: {marker}")

    if not any(marker in log_text for marker in _E2E_SUCCESS_MARKERS):
        raise ValueError("E2E log missing canonical completion banner.")

    if require_display_runtime:
        if "[DisplayRuntime]" not in log_text:
            raise ValueError("E2E log missing [DisplayRuntime] metrics verification line.")
        if expected_driver:
            driver_token = f"[DisplayRuntime] driver={expected_driver}"
            pass_token = f"PASS: Non-headless GazeDisplayServer runtime metrics verified on driver {expected_driver}."
            if driver_token not in log_text:
                raise ValueError(f"E2E log missing expected driver token: {driver_token}")
            if pass_token not in log_text:
                raise ValueError(f"E2E log missing expected driver PASS line: {pass_token}")


def assert_doctest_log(log_text: str) -> None:
    """Validate captured native doctest output for pass completion."""
    if not any(marker in log_text for marker in _DOCTEST_SUCCESS_MARKERS):
        raise ValueError("Native doctest output missing pass confirmation marker.")


def stream_process_until_markers(
    proc: subprocess.Popen[bytes],
    log_file: Path,
    stop_markers: Sequence[str],
    timeout_sec: float = 180.0,
    require_marker: bool = True,
) -> str:
    """Stream binary stdout from a subprocess to console + log file until a marker or EOF."""
    assert proc.stdout is not None
    fd = proc.stdout.fileno()
    decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")
    selector = selectors.DefaultSelector()
    selector.register(fd, selectors.EVENT_READ)

    captured: list[str] = []
    matched = False
    deadline = time.monotonic() + timeout_sec
    log_file.parent.mkdir(parents=True, exist_ok=True)

    try:
        with open(log_file, "w", encoding="utf-8") as lf:
            while not matched:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError(f"Timed out after {int(timeout_sec)}s waiting for test completion.")
                events = selector.select(timeout=min(remaining, 0.5))
                if not events:
                    if proc.poll() is not None:
                        break
                    continue
                chunk = os.read(fd, 4096)
                if not chunk:
                    break
                text = decoder.decode(chunk, final=False)
                if text:
                    sys.stdout.write(text)
                    sys.stdout.flush()
                    lf.write(text)
                    lf.flush()
                    captured.append(text)
                    joined = "".join(captured)
                    if any(marker in joined for marker in stop_markers):
                        matched = True
                        break
            tail = decoder.decode(b"", final=True)
            if tail:
                sys.stdout.write(tail)
                sys.stdout.flush()
                lf.write(tail)
                lf.flush()
                captured.append(tail)
                if any(marker in "".join(captured) for marker in stop_markers):
                    matched = True
    finally:
        selector.close()

    if require_marker and not matched:
        raise TimeoutError(f"Subprocess exited before emitting completion marker (log: {log_file}).")
    return "".join(captured)


def run_cli_main(handler, description: str) -> int:
    """Dispatch CLI subcommand cleanly with concise error reporting."""
    try:
        return handler()
    except subprocess.CalledProcessError as exc:
        print(f"[TestRunner] {description} failed with exit code {exc.returncode}", file=sys.stderr)
        return exc.returncode or 1
    except Exception as exc:
        print(f"[TestRunner] {description} error: {exc}", file=sys.stderr)
        return 1

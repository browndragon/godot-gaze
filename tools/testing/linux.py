"""Linux test runner (native doctests + Xvfb DisplayServerX11 E2E, via Docker on non-Linux hosts)."""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
import tempfile

from tools.testing.common import (
    REPO_ROOT,
    assert_e2e_log,
    export_godot_preset,
    find_binary,
    run_cli_main,
    run_scons_subbuild,
    stage_test_resources,
)


DOCKERFILE_TEMPLATE = """FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \\
    build-essential \\
    cmake \\
    ninja-build \\
    python3 \\
    python3-pip \\
    python3-flatbuffers \\
    scons \\
    patchelf \\
    pkg-config \\
    xvfb \\
    openbox \\
    x11-utils \\
    libx11-dev \\
    libxrandr-dev \\
    libx11-6 \\
    libxcursor1 \\
    libxinerama1 \\
    libxi6 \\
    libxrandr2 \\
    libxext6 \\
    libxfixes3 \\
    libgl1 \\
    libglx-mesa0 \\
    libegl1 \\
    libfontconfig1 \\
    libasound2t64 \\
    git \\
    ca-certificates \\
    && rm -rf /var/lib/apt/lists/* \\
    && git config --global --add safe.directory '*'
"""


def _resolve_linux_arch() -> str:
    env_arch = os.environ.get("LINUX_TEST_ARCH", "").strip()
    if env_arch:
        return env_arch
    return "arm64" if platform.machine() in ("arm64", "aarch64") else "x86_64"


def _ensure_docker_image(arch: str) -> tuple[str, str]:
    docker_bin = find_binary("docker")
    info_proc = subprocess.run([docker_bin, "info"], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if info_proc.returncode != 0:
        raise RuntimeError(f"Docker/Colima daemon is not reachable: {info_proc.stderr.strip()}")

    image_tag = f"godot-gaze-linux-test:{arch}"
    with tempfile.TemporaryDirectory(prefix="godot_gaze_linux_ctx.") as ctx_dir:
        dockerfile_path = os.path.join(ctx_dir, "Dockerfile")
        with open(dockerfile_path, "w", encoding="utf-8") as fh:
            fh.write(DOCKERFILE_TEMPLATE)
        print(f"[TestRunner] Ensuring Linux test container image {image_tag} is built...")
        subprocess.run(
            [docker_bin, "build", "--platform", f"linux/{arch}", "-t", image_tag, "-f", dockerfile_path, ctx_dir],
            check=True,
        )

    return docker_bin, image_tag


def _run_in_docker(docker_bin: str, image_tag: str, arch: str, script_body: str, capture_output: bool = False) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [
            docker_bin,
            "run",
            "--rm",
            "--platform",
            f"linux/{arch}",
            "-v",
            f"{REPO_ROOT}:/workspace",
            image_tag,
            "bash",
            "-lc",
            script_body,
        ],
        check=True,
        text=True,
        stdout=subprocess.PIPE if capture_output else None,
        stderr=subprocess.STDOUT if capture_output else None,
    )


def run_native() -> int:
    """Build Linux GDExtension and run C++ native doctests (directly on Linux, or via Docker)."""
    arch = _resolve_linux_arch()
    if sys.platform.startswith("linux"):
        run_scons_subbuild("linux", target="template_debug", arch=arch)
        run_scons_subbuild("linux", target="template_debug", arch=arch, extra_args=["tests/native"])
        return 0

    docker_bin, image_tag = _ensure_docker_image(arch)
    build_and_test = f"""
set -euo pipefail
cd /workspace
git config --global --add safe.directory '*' || true
export LD_LIBRARY_PATH="/workspace/project/addons/godot-gaze/bin/linux/{arch}:/workspace/project/addons/godot-gaze/bin:${{LD_LIBRARY_PATH:-}}"
scons platform=linux target=template_debug arch={arch}
scons tests/native platform=linux target=template_debug arch={arch}
"""
    _run_in_docker(docker_bin, image_tag, arch, build_and_test)
    return 0


def run_godot() -> int:
    """Build Linux GDExtension, export LinuxTest, and run under Xvfb (1920x1080 @ 96 DPI)."""
    arch = _resolve_linux_arch()
    log_path = REPO_ROOT / "build" / "tests" / "logs" / f"linux_{arch}_xvfb.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    if log_path.exists():
        log_path.unlink()

    if sys.platform.startswith("linux"):
        run_scons_subbuild("linux", target="template_debug", arch=arch)
        docker_info = None
    else:
        docker_info = _ensure_docker_image(arch)
        docker_bin, image_tag = docker_info
        build_only = f"""
set -euo pipefail
cd /workspace
git config --global --add safe.directory '*' || true
export LD_LIBRARY_PATH="/workspace/project/addons/godot-gaze/bin/linux/{arch}:/workspace/project/addons/godot-gaze/bin:${{LD_LIBRARY_PATH:-}}"
scons platform=linux target=template_debug arch={arch}
"""
        _run_in_docker(docker_bin, image_tag, arch, build_only)

    stage_test_resources()
    export_dir = REPO_ROOT / "project" / "exports" / "linux"
    if export_dir.exists():
        shutil.rmtree(export_dir)
    export_dir.mkdir(parents=True, exist_ok=True)

    exported_bin = export_godot_preset("LinuxTest", export_dir / f"godot-gaze.{arch}")

    if sys.platform.startswith("linux"):
        os.chmod(exported_bin, 0o755)
        xvfb_bin = find_binary("xvfb-run")
        env = os.environ.copy()
        lib_dirs = [
            str(export_dir),
            str(REPO_ROOT / "project" / "addons" / "godot-gaze" / "bin" / "linux" / arch),
            str(REPO_ROOT / "project" / "addons" / "godot-gaze" / "bin"),
        ]
        if env.get("LD_LIBRARY_PATH"):
            lib_dirs.append(env["LD_LIBRARY_PATH"])
        env["LD_LIBRARY_PATH"] = os.pathsep.join(lib_dirs)
        proc = subprocess.run(
            [
                xvfb_bin,
                "-a",
                "-s",
                "-screen 0 1920x1080x24 -dpi 96",
                "bash",
                "-c",
                'openbox & wm_pid=$!; trap "kill $wm_pid 2>/dev/null || true" EXIT; sleep 0.3; "$@"',
                "_",
                str(exported_bin),
                "--rendering-driver",
                "opengl3",
                "--audio-driver",
                "Dummy",
                "--mock-camera",
            ],
            cwd=str(export_dir),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=True,
        )
        log_text = proc.stdout
        log_path.write_text(log_text, encoding="utf-8")
        sys.stdout.write(log_text)
    else:
        assert docker_info is not None
        docker_bin, image_tag = docker_info
        xvfb_cmd = f"""
set -euo pipefail
cd /workspace/project/exports/linux
chmod +x "./godot-gaze.{arch}"
export LD_LIBRARY_PATH="/workspace/project/exports/linux:/workspace/project/addons/godot-gaze/bin/linux/{arch}:/workspace/project/addons/godot-gaze/bin:${{LD_LIBRARY_PATH:-}}"
xvfb-run -a -s "-screen 0 1920x1080x24 -dpi 96" bash -c 'openbox & wm_pid=$!; trap "kill $wm_pid 2>/dev/null || true" EXIT; sleep 0.3; "./godot-gaze.{arch}" --rendering-driver opengl3 --audio-driver Dummy --mock-camera' | tee "/workspace/build/tests/logs/linux_{arch}_xvfb.log"
"""
        _run_in_docker(docker_bin, image_tag, arch, xvfb_cmd)
        log_text = log_path.read_text(encoding="utf-8")

    assert_e2e_log(log_text, expected_driver="X11", require_display_runtime=True)
    print("[TestRunner] Linux Xvfb E2E tests PASSED.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run godot-gaze Linux tests.")
    parser.add_argument("suite", choices=("native", "godot"), help="Linux test suite to execute.")
    args = parser.parse_args(argv)
    handler = run_native if args.suite == "native" else run_godot
    return run_cli_main(handler, f"linux/{args.suite}")


if __name__ == "__main__":
    sys.exit(main())

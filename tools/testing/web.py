"""Web platform test runner (WASM sidecar worker and exported Godot WebTest E2E)."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys

from tools.testing.common import (
    REPO_ROOT,
    export_godot_preset,
    find_binary,
    run_cli_main,
    run_scons_subbuild,
    stage_test_resources,
)


def run_sidecar() -> int:
    """Run Chrome CDP 4-model Web Worker parity tests."""
    node_bin = find_binary("node")
    print("[TestRunner] Running Web Worker sidecar tests...")
    subprocess.run([node_bin, "tools/run_sidecar_gaze_tests.js"], cwd=str(REPO_ROOT), check=True)
    return 0


def run_godot() -> int:
    """Build Web GDExtension + worker, export WebTest, and run headless Chrome E2E."""
    run_scons_subbuild("web", target="template_debug", extra_args=["threads=no"])
    stage_test_resources()

    export_dir = REPO_ROOT / "project" / "exports" / "web"
    if export_dir.exists():
        shutil.rmtree(export_dir)
    export_dir.mkdir(parents=True, exist_ok=True)

    export_godot_preset(
        "WebTest",
        export_dir / "index.html",
        export_arg="exports/web/index.html",
    )

    node_bin = find_binary("node")
    print("[TestRunner] Running Godot Web E2E tests in headless Chrome...")
    subprocess.run([node_bin, "tools/run_web_tests.js"], cwd=str(REPO_ROOT), check=True)
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run godot-gaze Web tests.")
    parser.add_argument("suite", choices=("sidecar", "godot"), help="Web test suite to execute.")
    args = parser.parse_args(argv)
    handler = run_sidecar if args.suite == "sidecar" else run_godot
    return run_cli_main(handler, f"web/{args.suite}")


if __name__ == "__main__":
    sys.exit(main())

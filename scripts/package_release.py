#!/usr/bin/env python3
"""Verify staged godot-gaze addon contents and build per-platform + combined release zips."""

import argparse
import ast
import configparser
from pathlib import Path
import sys
import zipfile


PLATFORMS = ("macos", "windows", "linux", "android", "ios", "web")
CANONICAL_MODEL_FILES = frozenset({
    "face_detection_yunet_2023mar.ort",
    "facial-landmarks-35-adas-0002.ort",
    "gaze-estimation-adas-0002.ort",
    "open_closed_eye.ort",
    "required_operators.config",
})
WEB_RUNTIME_ASSETS = (
    "bin/web/gaze_bridge.js",
    "bin/web/gaze_worker.js",
    "bin/web/gaze_worker_core.mjs",
    "bin/web/gaze_worker_core.wasm",
    "bin/web/ort/ort.wasm.min.mjs",
    "bin/web/ort/ort-wasm-simd-threaded.mjs",
    "bin/web/ort/ort-wasm-simd-threaded.wasm",
)
FORBIDDEN_SUFFIXES = (".lib",)


def _unquote(value: str) -> str:
    raw = value.strip()
    if len(raw) >= 2 and raw[0] == raw[-1] and raw[0] in ('"', "'"):
        return raw[1:-1]
    return raw


def parse_gdextension(gdext_path: Path) -> dict[str, dict[str, str]]:
    """Parse [libraries] and [dependencies] entries from gaze.gdextension."""
    if not gdext_path.is_file():
        raise ValueError(f"gaze.gdextension not found at {gdext_path}")

    parser = configparser.ConfigParser(delimiters=("=",))
    parser.optionxform = str
    parser.read(gdext_path, encoding="utf-8")

    libraries: dict[str, str] = {}
    dependencies: dict[str, str] = {}

    if parser.has_section("libraries"):
        for key, raw_val in parser.items("libraries"):
            res_path = _unquote(raw_val)
            libraries[res_path] = key.split(".", 1)[0]

    if parser.has_section("dependencies"):
        for key, raw_val in parser.items("dependencies"):
            plat = key.split(".", 1)[0]
            dep_dict = ast.literal_eval(raw_val.strip())
            if not isinstance(dep_dict, dict):
                raise ValueError(f"Expected dict for dependency {key}, got {type(dep_dict).__name__}")
            for res_path in dep_dict:
                dependencies[res_path] = plat

    return {"libraries": libraries, "dependencies": dependencies}


def _expected_relpaths_for_platform(gdext: dict[str, dict[str, str]], platform: str) -> set[str]:
    expected: set[str] = set()
    for entries in (gdext["libraries"], gdext["dependencies"]):
        for res_path, entry_plat in entries.items():
            if platform == "all" or entry_plat == platform:
                if not res_path.startswith("res://addons/godot-gaze/"):
                    raise ValueError(f"Unexpected gdextension resource prefix: {res_path}")
                expected.add(res_path.removeprefix("res://addons/godot-gaze/"))
    if platform in ("web", "all"):
        expected.update(WEB_RUNTIME_ASSETS)
    return expected


def _verify_xcframework_dir(path: Path) -> None:
    if not path.is_dir():
        raise ValueError(f"Expected XCFramework directory missing: {path}")
    info_plist = path / "Info.plist"
    if not info_plist.is_file() or info_plist.stat().st_size == 0:
        raise ValueError(f"XCFramework missing Info.plist: {path}")


def _verify_models_dir(addon_dir: Path) -> None:
    models_dir = addon_dir / "models"
    if not models_dir.is_dir():
        raise ValueError(f"Models directory missing: {models_dir}")
    actual = {p.name for p in models_dir.iterdir() if p.name != ".DS_Store"}
    if actual != CANONICAL_MODEL_FILES:
        missing = sorted(CANONICAL_MODEL_FILES - actual)
        extra = sorted(actual - CANONICAL_MODEL_FILES)
        raise ValueError(f"Invalid models directory contents (missing={missing}, extra={extra})")
    for name in CANONICAL_MODEL_FILES:
        f = models_dir / name
        if not f.is_file() or f.stat().st_size == 0:
            raise ValueError(f"Missing or empty canonical model file: {f}")


def _verify_no_forbidden_bin_files(addon_dir: Path) -> None:
    bin_dir = addon_dir / "bin"
    if not bin_dir.is_dir():
        raise ValueError(f"Binaries directory missing: {bin_dir}")
    for p in bin_dir.rglob("*"):
        if p.is_dir():
            continue
        rel = p.relative_to(bin_dir)
        if any(part.endswith(".xcframework") for part in rel.parts):
            continue
        if p.suffix == ".a" or p.suffix in FORBIDDEN_SUFFIXES:
            raise ValueError(f"Forbidden intermediate archive/import library in bin/: {p}")
        if p.name == "libonnxruntime.1.dylib" or ".editor." in p.name or p.name.startswith("gaze.javascript."):
            raise ValueError(f"Forbidden stale binary in bin/: {p}")


def verify_addon_layout(addon_dir: Path, platform: str = "all") -> None:
    """Validate models, binaries, and absence of leaked build/test artifacts."""
    addon_dir = Path(addon_dir)
    if platform != "all" and platform not in PLATFORMS:
        raise ValueError(f"Unsupported platform '{platform}'. Expected one of: {', '.join(PLATFORMS)}, all")

    _verify_models_dir(addon_dir)
    _verify_no_forbidden_bin_files(addon_dir)

    gdext = parse_gdextension(addon_dir / "gaze.gdextension")
    expected_rels = _expected_relpaths_for_platform(gdext, platform)
    for rel in sorted(expected_rels):
        target = addon_dir / rel
        if rel.endswith(".xcframework"):
            _verify_xcframework_dir(target)
        elif not target.is_file() or target.stat().st_size == 0:
            raise ValueError(f"Missing or empty required addon binary/asset: {target}")


def _iter_common_addon_files(addon_dir: Path) -> list[Path]:
    files: list[Path] = []
    for p in sorted(addon_dir.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(addon_dir)
        top = rel.parts[0]
        if top in ("bin", "models", "tests", "tools"):
            continue
        if "__pycache__" in rel.parts or p.name == ".DS_Store":
            continue
        files.append(p)
    return files


def _iter_platform_binary_files(addon_dir: Path, gdext: dict[str, dict[str, str]], platform: str) -> list[Path]:
    selected_rels = _expected_relpaths_for_platform(gdext, platform)
    files: list[Path] = []
    for rel in sorted(selected_rels):
        target = addon_dir / rel
        if target.is_dir():
            for child in sorted(target.rglob("*")):
                if child.is_file() and child.name != ".DS_Store":
                    files.append(child)
        elif target.is_file():
            files.append(target)
    return files


def build_release_zips(addon_dir: Path, output_dir: Path, platforms: list[str]) -> list[Path]:
    """Verify layout for each requested target and write godot-gaze-<plat>.zip archives."""
    addon_dir = Path(addon_dir)
    output_dir = Path(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)

    gdext = parse_gdextension(addon_dir / "gaze.gdextension")
    common_files = _iter_common_addon_files(addon_dir)
    model_files = [addon_dir / "models" / name for name in sorted(CANONICAL_MODEL_FILES)]

    produced: list[Path] = []
    for plat in platforms:
        verify_addon_layout(addon_dir, plat)
        bin_files = _iter_platform_binary_files(addon_dir, gdext, plat)
        zip_path = output_dir / f"godot-gaze-{plat}.zip"
        seen_arcnames: set[str] = set()
        with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for src in common_files + model_files + bin_files:
                arcname = str(Path("addons") / "godot-gaze" / src.relative_to(addon_dir)).replace("\\", "/")
                if arcname in seen_arcnames:
                    continue
                seen_arcnames.add(arcname)
                zf.write(src, arcname=arcname)
        produced.append(zip_path)
    return produced


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Verify and package godot-gaze release archives.")
    parser.add_argument(
        "--addon-dir",
        type=Path,
        default=Path(__file__).resolve().parent.parent / "project" / "addons" / "godot-gaze",
        help="Path to staged addons/godot-gaze directory.",
    )
    parser.add_argument(
        "--verify-only",
        action="store_true",
        help="Validate staged addon layout without creating zip archives.",
    )
    parser.add_argument(
        "--platform",
        default="all",
        help="Platform to verify in --verify-only mode (macos, windows, linux, android, ios, web, all).",
    )
    parser.add_argument(
        "--package",
        action="store_true",
        help="Build release zip archives after verification.",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=Path("release-zips"),
        help="Output directory for release zip files.",
    )
    parser.add_argument(
        "--platforms",
        nargs="+",
        default=[*PLATFORMS, "all"],
        help="Release zip targets to build.",
    )
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    if args.package:
        zips = build_release_zips(args.addon_dir, args.output_dir, args.platforms)
        for zp in zips:
            print(f"[Release] Packaged {zp} ({zp.stat().st_size / (1024 * 1024):.2f} MB)")
        return 0

    verify_addon_layout(args.addon_dir, args.platform)
    print(f"[Release] Verified addon layout cleanly for platform={args.platform}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

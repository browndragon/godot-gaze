"""Single source of truth for per-platform C++/ObjC++ include paths and source lists."""

from __future__ import annotations

from pathlib import Path

PLATFORM_INCLUDE_DIRS = {
    "macos": ("#src/apple", "#src/macos"),
    "ios": ("#src/apple", "#src/ios"),
    "windows": ("#src/windows",),
    "linux": ("#src/linux",),
    "android": ("#src/android",),
    "web": ("#src/web",),
}

_WEB_GODOT_BRIDGE_FILES = (
    "src/web/gaze_display_server_web.cpp",
    "src/web/gaze_pipeline_runner_web.cpp",
    "src/web/register_platform_web.cpp",
    "src/web/vision_server_web.cpp",
    "src/web/web_binding_state.cpp",
)


def _sorted_rel(root: Path, directory: str, pattern: str, required: bool = True) -> list[str]:
    base = root / directory
    if not base.is_dir():
        if required:
            raise FileNotFoundError(f"Expected source directory does not exist: {base}")
        return []
    files = sorted(p.relative_to(root).as_posix() for p in base.glob(pattern) if p.is_file())
    if required and not files:
        raise FileNotFoundError(f"Expected at least one source matching {pattern} in {base}")
    return files


def cpppath_for_platform(platform: str, include_godot: bool = True) -> list[str]:
    """Return active-platform-only CPPPATH entries without cross-platform include leakage."""
    if platform not in PLATFORM_INCLUDE_DIRS:
        raise ValueError(f"Unsupported platform '{platform}' in cpppath_for_platform")

    paths = [
        "#build/generated",
        "#src/core",
        "#thirdparty/one_euro_filter",
    ]
    if platform != "web":
        paths.append("#src/native")
    paths.extend(PLATFORM_INCLUDE_DIRS[platform])
    if include_godot:
        paths.append("#src/godot")
    return paths


def core_sources(repo_root: str | Path = ".") -> list[str]:
    """Return sorted Layer 0 pure C++ core sources."""
    return _sorted_rel(Path(repo_root), "src/core", "*.cpp")


def native_sources(platform: str, repo_root: str | Path = ".") -> list[str]:
    """Return sorted Layer 1 native sources for non-Web platforms."""
    if platform == "web":
        return []
    files = _sorted_rel(Path(repo_root), "src/native", "*.cpp")
    if platform in ("android", "windows"):
        files = [f for f in files if Path(f).name != "platform_ort_default.cpp"]
    return files


def platform_core_sources(platform: str, repo_root: str | Path = ".") -> list[str]:
    """Return non-Godot platform sources linked by both the extension library and test_native."""
    root = Path(repo_root)
    if platform == "macos":
        return _sorted_rel(root, "src/apple", "*.mm") + _sorted_rel(root, "src/macos", "*.mm")
    if platform == "ios":
        return _sorted_rel(root, "src/apple", "*.mm") + _sorted_rel(root, "src/ios", "*.mm")
    if platform in ("windows", "linux", "android"):
        files = _sorted_rel(root, f"src/{platform}", "*.cpp")
        return [f for f in files if not Path(f).name.startswith("gaze_display_server_")]
    if platform == "web":
        return []
    raise ValueError(f"Unsupported platform '{platform}' in platform_core_sources")


def godot_sources(platform: str, repo_root: str | Path = ".") -> list[str]:
    """Return Layer 2 Godot integration sources (never including gaze_worker_core.cpp)."""
    root = Path(repo_root)
    shared = [f for f in _sorted_rel(root, "src/godot", "*.cpp") if not Path(f).name.endswith("_native.cpp")]
    if platform == "web":
        web_files = [f for f in _WEB_GODOT_BRIDGE_FILES if (root / f).is_file()]
        return shared + web_files

    native_bridge = [f for f in _sorted_rel(root, "src/godot", "*_native.cpp")]
    display_server_rel = f"src/{platform}/gaze_display_server_{platform}.cpp"
    display_server = [display_server_rel] if (root / display_server_rel).is_file() else []
    return shared + native_bridge + display_server

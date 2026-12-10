"""Platform, architecture, job-count, library naming, and version helpers for SCons."""

import configparser
import os
import platform as pyplatform
import sys


SUPPORTED_PLATFORMS = ("windows", "linux", "macos", "android", "ios", "web")
SUPPORTED_TARGETS = ("template_debug", "template_release")


def resolve_default_platform(sys_platform=None):
    """Map Python sys.platform to canonical godot-gaze SCons platform name."""
    plat = sys.platform if sys_platform is None else sys_platform
    if plat == "darwin":
        return "macos"
    if plat.startswith("linux"):
        return "linux"
    if plat in ("win32", "cygwin"):
        return "windows"
    return plat


def resolve_default_arch(platform, machine=None):
    """Resolve canonical default architecture for a given SCons target platform."""
    if platform in ("android", "ios"):
        return "arm64"
    if platform == "web":
        return "wasm32"
    host_arch = pyplatform.machine() if machine is None else machine
    return "arm64" if host_arch in ("arm64", "aarch64") else "x86_64"


def should_auto_set_jobs(argv):
    """Return True only when the user did not explicitly specify -j / --jobs on the CLI."""
    skip_next = False
    for arg in argv[1:]:
        if skip_next:
            skip_next = False
            continue
        if arg in ("-j", "--jobs"):
            return False
        if arg.startswith("-j") and len(arg) > 2:
            return False
        if arg.startswith("--jobs="):
            return False
    return True


def lib_prefix(platform):
    """Return the linker library filename prefix used on the target platform."""
    return "" if platform in ("windows", "web") else "lib"


def shared_lib_suffix(platform):
    """Return the compiled GDExtension artifact suffix for the target platform."""
    return {
        "windows": ".dll",
        "macos": ".dylib",
        "web": ".wasm",
        "ios": ".a",
    }.get(platform, ".so")


def ort_lib_suffix(platform):
    """Return the ONNX Runtime library suffix for the target platform."""
    return {
        "windows": ".dll",
        "macos": ".dylib",
        "ios": ".a",
    }.get(platform, ".so")


def sconsign_path(platform, target, arch, threads=False, ios_simulator=False):
    """Return a variant-scoped SConsignFile base path under build/sconsign/."""
    sim_suffix = "_simulator" if (platform == "ios" and ios_simulator) else ""
    threads_suffix = "_threads" if threads else "_nothreads"
    return os.path.join("build", "sconsign", f"{platform}_{target}_{arch}{sim_suffix}{threads_suffix}")


def target_library_path(platform, target, arch, threads=False, ios_simulator=False):
    """Return the SCons target path passed to SharedLibrary/StaticLibrary."""
    suffix = shared_lib_suffix(platform)
    threads_part = ".threads" if (platform == "web" and threads) else ""

    if platform == "android":
        return f"project/addons/godot-gaze/bin/gaze.android.{target}.{arch}{suffix}"
    if platform == "ios":
        flavor = "simulator" if ios_simulator else "device"
        return f"build/ios/{flavor}/{arch}/gaze.ios.{target}.{arch}{suffix}"
    if platform in ("windows", "linux"):
        return f"project/addons/godot-gaze/bin/gaze.{platform}.{target}.{arch}{threads_part}{suffix}"
    return f"project/addons/godot-gaze/bin/gaze.{platform}.{target}{threads_part}{suffix}"


def read_plugin_version(plugin_cfg_path="project/addons/godot-gaze/plugin.cfg"):
    """Read and validate the canonical version string from plugin.cfg."""
    if not os.path.isfile(plugin_cfg_path):
        raise FileNotFoundError(f"Plugin manifest not found: {plugin_cfg_path}")

    parser = configparser.ConfigParser()
    parser.read(plugin_cfg_path, encoding="utf-8")
    if not parser.has_option("plugin", "version"):
        raise ValueError(f"Missing [plugin] version key in {plugin_cfg_path}")

    raw = parser.get("plugin", "version").strip()
    if len(raw) >= 2 and ((raw[0] == '"' and raw[-1] == '"') or (raw[0] == "'" and raw[-1] == "'")):
        raw = raw[1:-1].strip()
    if not raw:
        raise ValueError(f"Empty [plugin] version key in {plugin_cfg_path}")
    return raw


def write_version_header(version, out_path="build/generated/gaze_version.hpp"):
    """Write a minimal generated C++ header when content differs so timestamps stay stable."""
    expected = f'#pragma once\n#define GAZE_VERSION "{version}"\n'
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    if os.path.isfile(out_path):
        with open(out_path, "r", encoding="utf-8") as fh:
            if fh.read() == expected:
                return out_path
    with open(out_path, "w", encoding="utf-8") as fh:
        fh.write(expected)
    return out_path

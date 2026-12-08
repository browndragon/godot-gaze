"""Portable Android SDK and NDK discovery helpers for SCons."""

import os
import sys


def _parse_ndk_version_tuple(name):
    try:
        return tuple(int(part) for part in name.split("."))
    except ValueError:
        return (0,)


def resolve_android_sdk_and_ndk(arguments):
    """Discover the Android SDK and NDK roots without hardcoded user/version assumptions."""
    checked_sdks = []
    for cand in (
        arguments.get("ANDROID_HOME"),
        os.environ.get("ANDROID_HOME"),
        os.environ.get("ANDROID_SDK_ROOT"),
    ):
        if cand:
            checked_sdks.append(cand)
    if sys.platform == "darwin":
        checked_sdks.append(os.path.expanduser("~/Library/Android/sdk"))
    elif sys.platform.startswith("linux"):
        checked_sdks.extend([
            os.path.expanduser("~/Android/Sdk"),
            "/usr/local/lib/android/sdk",
        ])
    elif sys.platform == "win32":
        local_app_data = os.environ.get("LOCALAPPDATA", "")
        if local_app_data:
            checked_sdks.append(os.path.join(local_app_data, "Android", "Sdk"))

    sdk_root = ""
    for cand in checked_sdks:
        if cand and os.path.isdir(cand):
            sdk_root = os.path.abspath(cand)
            break
    if not sdk_root:
        raise RuntimeError(
            "Android SDK directory not found. Set ANDROID_HOME/ANDROID_SDK_ROOT or install to a standard SDK location. Checked: "
            + ", ".join(checked_sdks)
        )

    ndk_root = ""
    ndk_version = arguments.get("ndk_version", "")
    ndk_parent = os.path.join(sdk_root, "ndk")

    if ndk_version:
        cand_ndk = os.path.join(ndk_parent, ndk_version)
        if os.path.isdir(os.path.join(cand_ndk, "toolchains", "llvm", "prebuilt")):
            ndk_root = cand_ndk
    else:
        for env_key in ("ANDROID_NDK_ROOT", "ANDROID_NDK_HOME"):
            env_ndk = os.environ.get(env_key, "")
            if env_ndk and os.path.isdir(os.path.join(env_ndk, "toolchains", "llvm", "prebuilt")):
                ndk_root = os.path.abspath(env_ndk)
                if os.path.realpath(os.path.dirname(ndk_root)) == os.path.realpath(ndk_parent):
                    ndk_version = os.path.basename(ndk_root)
                break

        if not ndk_root and os.path.isdir(ndk_parent):
            installed_ndks = []
            for entry in os.listdir(ndk_parent):
                cand_ndk = os.path.join(ndk_parent, entry)
                if os.path.isdir(os.path.join(cand_ndk, "toolchains", "llvm", "prebuilt")):
                    installed_ndks.append((_parse_ndk_version_tuple(entry), entry, cand_ndk))
            if installed_ndks:
                installed_ndks.sort(key=lambda item: (item[0], item[1]), reverse=True)
                _, ndk_version, ndk_root = installed_ndks[0]

    if not ndk_root:
        raise RuntimeError(
            f"Valid Android NDK toolchain not found (checked {ndk_parent} and ANDROID_NDK_ROOT/ANDROID_NDK_HOME)."
        )

    if ndk_version:
        if "ANDROID_HOME" not in arguments:
            arguments["ANDROID_HOME"] = sdk_root
        if "ndk_version" not in arguments:
            arguments["ndk_version"] = ndk_version

    return sdk_root, ndk_root

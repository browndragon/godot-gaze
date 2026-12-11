"""ONNX Runtime dependency configuration and custom minimal build integration for SCons."""

import os
import shutil
import subprocess
import sys

from . import platform_config


def ensure_ort_build_dir(ort_build_dir):
    """Ensure the platform-scoped ONNX Runtime build directory exists without touching other targets."""
    os.makedirs(ort_build_dir, exist_ok=True)
    return ort_build_dir


def _ensure_ort_submodule_and_ops_config(model_dir="project/addons/godot-gaze/models"):
    ort_dir = "thirdparty/onnxruntime"
    has_ort = any(
        os.path.exists(os.path.join(ort_dir, marker))
        for marker in ("README.md", "include", "CMakeLists.txt", "cmake/CMakeLists.txt")
    )
    if not has_ort:
        raise RuntimeError(
            "thirdparty/onnxruntime submodule is not initialized. Run: git submodule update --init --recursive thirdparty/onnxruntime"
        )

    os.makedirs(model_dir, exist_ok=True)
    config_dst = os.path.join(model_dir, "required_operators.config")
    if not os.path.exists(config_dst):
        config_src = "scripts/required_operators.config"
        if os.path.exists(config_src):
            shutil.copy2(config_src, config_dst)
        else:
            raise FileNotFoundError(
                f"Required ONNX operators config not found at {config_dst} or {config_src}."
            )
    return config_dst


def _atomic_stage_file(src, dst, post_hook=None):
    dst_dir = os.path.dirname(dst)
    if dst_dir:
        os.makedirs(dst_dir, exist_ok=True)
    tmp_path = f"{dst}.tmp.{os.getpid()}"
    try:
        shutil.copy2(src, tmp_path)
        if post_hook is not None:
            post_hook(tmp_path)
        os.replace(tmp_path, dst)
    except Exception:
        if os.path.exists(tmp_path):
            try:
                os.remove(tmp_path)
            except OSError:
                pass
        raise


def _needs_stage(src, dst, force=False):
    if force or not os.path.exists(dst):
        return True
    try:
        return os.path.getmtime(src) > os.path.getmtime(dst)
    except OSError:
        return True


def _assemble_ios_ort_xcframework(expected_lib_path, ios_flavor, arch, target):
    staged_dir = os.path.join("build", "ios", ios_flavor, arch)
    os.makedirs(staged_dir, exist_ok=True)
    staged_ort = os.path.join(staged_dir, "libonnxruntime.a")
    if os.path.exists(expected_lib_path):
        shutil.copy2(expected_lib_path, staged_ort)
        if target == "template_release":
            subprocess.run(["strip", "-S", "-x", staged_ort], check=False)

    xcfw_args = []
    for candidate_flavor in ("device", "simulator"):
        cand = os.path.join("build", "ios", candidate_flavor, arch, "libonnxruntime.a")
        if os.path.exists(cand):
            xcfw_args.extend(["-library", cand])

    if xcfw_args:
        ort_xcfw = "project/addons/godot-gaze/bin/ios/onnxruntime.xcframework"
        os.makedirs(os.path.dirname(ort_xcfw), exist_ok=True)
        if os.path.exists(ort_xcfw):
            shutil.rmtree(ort_xcfw)
        subprocess.run(["xcodebuild", "-create-xcframework"] + xcfw_args + ["-output", ort_xcfw], check=True)
    return staged_dir


def setup_onnxruntime(env):
    """Build or locate ONNX Runtime and attach headers, libraries, and runtime artifacts."""
    platform = env["platform"]
    arch = env["arch"]
    ort_lib_name = "onnxruntime"
    ort_config = "MinSizeRel"

    no_exec = bool(getattr(env, "GetOption", lambda _k: False)("no_exec"))
    if not no_exec:
        config_dst = _ensure_ort_submodule_and_ops_config()
    else:
        config_dst = os.path.join("project", "addons", "godot-gaze", "models", "required_operators.config")
    ios_sim = platform == "ios" and bool(env.get("ios_simulator", False))
    ort_sim_suffix = "_simulator" if ios_sim else ""
    ort_build_dir = ensure_ort_build_dir(f"build/ort/{platform}_{arch}{ort_sim_suffix}")

    prefix = platform_config.lib_prefix(platform)
    suffix = platform_config.ort_lib_suffix(platform)
    ios_sdk = "iphonesimulator" if ios_sim else "iphoneos"
    ios_flavor = "simulator" if ios_sim else "device"

    primary_lib_path = os.path.join(ort_build_dir, ort_config, f"{prefix}{ort_lib_name}{suffix}")
    nested_lib_path = os.path.join(ort_build_dir, ort_config, ort_config, f"{prefix}{ort_lib_name}{suffix}")

    if platform == "windows":
        expected_lib_path = nested_lib_path if (os.path.exists(nested_lib_path) or not os.path.exists(primary_lib_path)) else primary_lib_path
        primary_imp = os.path.join(ort_build_dir, ort_config, f"{ort_lib_name}.lib")
        nested_imp = os.path.join(ort_build_dir, ort_config, ort_config, f"{ort_lib_name}.lib")
        expected_import_lib_path = nested_imp if (os.path.exists(nested_imp) or not os.path.exists(primary_imp)) else primary_imp
    elif platform == "ios":
        expected_lib_path = os.path.join(
            ort_build_dir, ort_config, f"{ort_config}-{ios_sdk}", "static_framework", "onnxruntime.framework", "onnxruntime"
        )
        expected_import_lib_path = expected_lib_path
    else:
        expected_lib_path = primary_lib_path
        expected_import_lib_path = os.path.join(ort_build_dir, ort_config, f"{ort_lib_name}.lib")

    if platform == "android":
        out_dir = f"project/addons/godot-gaze/bin/android/{arch}"
    elif platform == "linux" and arch != "x86_64":
        out_dir = f"project/addons/godot-gaze/bin/linux/{arch}"
    elif platform == "ios":
        out_dir = f"build/ios/{ios_flavor}/{arch}"
    else:
        out_dir = "project/addons/godot-gaze/bin"

    staged_lib_path = os.path.join(out_dir, f"{prefix}{ort_lib_name}{suffix}")
    if os.path.exists(staged_lib_path) and not os.path.exists(expected_lib_path) and not no_exec:
        print(f"[SCons] Restoring {expected_lib_path} from {staged_lib_path} to avoid redundant build...")
        _atomic_stage_file(staged_lib_path, expected_lib_path)
        if platform == "windows":
            target_imp = os.path.join(out_dir, f"{ort_lib_name}.lib")
            if os.path.exists(target_imp):
                _atomic_stage_file(target_imp, expected_import_lib_path)

    if not os.path.exists(expected_lib_path) and not no_exec:
        print(f"[SCons] {expected_lib_path} not found. Starting ONNX Runtime custom build...")
        ep_flags = ["--use_xnnpack"]
        if platform == "android":
            ep_flags.append("--use_nnapi")

        build_cmd = [
            sys.executable,
            "thirdparty/onnxruntime/tools/ci_build/build.py",
            "--build_dir", ort_build_dir,
            "--config", ort_config,
            "--build_apple_framework" if platform == "ios" else "--build_shared_lib",
        ]
        if hasattr(os, "geteuid") and os.geteuid() == 0:
            build_cmd.append("--allow_running_as_root")
        build_cmd += [
            "--minimal_build", "extended",
            "--include_ops_by_config", config_dst,
            "--disable_ml_ops",
            "--disable_contrib_ops",
            "--enable_lto",
            "--enable_reduced_operator_type_support",
            "--parallel",
            "--skip_tests",
            "--cmake_extra_defines",
            "CMAKE_POLICY_VERSION_MINIMUM=3.5",
            "onnxruntime_BUILD_UNIT_TESTS=OFF",
            "onnxruntime_PREFER_SYSTEM_LIB=OFF",
            "onnxruntime_USE_SYSTEM_PROTOBUF=OFF",
            "CMAKE_DISABLE_FIND_PACKAGE_Protobuf=ON",
            "CMAKE_DISABLE_FIND_PACKAGE_protobuf=ON",
            "CMAKE_DISABLE_FIND_PACKAGE_ONNX=ON",
            "CMAKE_DISABLE_FIND_PACKAGE_onnx=ON",
            "CMAKE_DISABLE_FIND_PACKAGE_re2=ON",
        ]
        if platform == "macos":
            build_cmd += [
                "CMAKE_CXX_COMPILER=/usr/bin/c++",
                "CMAKE_C_COMPILER=/usr/bin/cc",
            ]
        build_cmd += ep_flags

        if platform == "android":
            android_sdk_path = env.get("GAZE_ANDROID_SDK_ROOT") or os.environ.get(
                "ANDROID_SDK_ROOT", os.environ.get("ANDROID_HOME", "")
            )
            android_ndk_path = env.get("GAZE_ANDROID_NDK_ROOT") or os.environ.get("ANDROID_NDK_ROOT", "")
            build_cmd += [
                "--android",
                "--android_sdk_path", android_sdk_path,
                "--android_ndk_path", android_ndk_path,
                "--android_abi", "arm64-v8a" if arch == "arm64" else "x86_64",
                "--android_api", "29",
            ]
        elif platform == "ios":
            build_cmd += [
                "--ios",
                "--osx_arch", arch,
                "--apple_deploy_target", "13.0",
                "--cmake_generator", "Xcode",
                "--apple_sysroot", ios_sdk,
            ]

        print(f"[SCons] Building ORT: {' '.join(build_cmd)}")
        my_env = env["ENV"].copy()
        for key, value in os.environ.items():
            if key == "PATH":
                scons_paths = my_env.get("PATH", "").split(os.pathsep)
                os_paths = value.split(os.pathsep)
                combined = scons_paths + [p for p in os_paths if p not in scons_paths]
                my_env["PATH"] = os.pathsep.join(combined)
            elif key not in my_env:
                my_env[key] = value

        for env_var in ("CPATH", "C_INCLUDE_PATH", "CXX_INCLUDE_PATH"):
            my_env.pop(env_var, None)
        if "PATH" in my_env:
            my_env["PATH"] = os.pathsep.join(p for p in my_env["PATH"].split(os.pathsep) if "Android/sdk" not in p)
        subprocess.run(build_cmd, check=True, env=my_env)

    ort_dir_scons = "#thirdparty/onnxruntime"
    env.Append(CPPPATH=[
        ort_dir_scons,
        ort_dir_scons + "/include",
        ort_dir_scons + "/include/onnxruntime",
        ort_dir_scons + "/include/onnxruntime/core/session",
    ])

    if platform == "windows" and expected_import_lib_path == nested_imp:
        env.Append(LIBPATH=["#" + os.path.join(ort_build_dir, ort_config, ort_config)])
    elif platform == "ios":
        if no_exec:
            staged_dir = os.path.join("build", "ios", ios_flavor, arch)
        else:
            staged_dir = _assemble_ios_ort_xcframework(expected_lib_path, ios_flavor, arch, env["target"])
        env.Append(LIBPATH=["#" + staged_dir])
    else:
        env.Append(LIBPATH=["#" + os.path.join(ort_build_dir, ort_config)])
    env.Append(LIBS=[ort_lib_name])

    if platform == "macos":
        env.Append(LINKFLAGS=["-Wl,-rpath,@loader_path"])
    elif platform == "linux":
        rpaths = ["-Wl,-rpath,$ORIGIN"]
        if arch != "x86_64":
            rpaths.append(f"-Wl,-rpath,$ORIGIN/linux/{arch}")
        env.Append(LINKFLAGS=rpaths)

    if no_exec:
        return

    if platform == "macos":
        os.makedirs(out_dir, exist_ok=True)
        dylib_path = os.path.join(out_dir, f"{prefix}{ort_lib_name}{suffix}")
        is_release = env["target"] == "template_release"

        subprocess.run(["install_name_tool", "-id", "@rpath/libonnxruntime.dylib", expected_lib_path], check=False)

        def _post_macos_ort(tmp_path, strip_local=False):
            subprocess.run(["install_name_tool", "-id", "@rpath/libonnxruntime.dylib", tmp_path], check=False)
            if strip_local:
                subprocess.run(["strip", "-x", tmp_path], check=False)
            subprocess.run(["codesign", "-s", "-", "--force", tmp_path], check=False)

        if _needs_stage(expected_lib_path, dylib_path, force=is_release):
            _atomic_stage_file(
                expected_lib_path,
                dylib_path,
                post_hook=lambda tmp: _post_macos_ort(tmp, strip_local=is_release),
            )
            print(f"[SCons] Copied {expected_lib_path} to {out_dir}")
            if is_release:
                print(f"[SCons] Stripped local symbols from {dylib_path}.")

        test_dir = "build/tests"
        os.makedirs(test_dir, exist_ok=True)
        test_dylib = os.path.join(test_dir, f"{prefix}{ort_lib_name}{suffix}")
        if _needs_stage(expected_lib_path, test_dylib):
            _atomic_stage_file(
                expected_lib_path,
                test_dylib,
                post_hook=lambda tmp: _post_macos_ort(tmp, strip_local=False),
            )
            print(f"[SCons] Copied and signed {expected_lib_path} in {test_dir} for macOS SIP compliance")

        # Remove any stale versioned symlink in addon bin/ so release packages stay clean
        stale_v1 = os.path.join(out_dir, "libonnxruntime.1.dylib")
        if os.path.islink(stale_v1) or os.path.exists(stale_v1):
            try:
                os.remove(stale_v1)
            except Exception:
                pass
    elif platform in ("linux", "android"):
        os.makedirs(out_dir, exist_ok=True)
        dst_ort = os.path.join(out_dir, f"{prefix}{ort_lib_name}{suffix}")

        def _post_linux_ort(tmp_path):
            if platform == "linux" and shutil.which("patchelf"):
                subprocess.run(["patchelf", "--set-soname", "libonnxruntime.so", tmp_path], check=False)

        if _needs_stage(expected_lib_path, dst_ort):
            _atomic_stage_file(expected_lib_path, dst_ort, post_hook=_post_linux_ort)
    elif platform == "windows":
        os.makedirs(out_dir, exist_ok=True)
        dst_dll = os.path.join(out_dir, f"{prefix}{ort_lib_name}{suffix}")
        if _needs_stage(expected_lib_path, dst_dll):
            _atomic_stage_file(expected_lib_path, dst_dll)

        test_dll = os.path.join("build", "tests", f"{prefix}{ort_lib_name}{suffix}")
        if _needs_stage(expected_lib_path, test_dll):
            _atomic_stage_file(expected_lib_path, test_dll)

        dst_imp = os.path.join(out_dir, f"{ort_lib_name}.lib")
        if os.path.exists(expected_import_lib_path) and _needs_stage(expected_import_lib_path, dst_imp):
            _atomic_stage_file(expected_import_lib_path, dst_imp)

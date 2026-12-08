"""iOS multi-slice XCFramework assembly helpers for SCons."""

import glob
import os
import shutil
import subprocess


def _create_xcframework(slice_paths, output_xcfw):
    os.makedirs(os.path.dirname(output_xcfw), exist_ok=True)
    if os.path.exists(output_xcfw):
        shutil.rmtree(output_xcfw)
    args = []
    for path in slice_paths:
        args.extend(["-library", path])
    subprocess.run(["xcodebuild", "-create-xcframework"] + args + ["-output", output_xcfw], check=True)


def package_ios_xcframeworks(lib_path, variant_path, target, arch, ios_simulator):
    """Package libgaze and libgodot-cpp into separate iOS XCFrameworks (device + simulator slices)."""
    cpp_libs = glob.glob(os.path.join(variant_path, "bin", "libgodot-cpp*.a"))
    if not cpp_libs:
        raise RuntimeError(f"Could not find libgodot-cpp static archive in {variant_path}/bin")

    flavor = "simulator" if ios_simulator else "device"
    stage_dir = os.path.join("build", "ios", flavor, arch)
    os.makedirs(stage_dir, exist_ok=True)

    gaze_slice = os.path.join(stage_dir, f"libgaze.ios.{target}.a")
    cpp_slice = os.path.join(stage_dir, f"libgodot-cpp.ios.{target}.a")
    shutil.copy2(lib_path, gaze_slice)
    shutil.copy2(cpp_libs[0], cpp_slice)

    if target == "template_release":
        subprocess.run(["strip", "-S", "-x", gaze_slice], check=False)
        subprocess.run(["strip", "-S", "-x", cpp_slice], check=False)

    gaze_slices = []
    cpp_slices = []
    for cand_flavor in ("device", "simulator"):
        cand_dir = os.path.join("build", "ios", cand_flavor, arch)
        cand_gaze = os.path.join(cand_dir, f"libgaze.ios.{target}.a")
        cand_cpp = os.path.join(cand_dir, f"libgodot-cpp.ios.{target}.a")
        if os.path.exists(cand_gaze):
            gaze_slices.append(cand_gaze)
        if os.path.exists(cand_cpp):
            cpp_slices.append(cand_cpp)

    gaze_xcfw = f"project/addons/godot-gaze/bin/libgaze.ios.{target}.xcframework"
    cpp_xcfw = f"project/addons/godot-gaze/bin/ios/libgodot-cpp.ios.{target}.xcframework"
    _create_xcframework(gaze_slices, gaze_xcfw)
    _create_xcframework(cpp_slices, cpp_xcfw)
    print(f"[SCons] Packaged iOS XCFrameworks: {gaze_xcfw}, {cpp_xcfw}")

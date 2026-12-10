# SConstruct
# SCons build configuration for the godot-gaze GDExtension library.

import glob
import os
import shutil
import subprocess
import sys

from tools.scons import android_toolchain, ios_xcframework, onnxruntime, platform_config, web_worker


def find_and_copy_stb():
    dest = "thirdparty/stb/stb_image.h"
    if os.path.exists(dest):
        return True
    search_patterns = [
        "/opt/homebrew/Cellar/emscripten/*/libexec/third_party/stb_image.h",
        "/usr/local/Cellar/emscripten/*/libexec/third_party/stb_image.h",
        "/opt/homebrew/opt/emscripten/libexec/third_party/stb_image.h",
        "/usr/local/opt/emscripten/libexec/third_party/stb_image.h",
    ]
    for pattern in search_patterns:
        matches = glob.glob(pattern)
        if matches:
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            shutil.copy2(matches[0], dest)
            print(f"[SCons] Copied stb_image.h from {matches[0]} to {dest}")
            return True
    print("[SCons] Warning: stb_image.h not found on system.")
    return False


find_and_copy_stb()

if any("platform=web" in arg for arg in sys.argv):
    web_worker.prepend_emsdk_to_path()

version_str = platform_config.read_plugin_version()
platform_config.write_version_header(version_str)

opts = Variables()
opts.Add(
    EnumVariable(
        "platform",
        "Target platform",
        platform_config.resolve_default_platform(),
        allowed_values=list(platform_config.SUPPORTED_PLATFORMS),
    )
)
opts.Add(
    EnumVariable(
        "target",
        "Compilation target",
        "template_debug",
        allowed_values=list(platform_config.SUPPORTED_TARGETS),
    )
)
opts.Add(BoolVariable("use_llvm", "Use LLVM/Clang compiler", False))
opts.Add(BoolVariable("threads", "Enable threading support", False))
opts.Add("arch", "Target architecture", "")
opts.Add(BoolVariable("ios_simulator", "Build for iOS simulator", False))
opts.Add("args", "Extra arguments to pass to test executables", "")
opts.Add("IOS_SDK_PATH", "Path to the iOS SDK", "")
opts.Add("IOS_TOOLCHAIN_PATH", "Path to iOS toolchain", "")

env = Environment(variables=opts)

if not env.get("arch"):
    env["arch"] = platform_config.resolve_default_arch(env["platform"])
ARGUMENTS["arch"] = env["arch"]

if "ios_simulator" not in ARGUMENTS and "ios_simulator" in env:
    ARGUMENTS["ios_simulator"] = env["ios_simulator"]
if "PATH" in os.environ:
    env["ENV"]["PATH"] = os.environ["PATH"]

if platform_config.should_auto_set_jobs(sys.argv) and GetOption("num_jobs") <= 1:
    num_jobs = os.cpu_count() or 1
    SetOption("num_jobs", num_jobs)
    print(f"[SCons] Auto-detected parallel builds: setting -j to {num_jobs}")

if env["platform"] not in ("windows", "macos", "ios"):
    env["ARCOM"] = "${TEMPFILE('$AR $ARFLAGS $TARGET $SOURCES')}"

env.Append(
    CPPPATH=[
        "#build/generated",
        "#src/core",
        "#src/native",
        "#src/macos",
        "#src/ios",
        "#src/windows",
        "#src/linux",
        "#src/android",
        "#src/web",
        "#src/godot",
        "#thirdparty/one_euro_filter",
    ]
)

if env["platform"] == "macos":
    env.Append(CCFLAGS=["-std=c++17", "-O2", "-fPIC", "-fobjc-arc"])
    if env["use_llvm"]:
        env.Replace(CC="clang", CXX="clang++")
elif env["platform"] == "windows":
    env.Append(CCFLAGS=["/std:c++17", "/O2", "/EHsc"])
    env.Append(CPPDEFINES=["_USE_MATH_DEFINES"])
elif env["platform"] == "web":
    env["CC"] = "emcc"
    env["CXX"] = "em++"
    env["AR"] = "emar"
    env["RANLIB"] = "emranlib"
    env["OBJSUFFIX"] = ".o"
    env["SHOBJSUFFIX"] = ".o"
    env.Replace(SHLIBSUFFIX=".wasm")
    env.Replace(SHLIBPREFIX="")
    env.Append(CPPDEFINES=["WEB_ENABLED"])
    env.Append(CCFLAGS=["-std=c++17", "-O2", "-sSIDE_MODULE=1", "-sSUPPORT_LONGJMP='wasm'"])
    env.Append(LINKFLAGS=["-sSIDE_MODULE=1", "-sWASM_BIGINT", "-sSUPPORT_LONGJMP='wasm'"])
    if env["threads"]:
        env.Append(CCFLAGS=["-sUSE_PTHREADS=1"])
        env.Append(LINKFLAGS=["-sUSE_PTHREADS=1"])
elif env["platform"] == "ios":
    env.Append(CCFLAGS=["-std=c++17", "-O2", "-fPIC", "-fobjc-arc"])
else:
    env.Append(CCFLAGS=["-std=c++17", "-O2", "-fPIC"])

if env["platform"] == "android":
    android_sdk_root, android_ndk_root = android_toolchain.resolve_android_sdk_and_ndk(ARGUMENTS)
    env["GAZE_ANDROID_SDK_ROOT"] = android_sdk_root
    env["GAZE_ANDROID_NDK_ROOT"] = android_ndk_root

godot_cpp_dir = "thirdparty/godot-cpp"
sim_suffix = "_simulator" if (env["platform"] == "ios" and env.get("ios_simulator", False)) else ""
threads_suffix = "_threads" if env.get("threads", False) else "_nothreads"
variant_path = f"build/godot-cpp/{env['platform']}_{env['target']}_{env['arch']}{sim_suffix}{threads_suffix}"

sconsign_base = os.path.abspath(
    platform_config.sconsign_path(
        env["platform"],
        env["target"],
        env["arch"],
        threads=bool(env.get("threads", False)),
        ios_simulator=bool(env.get("ios_simulator", False)),
    )
)
os.makedirs(os.path.dirname(sconsign_base), exist_ok=True)
SConsignFile(sconsign_base)

if "args" in ARGUMENTS:
    del ARGUMENTS["args"]

Export("env")
SConscript(godot_cpp_dir + "/SConstruct", variant_dir=variant_path, duplicate=0)

if env["platform"] == "web":
    em_cache_dir = os.environ.get("EM_CACHE", os.path.abspath("build/em_cache"))
    os.makedirs(em_cache_dir, exist_ok=True)
    env["ENV"]["EM_CACHE"] = em_cache_dir

if env["platform"] == "windows":
    win_suffix = f".windows.{env['target']}"
    if env.get("precision") == "double":
        win_suffix += ".double"
    win_suffix += f".{env['arch']}"
    if not env["threads"]:
        win_suffix += ".nothreads"
    env["OBJSUFFIX"] = win_suffix + ".obj"
    env["SHOBJSUFFIX"] = win_suffix + ".obj"

core_env = env.Clone()
if "CPPPATH" in core_env:
    core_env["CPPPATH"] = [p for p in core_env["CPPPATH"] if "godot" not in str(p)]


def _restore_cpp_exceptions(target_env):
    if target_env["platform"] == "web":
        return
    if target_env.get("is_msvc"):
        if "CPPDEFINES" in target_env and isinstance(target_env["CPPDEFINES"], list):
            if ("_HAS_EXCEPTIONS", 0) in target_env["CPPDEFINES"]:
                target_env["CPPDEFINES"].remove(("_HAS_EXCEPTIONS", 0))
        target_env.Append(CXXFLAGS=["/EHsc"])
    else:
        for flag_key in ("CXXFLAGS", "CCFLAGS"):
            if flag_key in target_env:
                if isinstance(target_env[flag_key], list):
                    while "-fno-exceptions" in target_env[flag_key]:
                        target_env[flag_key].remove("-fno-exceptions")
                elif isinstance(target_env[flag_key], str):
                    target_env[flag_key] = target_env[flag_key].replace("-fno-exceptions", "")
        target_env.Append(CXXFLAGS=["-fexceptions"])


_restore_cpp_exceptions(core_env)

env.Append(
    CPPPATH=[
        godot_cpp_dir + "/include",
        variant_path + "/gen/include",
        godot_cpp_dir + "/gdextension",
    ]
)

gaze_variant_dir = f"build/godot-gaze/{env['platform']}_{env['target']}_{env['arch']}{sim_suffix}{threads_suffix}"
VariantDir(gaze_variant_dir, "src", duplicate=0)
VariantDir(os.path.join(gaze_variant_dir, "thirdparty_objc"), "thirdparty/onnxruntime/objectivec", duplicate=0)

if env["platform"] != "web":
    onnxruntime.setup_onnxruntime(core_env)
    onnxruntime.setup_onnxruntime(env)
    if env["platform"] == "windows":
        win_libs = ["mf", "mfplat", "mfreadwrite", "mfuuid", "ole32", "user32", "gdi32", "shcore"]
        env.Append(LIBS=win_libs)
        core_env.Append(LIBS=win_libs)
    elif env["platform"] == "macos":
        mac_flags = [
            "-framework", "ApplicationServices", "-framework", "CoreFoundation", "-framework", "ImageIO",
            "-framework", "CoreGraphics", "-framework", "CoreVideo", "-framework", "CoreMedia",
            "-framework", "AVFoundation", "-framework", "Metal", "-framework", "Foundation", "-framework", "AppKit",
        ]
        env.Append(LINKFLAGS=mac_flags)
        core_env.Append(LINKFLAGS=mac_flags)
    elif env["platform"] == "ios":
        ios_flags = [
            "-framework", "Foundation", "-framework", "UIKit", "-framework", "AVFoundation",
            "-framework", "CoreMedia", "-framework", "CoreVideo", "-framework", "CoreGraphics",
            "-framework", "ImageIO", "-framework", "Metal",
        ]
        env.Append(LINKFLAGS=ios_flags)
        core_env.Append(LINKFLAGS=ios_flags)
    elif env["platform"] == "android":
        android_libs = ["camera2ndk", "mediandk"]
        env.Append(LIBS=android_libs)
        core_env.Append(LIBS=android_libs)

doc_data = env.GodotCPPDocData("src/gen/doc_data.gen.cpp", source=Glob("project/docs/classref/*.xml"))


def _compile_layer_objs(build_env, pattern, excludes=(), ext=".cpp"):
    objs = []
    for s in Glob(pattern):
        if os.path.basename(str(s)) in excludes:
            continue
        rel_path = os.path.relpath(str(s), "src")
        obj_file = os.path.join(gaze_variant_dir, rel_path.replace(ext, build_env["SHOBJSUFFIX"]))
        objs.append(build_env.SharedObject(target=obj_file, source=s))
    return objs


core_objs = _compile_layer_objs(core_env, "src/core/*.cpp")

native_objs = []
if env["platform"] != "web":
    native_excludes = {"gaze_processors.cpp", "gaze_tracker_native.cpp", "vision_server.cpp", "wmf_camera.cpp"}
    if env["platform"] in ("android", "windows"):
        native_excludes.add("platform_ort.fallback.cpp")
    native_objs.extend(_compile_layer_objs(core_env, "src/native/*.cpp", native_excludes))
    if env["platform"] in ("macos", "ios"):
        native_objs.extend(_compile_layer_objs(core_env, "src/native/*.mm", ext=".mm"))

macos_objs = _compile_layer_objs(core_env, "src/macos/*.mm", ext=".mm") if env["platform"] == "macos" else []
ios_objs = _compile_layer_objs(core_env, "src/ios/*.mm", ext=".mm") if env["platform"] == "ios" else []
windows_objs = [
    obj for s in (Glob("src/windows/*.cpp") if env["platform"] == "windows" else [])
    if not os.path.basename(str(s)).startswith("gaze_display_server_")
    for obj in [core_env.SharedObject(
        target=os.path.join(gaze_variant_dir, os.path.relpath(str(s), "src").replace(".cpp", core_env["SHOBJSUFFIX"])),
        source=s,
    )]
]
linux_objs = [
    obj for s in (Glob("src/linux/*.cpp") if env["platform"] == "linux" else [])
    if not os.path.basename(str(s)).startswith("gaze_display_server_")
    for obj in [core_env.SharedObject(
        target=os.path.join(gaze_variant_dir, os.path.relpath(str(s), "src").replace(".cpp", core_env["SHOBJSUFFIX"])),
        source=s,
    )]
]
android_objs = [
    obj for s in (Glob("src/android/*.cpp") if env["platform"] == "android" else [])
    if not os.path.basename(str(s)).startswith("gaze_display_server_")
    for obj in [core_env.SharedObject(
        target=os.path.join(gaze_variant_dir, os.path.relpath(str(s), "src").replace(".cpp", core_env["SHOBJSUFFIX"])),
        source=s,
    )]
]

godot_objs = _compile_layer_objs(env, "src/godot/*.cpp")
platform_display_src = f"src/{env['platform']}/gaze_display_server_{env['platform']}.cpp"
if os.path.exists(platform_display_src):
    platform_display_obj = os.path.join(
        gaze_variant_dir, os.path.relpath(platform_display_src, "src").replace(".cpp", env["SHOBJSUFFIX"])
    )
    godot_objs.append(env.SharedObject(target=platform_display_obj, source=platform_display_src))

doc_obj = env.SharedObject(target=os.path.join(gaze_variant_dir, "gen/doc_data.gen" + env["SHOBJSUFFIX"]), source=doc_data)

thirdparty_objc_objs = []
if env["platform"] in ("macos", "ios"):
    for objc_src in (
        "thirdparty_objc/ort_value.mm",
        "thirdparty_objc/ort_enums.mm",
        "thirdparty_objc/error_utils.mm",
    ):
        thirdparty_objc_objs.append(core_env.SharedObject(source=os.path.join(gaze_variant_dir, objc_src)))

library_objs = core_objs + native_objs + macos_objs + ios_objs + windows_objs + linux_objs + android_objs + godot_objs + [doc_obj] + thirdparty_objc_objs

if env["platform"] == "web":
    env.Replace(SHLIBPREFIX="")

target_lib = platform_config.target_library_path(
    env["platform"], env["target"], env["arch"], threads=bool(env.get("threads", False)), ios_simulator=bool(env.get("ios_simulator", False))
)
_restore_cpp_exceptions(env)

if env["platform"] == "ios":
    library = env.StaticLibrary(target=target_lib, source=library_objs)

    def _package_ios(target, source, env):
        ios_xcframework.package_ios_xcframeworks(
            str(target[0]), variant_path, env["target"], env["arch"], bool(env.get("ios_simulator", False))
        )

    env.AddPostAction(library, Action(_package_ios, "Packaging iOS XCFrameworks"))
else:
    library = env.SharedLibrary(target=target_lib, source=library_objs)

if env["platform"] == "macos":
    env.AddPostAction(library, "install_name_tool -change @rpath/libonnxruntime.1.dylib @rpath/libonnxruntime.dylib $TARGET")
    if env["target"] == "template_release":
        env.AddPostAction(library, "strip -x $TARGET")
    env.AddPostAction(library, "codesign -s - --force $TARGET")
elif env["platform"] == "linux":
    if env["target"] == "template_release" and shutil.which("strip"):
        env.AddPostAction(library, "strip -s $TARGET")
    if shutil.which("patchelf"):
        env.AddPostAction(library, "patchelf --replace-needed libonnxruntime.so.1 libonnxruntime.so $TARGET")

env.Default(library)

web_worker_bundle = web_worker.register_web_worker_targets(env)
env.Alias("web/worker", web_worker_bundle)
if env["platform"] == "web":
    env.Default(web_worker_bundle)

SConscript("tests/SConscript", exports="core_env env library target_lib gaze_variant_dir web_worker_bundle")

"""Emscripten Web Worker WASM and runtime asset builders for SCons."""

import os
import shutil
import subprocess

from SCons.Script import Action, Copy, Dir, File, Glob


def prepend_emsdk_to_path():
    """Add asdf-managed emsdk upstream/emscripten directory to PATH when available."""
    try:
        emsdk_path = subprocess.check_output(
            ["asdf", "where", "emsdk"], text=True, stderr=subprocess.DEVNULL
        ).strip()
        emscripten_bin = os.path.join(emsdk_path, "upstream", "emscripten")
        if os.path.isdir(emscripten_bin):
            os.environ["PATH"] = emscripten_bin + os.pathsep + os.environ.get("PATH", "")
    except Exception:
        pass


def resolve_emxx_binary():
    """Locate the em++ compiler across asdf, PATH, and standard Homebrew prefixes."""
    try:
        emsdk_path = subprocess.check_output(
            ["asdf", "where", "emsdk"], text=True, stderr=subprocess.DEVNULL
        ).strip()
        cand = os.path.join(emsdk_path, "upstream", "emscripten", "em++")
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    except Exception:
        pass
    for p in os.environ.get("PATH", "").split(os.pathsep):
        cand = os.path.join(p, "em++")
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    for cand in ("/opt/homebrew/bin/em++", "/usr/local/bin/em++"):
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return shutil.which("em++")


def _build_web_worker_core(target, source, env):
    emxx = resolve_emxx_binary()
    if not emxx:
        print("[SCons] ERROR: 'em++' compiler not found for Web Worker core build.")
        return 1
    out_mjs = str(target[0].abspath)
    os.makedirs(os.path.dirname(out_mjs), exist_ok=True)
    cmd = [
        emxx,
        "-std=c++17",
        "-O2",
        "-I" + Dir("#src/core").abspath,
        "-I" + Dir("#src/web").abspath,
        "-sMODULARIZE=1",
        "-sEXPORT_ES6=1",
        "-sENVIRONMENT=web,worker",
        "-sALLOW_MEMORY_GROWTH=1",
        "-sEXPORTED_RUNTIME_METHODS=['HEAPU8','HEAPF32']",
    ] + [str(s.abspath) for s in source] + ["-o", out_mjs]
    sub_env = os.environ.copy()
    em_cache_dir = Dir("#build/em_cache").abspath
    os.makedirs(em_cache_dir, exist_ok=True)
    sub_env.setdefault("EM_CACHE", em_cache_dir)
    print(f"[SCons] Compiling Web Worker WASM core: {' '.join(cmd)}")
    proc = subprocess.run(cmd, env=sub_env)
    return proc.returncode


def _stage_web_ort_assets(target, source, env):
    proc = subprocess.run(["bash", File("#scripts/setup_web_ort.sh").abspath])
    return proc.returncode


def register_web_worker_targets(env):
    """Register web/worker targets for the standalone WASM worker, JS bridges, and ORT assets."""
    worker_core_sources = list(Glob("src/core/*.cpp")) + [File("src/web/gaze_worker_core.cpp")]
    worker_core_targets = env.Command(
        [
            "project/addons/godot-gaze/bin/web/gaze_worker_core.mjs",
            "project/addons/godot-gaze/bin/web/gaze_worker_core.wasm",
        ],
        worker_core_sources,
        Action(_build_web_worker_core, "Building Web Worker WASM core"),
    )
    bridge_js_target = env.Command(
        "project/addons/godot-gaze/bin/web/gaze_bridge.js",
        "src/web/gaze_bridge.js",
        Copy("$TARGET", "$SOURCE"),
    )
    worker_js_target = env.Command(
        "project/addons/godot-gaze/bin/web/gaze_worker.js",
        "src/web/gaze_worker.js",
        Copy("$TARGET", "$SOURCE"),
    )
    web_ort_targets = env.Command(
        [
            "project/addons/godot-gaze/bin/web/ort/ort.wasm.min.mjs",
            "project/addons/godot-gaze/bin/web/ort/ort-wasm-simd-threaded.mjs",
            "project/addons/godot-gaze/bin/web/ort/ort-wasm-simd-threaded.wasm",
        ],
        ["scripts/setup_web_ort.sh"],
        Action(_stage_web_ort_assets, "Staging self-hosted onnxruntime-web assets"),
    )
    return [worker_core_targets, bridge_js_target, worker_js_target, web_ort_targets]

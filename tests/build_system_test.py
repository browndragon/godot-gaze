"""Red-Green-Refactor tests for SConstruct build configuration, versioning, and release packaging."""

from pathlib import Path
import shutil
import subprocess
import sys
import zipfile


REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))


def _scons_bin() -> str:
    return shutil.which("scons") or "scons"


def test_scons_respects_explicit_j1():
    proc = subprocess.run(
        [_scons_bin(), "-n", "-j", "1", "tests/style"],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
    )
    assert proc.returncode == 0, proc.stderr
    assert "setting -j to" not in proc.stdout


def test_scons_rejects_deprecated_javascript_platform():
    proc = subprocess.run(
        [_scons_bin(), "-n", "platform=javascript"],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
    )
    assert proc.returncode != 0


def test_scons_rejects_deprecated_editor_target():
    proc = subprocess.run(
        [_scons_bin(), "-n", "target=editor"],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
    )
    assert proc.returncode != 0


def test_platform_config_module_and_version_source():
    from tools.scons import platform_config

    assert "javascript" not in platform_config.SUPPORTED_PLATFORMS
    assert "web" in platform_config.SUPPORTED_PLATFORMS
    assert "editor" not in platform_config.SUPPORTED_TARGETS
    assert platform_config.SUPPORTED_TARGETS == ("template_debug", "template_release")

    assert platform_config.should_auto_set_jobs(["scons", "-j", "1"]) is False
    assert platform_config.should_auto_set_jobs(["scons", "-j1"]) is False
    assert platform_config.should_auto_set_jobs(["scons", "--jobs=1"]) is False
    assert platform_config.should_auto_set_jobs(["scons", "--jobs", "2"]) is False
    assert platform_config.should_auto_set_jobs(["scons", "tests"]) is True

    version = platform_config.read_plugin_version(str(REPO_ROOT / "project" / "addons" / "godot-gaze" / "plugin.cfg"))
    assert version
    assert version == "0.1.0" or len(version.split(".")) >= 2

    assert platform_config.target_library_path("web", "template_debug", "wasm32", threads=False) == (
        "project/addons/godot-gaze/bin/gaze.web.template_debug.wasm"
    )
    assert platform_config.target_library_path("web", "template_release", "wasm32", threads=True) == (
        "project/addons/godot-gaze/bin/gaze.web.template_release.threads.wasm"
    )


def test_onnxruntime_non_macos_preserves_macos_dylib(tmp_path):
    from tools.scons import onnxruntime

    bin_dir = tmp_path / "project" / "addons" / "godot-gaze" / "bin"
    bin_dir.mkdir(parents=True)
    macos_dylib = bin_dir / "libonnxruntime.dylib"
    macos_dylib.write_bytes(b"fake-macos-ort")

    other_ort_dir = tmp_path / "build" / "ort" / "android_arm64"
    onnxruntime.ensure_ort_build_dir(str(other_ort_dir))

    assert other_ort_dir.is_dir()
    assert macos_dylib.exists()
    assert macos_dylib.read_bytes() == b"fake-macos-ort"


def test_atomic_stage_file_preserves_existing_inode_on_replacement(tmp_path):
    from tools.scons import onnxruntime

    src = tmp_path / "src.so"
    dst = tmp_path / "dst.so"
    src.write_bytes(b"new-ort-payload")
    dst.write_bytes(b"old-ort-payload")

    if sys.platform == "win32":
        onnxruntime._atomic_stage_file(str(src), str(dst), post_hook=lambda p: Path(p).write_bytes(b"patched-ort"))
    else:
        with open(dst, "rb") as open_handle:
            onnxruntime._atomic_stage_file(str(src), str(dst), post_hook=lambda p: Path(p).write_bytes(b"patched-ort"))
            assert open_handle.read() == b"old-ort-payload"

    assert dst.read_bytes() == b"patched-ort"
    assert not any(tmp_path.glob("dst.so.tmp.*"))


def test_setup_onnxruntime_no_exec_does_not_touch_files(tmp_path, monkeypatch):
    from tools.scons import onnxruntime

    monkeypatch.chdir(tmp_path)
    ort_dir = tmp_path / "build" / "ort" / "linux_x86_64" / "MinSizeRel"
    ort_dir.mkdir(parents=True)
    src_ort = ort_dir / "libonnxruntime.so"
    src_ort.write_bytes(b"fresh-ort")

    bin_dir = tmp_path / "project" / "addons" / "godot-gaze" / "bin"
    bin_dir.mkdir(parents=True)
    dst_ort = bin_dir / "libonnxruntime.so"
    dst_ort.write_bytes(b"staged-ort")

    class _MockEnv(dict):
        def Append(self, **kwargs):
            for k, v in kwargs.items():
                self.setdefault(k, []).extend(v)

        def GetOption(self, name):
            return name == "no_exec"

    env = _MockEnv(platform="linux", arch="x86_64", target="template_debug", ENV={"PATH": ""})
    onnxruntime.setup_onnxruntime(env)

    assert dst_ort.read_bytes() == b"staged-ort"
    assert any("rpath" in flag for flag in env.get("LINKFLAGS", []))


def _create_mock_addon(tmp_path: Path) -> Path:
    addon_dir = tmp_path / "project" / "addons" / "godot-gaze"
    bin_dir = addon_dir / "bin"
    models_dir = addon_dir / "models"
    tests_dir = addon_dir / "tests"
    tools_dir = addon_dir / "tools"
    for d in (bin_dir, models_dir, tests_dir, tools_dir):
        d.mkdir(parents=True, exist_ok=True)

    (addon_dir / "plugin.cfg").write_text('[plugin]\nname="Godot Gaze"\nversion="0.1.0"\n', encoding="utf-8")
    shutil.copy2(REPO_ROOT / "project" / "addons" / "godot-gaze" / "gaze.gdextension", addon_dir / "gaze.gdextension")
    (tests_dir / "dummy_test.gd").write_text("extends Node\n", encoding="utf-8")
    (tools_dir / "dummy_tool.gd").write_text("extends Node\n", encoding="utf-8")

    # Stage canonical models
    for name in (
        "face_detection_yunet_2023mar.ort",
        "facial-landmarks-35-adas-0002.ort",
        "gaze-estimation-adas-0002.ort",
        "open_closed_eye.ort",
        "required_operators.config",
    ):
        (models_dir / name).write_bytes(b"model-data")

    # Stage all files declared in gaze.gdextension + web assets
    from scripts import package_release

    gdext = package_release.parse_gdextension(addon_dir / "gaze.gdextension")
    for entries in (gdext["libraries"], gdext["dependencies"]):
        for res_path in entries:
            rel = res_path.removeprefix("res://addons/godot-gaze/")
            p = addon_dir / rel
            if rel.endswith(".xcframework"):
                p.mkdir(parents=True, exist_ok=True)
                (p / "Info.plist").write_text("<plist/>", encoding="utf-8")
                (p / "ios-arm64-simulator").mkdir(parents=True, exist_ok=True)
                (p / "ios-arm64-simulator" / "libmock.a").write_bytes(b"slice")
            else:
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(b"binary-data")

    for web_asset in package_release.WEB_RUNTIME_ASSETS:
        p = addon_dir / web_asset
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b"web-asset")

    return addon_dir


def test_verify_release_package_catches_errors_and_passes_valid_layout(tmp_path):
    from scripts import package_release

    addon_dir = _create_mock_addon(tmp_path)
    package_release.verify_addon_layout(addon_dir, "all")

    # Missing required binary must fail
    macos_lib = addon_dir / "bin" / "libgaze.macos.template_debug.dylib"
    macos_lib.unlink()
    try:
        package_release.verify_addon_layout(addon_dir, "macos")
        assert False, "Expected ValueError for missing macOS library"
    except ValueError:
        pass
    macos_lib.write_bytes(b"binary-data")

    # Stale .onnx model must fail
    stale_onnx = addon_dir / "models" / "stale.onnx"
    stale_onnx.write_bytes(b"onnx")
    try:
        package_release.verify_addon_layout(addon_dir, "macos")
        assert False, "Expected ValueError for stale .onnx model"
    except ValueError:
        pass
    stale_onnx.unlink()

    # Leaked bare static archive in bin/ must fail
    bare_a = addon_dir / "bin" / "libgaze.ios.template_debug.arm64.a"
    bare_a.write_bytes(b"archive")
    try:
        package_release.verify_addon_layout(addon_dir, "ios")
        assert False, "Expected ValueError for leaked bare .a archive"
    except ValueError:
        pass
    bare_a.unlink()

    # Zip packaging produces platform-specific and all archives cleanly without tests/ or tools/
    out_dir = tmp_path / "zips"
    produced = package_release.build_release_zips(addon_dir, out_dir, ["macos", "web", "all"])
    assert (out_dir / "godot-gaze-macos.zip") in produced
    assert (out_dir / "godot-gaze-web.zip") in produced
    assert (out_dir / "godot-gaze-all.zip") in produced

    with zipfile.ZipFile(out_dir / "godot-gaze-macos.zip") as zf:
        names = zf.namelist()
        assert "addons/godot-gaze/bin/libgaze.macos.template_debug.dylib" in names
        assert not any("bin/web/" in n or ".dll" in n or ".so" in n for n in names)
        assert not any("/tests/" in n or "/tools/" in n for n in names)

    with zipfile.ZipFile(out_dir / "godot-gaze-web.zip") as zf:
        names = zf.namelist()
        assert "addons/godot-gaze/bin/gaze.web.template_debug.wasm" in names
        assert "addons/godot-gaze/bin/web/gaze_worker.js" in names
        assert not any(".dylib" in n or ".dll" in n for n in names)


def test_models_directory_pruned_to_canonical_assets():
    models_dir = REPO_ROOT / "project" / "addons" / "godot-gaze" / "models"
    actual = {p.name for p in models_dir.iterdir()}
    expected = {
        "face_detection_yunet_2023mar.ort",
        "facial-landmarks-35-adas-0002.ort",
        "gaze-estimation-adas-0002.ort",
        "open_closed_eye.ort",
        "required_operators.config",
    }
    assert actual == expected


def test_sconsign_path_isolated_per_variant():
    from tools.scons import platform_config

    mac_dbg = platform_config.sconsign_path("macos", "template_debug", "arm64")
    mac_rel = platform_config.sconsign_path("macos", "template_release", "arm64")
    linux_arm = platform_config.sconsign_path("linux", "template_debug", "arm64")
    ios_dev = platform_config.sconsign_path("ios", "template_debug", "arm64", ios_simulator=False)
    ios_sim = platform_config.sconsign_path("ios", "template_debug", "arm64", ios_simulator=True)
    web_no = platform_config.sconsign_path("web", "template_debug", "wasm32", threads=False)
    web_yes = platform_config.sconsign_path("web", "template_debug", "wasm32", threads=True)

    paths = [mac_dbg, mac_rel, linux_arm, ios_dev, ios_sim, web_no, web_yes]
    assert len(set(paths)) == len(paths)
    for p in paths:
        assert p.startswith("build/sconsign/") or p.startswith("build\\sconsign\\")


def test_testing_common_e2e_log_assertions():
    import pytest
    from tools.testing import common

    valid_log = "\n".join([
        "[DisplayRuntime] driver=Android screen_px=(2400, 1080)",
        "PASS: Non-headless GazeDisplayServer runtime metrics verified on driver Android.",
        "ALL Headless Integration & E2E tests have passed successfully!",
    ])
    common.assert_e2e_log(
        valid_log,
        expected_driver="Android",
        require_display_runtime=True,
        forbidden_markers=("GazeDisplayServerAndroid_RuntimeMissing",),
    )

    with pytest.raises(ValueError):
        common.assert_e2e_log("PASS: something", expected_driver="Android")

    with pytest.raises(ValueError):
        common.assert_e2e_log(
            valid_log + "\nFAIL: assertion failed",
            expected_driver="Android",
        )

    with pytest.raises(ValueError):
        common.assert_e2e_log(
            valid_log + "\nFATAL: crash",
            expected_driver="Android",
        )

    with pytest.raises(ValueError):
        common.assert_e2e_log(
            valid_log + "\nGazeDisplayServerAndroid_RuntimeMissing",
            expected_driver="Android",
            forbidden_markers=("GazeDisplayServerAndroid_RuntimeMissing",),
        )

    with pytest.raises(ValueError):
        common.assert_e2e_log(
            "ALL Headless Integration & E2E tests have passed successfully!",
            expected_driver="Android",
            require_display_runtime=True,
        )


def test_testing_common_stage_test_resources(tmp_path):
    from tools.testing import common

    resources_dir = tmp_path / "tests" / "resources"
    resources_dir.mkdir(parents=True)
    (resources_dir / "face_a.jpg").write_bytes(b"jpg-a")
    (resources_dir / "face_b.jpg").write_bytes(b"jpg-b")
    (resources_dir / "ignore.txt").write_text("not-a-jpg", encoding="utf-8")

    staged_dir = tmp_path / "project" / "test_resources"
    staged_dir.mkdir(parents=True)
    (staged_dir / "stale_old.jpg").write_bytes(b"stale")

    staged = common.stage_test_resources(repo_root=tmp_path)
    staged_names = sorted(p.name for p in staged)
    assert staged_names == ["face_a.jpg", "face_b.jpg"]
    assert sorted(p.name for p in staged_dir.iterdir()) == ["face_a.jpg", "face_b.jpg"]
    assert (staged_dir / "face_a.jpg").read_bytes() == b"jpg-a"


def test_scons_test_target_hierarchy_and_log_paths():
    canonical_targets = [
        "tests",
        "tests/godot/overlay",
        "tests/godot/movies",
        "tests/godot/windowed",
        "tests/web",
        "tests/web/sidecar",
        "tests/web/godot",
        "tests/android",
        "tests/android/godot",
        "tests/ios",
        "tests/ios/native",
        "tests/ios/export",
        "tests/ios/godot",
        "tests/linux",
        "tests/linux/native",
        "tests/linux/godot",
        "tests/cross",
        "tests/all",
    ]
    for target in canonical_targets:
        proc = subprocess.run(
            [_scons_bin(), "-n", target],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
        )
        assert proc.returncode == 0, f"scons -n {target} failed:\n{proc.stderr}\n{proc.stdout}"
        stdout_norm = proc.stdout.replace("\\", "/")
        assert "tests/build/tests/logs/" not in stdout_norm, (
            f"Misplaced tests/build/tests/logs/ path found for {target}:\n{proc.stdout}"
        )
        assert "build/tests/logs/" in stdout_norm, (
            f"Expected build/tests/logs/ path missing for {target}:\n{proc.stdout}"
        )

    for legacy_target in ("tests/android_managed", "tests/godot_movies"):
        proc = subprocess.run(
            [_scons_bin(), "-n", legacy_target],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
        )
        assert proc.returncode != 0, f"Removed legacy target {legacy_target} unexpectedly succeeded"


def test_no_legacy_platform_test_shell_scripts():
    retired = (
        "export_web_test.sh",
        "export_android_test.sh",
        "export_ios_test.sh",
        "run_android.sh",
        "run_android_tests.sh",
        "run_android_tests_managed.sh",
        "run_ios.sh",
        "run_linux_container_tests.sh",
    )
    scripts_dir = REPO_ROOT / "scripts"
    for name in retired:
        assert not (scripts_dir / name).exists(), f"Retired script still exists: {scripts_dir / name}"


def test_classref_contains_only_registered_gdclasses():
    import re

    gdclasses: set[str] = set()
    for header_dir in (REPO_ROOT / "src" / "godot", REPO_ROOT / "src" / "web"):
        for header in header_dir.glob("*.hpp"):
            text = header.read_text(encoding="utf-8")
            for m in re.finditer(r"GDCLASS\(\s*([A-Za-z0-9_]+)\s*,", text):
                gdclasses.add(m.group(1))

    classref_dir = REPO_ROOT / "project" / "docs" / "classref"
    xml_names = {p.stem for p in classref_dir.glob("*.xml")}
    assert xml_names, "Expected generated classref XML files"
    leaked = sorted(xml_names - gdclasses)
    assert not leaked, f"Internal non-GDCLASS XML files leaked into classref: {leaked}"


def test_sources_ssot_isolates_platforms():
    from tools.scons import sources

    for plat in ("macos", "ios", "linux", "windows", "android", "web"):
        cpp_with_godot = sources.cpppath_for_platform(plat, include_godot=True)
        cpp_core = sources.cpppath_for_platform(plat, include_godot=False)
        assert "#src/godot" in cpp_with_godot
        assert "#src/godot" not in cpp_core
        for other_plat, other_dirs in sources.PLATFORM_INCLUDE_DIRS.items():
            if other_plat == plat:
                for d in other_dirs:
                    assert d in cpp_with_godot
            else:
                for d in other_dirs:
                    if d not in sources.PLATFORM_INCLUDE_DIRS[plat]:
                        assert d not in cpp_with_godot, f"{d} leaked into {plat} CPPPATH"

    assert "src/apple/avf_camera.mm" in sources.platform_core_sources("macos", REPO_ROOT)
    assert "src/macos/avf_device_macos.mm" in sources.platform_core_sources("macos", REPO_ROOT)
    assert "src/ios/avf_device_ios.mm" not in sources.platform_core_sources("macos", REPO_ROOT)
    assert "src/ios/avf_device_ios.mm" in sources.platform_core_sources("ios", REPO_ROOT)
    assert "src/macos/avf_device_macos.mm" not in sources.platform_core_sources("ios", REPO_ROOT)

    assert "src/native/platform_ort_default.cpp" in sources.native_sources("macos", REPO_ROOT)
    assert "src/native/platform_ort_default.cpp" not in sources.native_sources("android", REPO_ROOT)
    assert "src/native/platform_ort_default.cpp" not in sources.native_sources("windows", REPO_ROOT)
    assert "src/android/platform_ort.cpp" in sources.platform_core_sources("android", REPO_ROOT)

    web_godot = sources.godot_sources("web", REPO_ROOT)
    assert "src/web/gaze_worker_core.cpp" not in web_godot
    assert "src/web/web_binding_state.cpp" in web_godot
    assert "src/web/gaze_pipeline_runner_web.cpp" in web_godot
    assert all(not p.endswith("_native.cpp") for p in web_godot)

    mac_godot = sources.godot_sources("macos", REPO_ROOT)
    assert "src/godot/gaze_pipeline_runner_native.cpp" in mac_godot
    assert "src/godot/register_platform_native.cpp" in mac_godot
    assert "src/macos/gaze_display_server_macos.cpp" in mac_godot
    assert all("/web/" not in p for p in mac_godot)


def test_canonical_models_and_dev_assets_exist():
    model_dir = REPO_ROOT / "project" / "addons" / "godot-gaze" / "models"
    assert model_dir.is_dir(), f"Model directory not found: {model_dir}"
    for filename in (
        "face_detection_yunet_2023mar.ort",
        "facial-landmarks-35-adas-0002.ort",
        "open_closed_eye.ort",
        "gaze-estimation-adas-0002.ort",
    ):
        model_path = model_dir / filename
        assert model_path.is_file() and model_path.stat().st_size > 0, f"Missing or empty ORT model: {model_path}"

    dev_model_dir = REPO_ROOT / "test_assets" / "models"
    assert dev_model_dir.is_dir(), f"Dev model directory not found: {dev_model_dir}"
    for filename in ("gaze-estimation-adas-0002.xml", "gaze-estimation-adas-0002.bin"):
        dev_path = dev_model_dir / filename
        assert dev_path.is_file() and dev_path.stat().st_size > 0, f"Missing or empty dev model asset: {dev_path}"


def test_ci_workflow_is_tag_only_release_gate():
    import re

    workflow_path = REPO_ROOT / ".github" / "workflows" / "build.yml"
    text = workflow_path.read_text(encoding="utf-8")

    # Extract top-level `on:` block up to `env:` / `jobs:`
    m = re.search(r"(?ms)^on:\n(.*?)(?=^\S)", text)
    assert m is not None, "Workflow missing top-level 'on:' trigger block"
    on_block = m.group(1)

    assert "pull_request" not in on_block, "Release workflow must not run on pull_request"
    assert "branches:" not in on_block, "Release workflow must not run on branch pushes"
    assert "tags:" in on_block and "'v*'" in on_block, "Release workflow must trigger on v* tag pushes"
    assert "workflow_dispatch:" in on_block, "Release workflow must support workflow_dispatch"

    # Extract `package:` block and verify it gates on all platform release jobs
    pm = re.search(r"(?ms)^  package:\n(.*?)(?=^  \S|\Z)", text)
    assert pm is not None, "Workflow missing 'package' job"
    pkg_block = pm.group(1)
    for required_job in (
        "release-macos",
        "release-linux",
        "release-windows",
        "release-web",
        "release-ios",
        "release-android",
    ):
        assert re.search(rf"(?m)^\s+-\s+{re.escape(required_job)}\s*$", pkg_block), (
            f"'package' job must depend on '{required_job}'"
        )

    mac_match = re.search(r"(?ms)^  release-macos:\n(.*?)(?=^  \S|\Z)", text)
    assert mac_match is not None, "Workflow missing 'release-macos' job"
    mac_block = mac_match.group(1)
    assert "macos.universal.zip" not in mac_block, "release-macos must not fetch removed macos.universal.zip"
    assert "macos.arm64.zip" in mac_block, "release-macos must fetch macos.arm64.zip"
    debug_idx = mac_block.find("target=template_debug")
    release_idx = mac_block.find("target=template_release")
    assert debug_idx != -1 and release_idx != -1, "release-macos must build both debug and release targets"
    assert debug_idx < release_idx, (
        "release-macos must build template_release last so stripped libonnxruntime.dylib is not overwritten"
    )

    ios_match = re.search(r"(?ms)^  release-ios:\n(.*?)(?=^  \S|\Z)", text)
    assert ios_match is not None, "Workflow missing 'release-ios' job"
    ios_block = ios_match.group(1)
    ios_debug_idx = ios_block.find("target=template_debug")
    ios_release_idx = ios_block.find("target=template_release")
    assert ios_debug_idx != -1 and ios_release_idx != -1, "release-ios must build both debug and release targets"
    assert ios_debug_idx < ios_release_idx, "release-ios must build template_release last for stripped onnxruntime.xcframework"
    assert "platform=ios target=template_debug ios_simulator=yes arch=arm64 tests/ios/native" in ios_block, (
        "release-ios must invoke tests/ios/native with platform=ios so SCons does not build macOS ORT"
    )

    web_match = re.search(r"(?ms)^  release-web:\n(.*?)(?=^  \S|\Z)", text)
    assert web_match is not None and "threads=yes" not in web_match.group(1), (
        "release-web must omit threads=yes builds from release artifacts"
    )
    assert re.search(r"(?ms)^\s+needs:\n(?:\s+-\s+\S+\n)*\s+-\s+release-linux\b", web_match.group(1)), (
        "release-web must depend on release-linux for host export library"
    )
    android_match = re.search(r"(?ms)^  release-android:\n(.*?)(?=^  \S|\Z)", text)
    assert android_match is not None and "x86_64" not in android_match.group(1), (
        "release-android must omit x86_64 builds from release artifacts"
    )

    gdext_text = (REPO_ROOT / "project" / "addons" / "godot-gaze" / "gaze.gdextension").read_text(encoding="utf-8")
    for omitted in ("android.debug.x86_64", "android.release.x86_64", "web.debug.wasm32.threads", "web.release.wasm32.threads"):
        assert omitted not in gdext_text, f"Trimmed variant '{omitted}' must be removed from gaze.gdextension"


def test_ci_workflow_uses_node24_actions():
    workflow_path = REPO_ROOT / ".github" / "workflows" / "build.yml"
    text = workflow_path.read_text(encoding="utf-8")

    deprecated_pins = (
        "actions/checkout@v4",
        "actions/setup-python@v5",
        "actions/setup-node@v4",
        "actions/cache@v4",
        "actions/cache/restore@v4",
        "actions/cache/save@v4",
        "actions/upload-artifact@v4",
        "actions/download-artifact@v4",
        "mymindstorm/setup-emsdk@v14",
        "softprops/action-gh-release@v2",
    )
    for pin in deprecated_pins:
        assert pin not in text, f"Deprecated Node 20 action pin found in build.yml: {pin}"

    required_pins = (
        "actions/checkout@v7",
        "actions/setup-python@v7",
        "actions/setup-node@v7",
        "actions/cache@v6",
        "actions/cache/restore@v6",
        "actions/cache/save@v6",
        "actions/upload-artifact@v7",
        "actions/download-artifact@v8",
        "emscripten-core/setup-emsdk@v15",
        "softprops/action-gh-release@v3",
    )
    for pin in required_pins:
        assert pin in text, f"Expected Node 24 action pin missing from build.yml: {pin}"

    assert "node-version: '20'" not in text, "release-web must not pin deprecated Node 20"
    assert "node-version: '24'" in text, "release-web must pin Node 24"




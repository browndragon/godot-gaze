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

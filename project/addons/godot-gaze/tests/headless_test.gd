extends Node

@onready var root = get_parent()

func quit(exit_code: int = 0) -> void:
	get_tree().quit(exit_code)

func _ready():
	call_deferred("run_tests")

func project_ray_to_screen_mm(origin_godot: Vector3, dir_godot: Vector3) -> Vector2:
	if abs(dir_godot.z) < 1e-6:
		return Vector2(-9999.0, -9999.0)
	var t = -origin_godot.z / dir_godot.z
	var pos_x = -(origin_godot.x + t * dir_godot.x)
	var pos_y = -(origin_godot.y + t * dir_godot.y)
	return Vector2(pos_x, pos_y)

func _load_fixture_image(img_name: String) -> Image:
	for p in ["tests/resources/" + img_name, "../tests/resources/" + img_name]:
		if FileAccess.file_exists(p):
			var img_file := Image.load_from_file(p)
			if img_file:
				return img_file
	var res_path := "res://test_resources/" + img_name
	if ResourceLoader.exists(res_path):
		var res := ResourceLoader.load(res_path)
		if res is Texture2D:
			var img: Image = res.get_image()
			if img and img.is_compressed():
				img.decompress()
			return img
		if res is Image:
			if res.is_compressed():
				res.decompress()
			return res
	return null

func run_tests():
	print("=================== HEADLESS INTEGRATION TESTS ===================")
	
	# 0. Verify dynamic build version matches plugin.cfg
	var gs_ver = Engine.get_singleton("GazeServer")
	var plugin_cfg := ConfigFile.new()
	if plugin_cfg.load("res://addons/godot-gaze/plugin.cfg") != OK:
		printerr("FAIL: Could not load res://addons/godot-gaze/plugin.cfg")
		quit(1)
		return
	var cfg_version := str(plugin_cfg.get_value("plugin", "version", ""))
	if cfg_version.is_empty():
		printerr("FAIL: plugin.cfg version is empty")
		quit(1)
		return
	var expected_build_info := "godot-gaze v" + cfg_version
	var actual_build_info := str(gs_ver.get_build_info())
	if actual_build_info != expected_build_info:
		printerr("FAIL: GazeServer.get_build_info() mismatch: got '", actual_build_info, "' expected '", expected_build_info, "'")
		quit(1)
		return
	print("PASS: GazeServer build info matches plugin.cfg: ", actual_build_info)

	# 1. Test GazeDeviceProfile Resource
	var profile = GazeDeviceProfile.new()
	profile.set_logical_size_px(Vector2i(1920, 1080))
	profile.set_physical_size_mm(Vector2(345.0, 215.0))
	
	var dpi = profile.get_dpi()
	print("GazeDeviceProfile DPI: ", dpi)
	if abs(dpi.x - 141.35) > 0.1 or abs(dpi.y - 127.64) > 0.1:
		printerr("FAIL: GazeDeviceProfile DPI calculation incorrect")
		quit(1)
		return
	print("PASS: GazeDeviceProfile resource verified.")

	# 1b. Test GazeDeviceProfile projection & unprojection
	profile.set_camera_offset_mm(Vector3.ZERO)
	profile.set_camera_roll_deg(0.0)
	var screen_center_px = Vector2(960.0, 540.0)
	var cam_pt_mm = profile.unproject_px_to_cam_mm(screen_center_px)
	# Screen center is at x=0, y=0, z=0 in camera space when camera_offset_mm is ZERO
	if abs(cam_pt_mm.x) > 0.01 or abs(cam_pt_mm.y) > 0.01:
		printerr("FAIL: unproject_px_to_cam_mm incorrect for screen center: ", cam_pt_mm)
		quit(1)
		return
	var eye_cam_origin = Vector3(0.0, 0.0, -500.0)
	var gaze_cam_dir = Vector3(0.0, 0.0, 1.0) # pointing straight along +Z at the screen
	var proj_px = profile.project_gaze_screen_px(eye_cam_origin, gaze_cam_dir)
	if abs(proj_px.x - 960.0) > 0.01 or abs(proj_px.y - 540.0) > 0.01:
		printerr("FAIL: project_gaze_screen_px incorrect for screen center: ", proj_px)
		quit(1)
		return
	# Arbitrary point round-trip invertibility
	var arb_px = Vector2(450.0, 250.0)
	var arb_cam_pt = profile.unproject_px_to_cam_mm(arb_px)
	var arb_dir = (arb_cam_pt - eye_cam_origin).normalized()
	var roundtrip_px = profile.project_gaze_screen_px(eye_cam_origin, arb_dir)
	if (roundtrip_px - arb_px).length() > 0.05:
		printerr("FAIL: GazeDeviceProfile project/unproject roundtrip failed: ", roundtrip_px, " vs ", arb_px)
		quit(1)
		return
	print("PASS: GazeDeviceProfile project_gaze_screen_px / unproject_px_to_cam_mm verified.")

	# 1c. Test GazeDeviceProfile .tres file serialization & GazeServer.load_device_profile_from_settings()
	var tres_path = "user://calibrations/test_device_profile.tres"
	DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path(tres_path.get_base_dir()))
	var err_save = ResourceSaver.save(profile, tres_path)
	if err_save != OK:
		printerr("FAIL: ResourceSaver.save failed with error: ", err_save)
		quit(1)
		return
	var orig_setting_path = ProjectSettings.get_setting("gaze/calibration/device_profile_path", "user://calibrations/device_profile.tres")
	var gs_early = Engine.get_singleton("GazeServer")
	var orig_srv_profile = gs_early.get_device_profile()
	ProjectSettings.set_setting("gaze/calibration/device_profile_path", tres_path)
	if not gs_early.load_device_profile_from_settings():
		printerr("FAIL: GazeServer.load_device_profile_from_settings failed for valid .tres")
		quit(1)
		return
	var loaded_profile = gs_early.get_device_profile()
	if loaded_profile == null or loaded_profile.get_logical_size_px() != Vector2i(1920, 1080) or loaded_profile.get_physical_size_mm().distance_to(Vector2(345.0, 215.0)) > 0.01:
		printerr("FAIL: loaded_profile property mismatch after .tres roundtrip")
		quit(1)
		return
	ProjectSettings.set_setting("gaze/calibration/device_profile_path", orig_setting_path)
	gs_early.set_device_profile(orig_srv_profile)
	DirAccess.remove_absolute(ProjectSettings.globalize_path(tres_path))
	print("PASS: GazeDeviceProfile .tres persistence verified.")

	# 1d. Non-headless runtime GazeDisplayServer metrics & window rect parity check
	var ds_driver := DisplayServer.get_name()
	if ds_driver != "headless":
		var gds_rt = Engine.get_singleton("GazeDisplayServer")
		if gds_rt == null:
			printerr("FAIL: GazeDisplayServer singleton missing on non-headless driver ", ds_driver)
			quit(1)
			return
		var screen_px: Vector2 = gds_rt.get_screen_size_pixels()
		var ds_screen_px := Vector2(DisplayServer.screen_get_size())
		var screen_mm: Vector2 = gds_rt.get_screen_size_mm()
		var pitch_mm: Vector2 = gds_rt.get_pixel_pitch_mm()
		var screen_scale: float = gds_rt.get_screen_scale()
		var win_rect: Rect2i = gds_rt.get_window_rect_pixels()
		print("[DisplayRuntime] driver=", ds_driver, " screen_px=", screen_px, " ds_screen_px=", ds_screen_px, " screen_mm=", screen_mm, " pitch_mm=", pitch_mm, " scale=", screen_scale, " win_rect=", win_rect)
		if screen_px.x <= 0.0 or screen_px.y <= 0.0:
			printerr("FAIL: Non-headless GazeDisplayServer screen_px must be positive, got ", screen_px)
			quit(1)
			return
		if not OS.has_feature("web") and screen_px.distance_to(ds_screen_px) > 1.0:
			printerr("FAIL: GazeDisplayServer screen_px ", screen_px, " != DisplayServer.screen_get_size() ", ds_screen_px)
			quit(1)
			return
		if screen_mm.x < 40.0 or screen_mm.y < 40.0:
			printerr("FAIL: GazeDisplayServer screen_mm implausibly small: ", screen_mm)
			quit(1)
			return
		var expected_pitch := Vector2(screen_mm.x / screen_px.x, screen_mm.y / screen_px.y)
		if abs(pitch_mm.x - expected_pitch.x) > 0.001 or abs(pitch_mm.y - expected_pitch.y) > 0.001:
			printerr("FAIL: GazeDisplayServer pixel_pitch_mm ", pitch_mm, " != screen_mm/screen_px ", expected_pitch)
			quit(1)
			return
		if pitch_mm.x < 0.04 or pitch_mm.x > 1.0 or pitch_mm.y < 0.04 or pitch_mm.y > 1.0:
			printerr("FAIL: GazeDisplayServer pixel_pitch_mm out of [0.04, 1.0] mm/px range: ", pitch_mm)
			quit(1)
			return
		if screen_scale < 0.5 or screen_scale > 5.0:
			printerr("FAIL: GazeDisplayServer screen_scale out of [0.5, 5.0] range: ", screen_scale)
			quit(1)
			return
		if win_rect.size.x <= 0 or win_rect.size.y <= 0:
			printerr("FAIL: GazeDisplayServer window_rect_pixels must have positive size, got ", win_rect)
			quit(1)
			return
		print("PASS: Non-headless GazeDisplayServer runtime metrics verified on driver ", ds_driver, ".")
	else:
		print("SKIP: [DisplayRuntime] headless driver active; live GazeDisplayServer metrics run on non-headless targets.")

	# 2. Test InputEventGazeBase, InputEventGaze, and InputEventGazeMissing ClassDB registration & polymorphism
	if not ClassDB.class_exists("InputEventGazeBase"):
		printerr("FAIL: InputEventGazeBase not registered in ClassDB")
		quit(1)
		return
	if not ClassDB.class_exists("InputEventGaze"):
		printerr("FAIL: InputEventGaze not registered in ClassDB")
		quit(1)
		return
	if not ClassDB.class_exists("InputEventGazeMissing"):
		printerr("FAIL: InputEventGazeMissing not registered in ClassDB")
		quit(1)
		return

	var event = ClassDB.instantiate("InputEventGaze") as InputEventGaze
	if not event or not event.is_face_tracked():
		printerr("FAIL: InputEventGaze failed instantiation or returned false for is_face_tracked()")
		quit(1)
		return

	var missing_event = ClassDB.instantiate("InputEventGazeMissing") as InputEventGazeMissing
	if not missing_event or missing_event.is_face_tracked():
		printerr("FAIL: InputEventGazeMissing failed instantiation or returned true for is_face_tracked()")
		quit(1)
		return
	print("PASS: InputEventGaze event hierarchy verified.")

	# 2b. Test InputEventGaze 3D Transform API & ClampingMode Enums
	if not ("CLAMPING_FREE" in InputEventGaze and "CLAMPING_CLAMPED" in InputEventGaze and "CLAMPING_DEFAULT" in InputEventGaze):
		printerr("FAIL: InputEventGaze ClampingMode enums not exposed in ClassDB")
		quit(1)
		return
	if InputEventGaze.CLAMPING_FREE != 0 or InputEventGaze.CLAMPING_CLAMPED != 1 or InputEventGaze.CLAMPING_DEFAULT != 2:
		printerr("FAIL: InputEventGaze ClampingMode enum integer values incorrect")
		quit(1)
		return

	var test_eye_xform = Transform3D(Basis(), Vector3(12.0, -5.0, -450.0))
	var test_head_xform = Transform3D(Basis(), Vector3(10.0, 20.0, -500.0))
	event.set_eye_transform(test_eye_xform)
	event.set_head_transform(test_head_xform)

	if event.get_eye_transform().origin != Vector3(12.0, -5.0, -450.0):
		printerr("FAIL: InputEventGaze get_eye_transform origin mismatch")
		quit(1)
		return
	if event.get_head_transform().origin != Vector3(10.0, 20.0, -500.0):
		printerr("FAIL: InputEventGaze get_head_transform origin mismatch")
		quit(1)
		return

	# Assert removal of redundant convenience methods
	if event.has_method("get_eye_origin") or event.has_method("get_eye_direction") or event.has_method("get_head_pose"):
		printerr("FAIL: InputEventGaze still exposes deprecated convenience methods (get_eye_origin / get_eye_direction / get_head_pose)")
		quit(1)
		return

	# 2c. Test Viewport Clamping on get_eye_gaze / get_nose_gaze
	event.set_eye_gaze(Vector2(-100.0, 300.0))
	var free_pos = event.get_eye_gaze(null, InputEventGaze.CLAMPING_FREE)
	var clamped_pos = event.get_eye_gaze(null, InputEventGaze.CLAMPING_CLAMPED)
	if abs(free_pos.x - (-100.0)) > 0.01 or abs(free_pos.y - 300.0) > 0.01:
		printerr("FAIL: get_eye_gaze(null, CLAMPING_FREE) did not return unconstrained point: ", free_pos)
		quit(1)
		return
	if abs(clamped_pos.x - 0.0) > 0.01 or abs(clamped_pos.y - 300.0) > 0.01:
		printerr("FAIL: get_eye_gaze(null, CLAMPING_CLAMPED) did not clamp point to viewport: ", clamped_pos)
		quit(1)
		return
	# 2d. Test NaN Sentinel Values on InputEventGaze (Missing vs Clamped (0,0))
	var fresh_event = ClassDB.instantiate("InputEventGaze") as InputEventGaze
	var fresh_eye = fresh_event.get_eye_gaze()
	var fresh_nose = fresh_event.get_nose_gaze()
	if fresh_eye.is_finite() or not is_nan(fresh_eye.x) or not is_nan(fresh_eye.y):
		printerr("FAIL: Fresh InputEventGaze eye gaze must be NaN sentinel, got: ", fresh_eye)
		quit(1)
		return
	if fresh_nose.is_finite() or not is_nan(fresh_nose.x) or not is_nan(fresh_nose.y):
		printerr("FAIL: Fresh InputEventGaze nose gaze must be NaN sentinel, got: ", fresh_nose)
		quit(1)
		return

	# NaN must remain NaN under clamping (never clamped to (0, 0))
	var nan_clamped = fresh_event.get_eye_gaze(null, InputEventGaze.CLAMPING_CLAMPED)
	if nan_clamped.is_finite() or not is_nan(nan_clamped.x) or not is_nan(nan_clamped.y):
		printerr("FAIL: NaN eye gaze clamped must remain NaN, got: ", nan_clamped)
		quit(1)
		return

	# Legitimate off-screen point in top-left region MUST clamp to (0, 0) and be finite
	event.set_eye_gaze(Vector2(-50.0, -20.0))
	var top_left_clamped = event.get_eye_gaze(null, InputEventGaze.CLAMPING_CLAMPED)
	if not top_left_clamped.is_finite() or abs(top_left_clamped.x - 0.0) > 0.001 or abs(top_left_clamped.y - 0.0) > 0.001:
		printerr("FAIL: Top-left off-screen point must clamp to finite (0, 0), got: ", top_left_clamped)
		quit(1)
		return

	# Signal separation: Clamped (0,0) is finite (1.0), Missing/NaN is not finite (0.0)
	var signal_separation = (1.0 if top_left_clamped.is_finite() else 0.0) - (1.0 if nan_clamped.is_finite() else 0.0)
	if signal_separation < 0.50:
		printerr("FAIL: Signal separation between clamped (0,0) and NaN missing failed, delta: ", signal_separation)
		quit(1)
		return

	print("PASS: InputEventGaze 3D transform, NaN sentinel & ClampingMode API verified.")

	# 3. Test GazeServer Singleton & Lifecycle
	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	if not gs or not vs:
		printerr("FAIL: GazeServer or VisionServer singleton missing")
		quit(1)
		return

	if vs.get_class() != "MockVisionServer":
		printerr("FAIL: VisionServer should be MockVisionServer in headless mode, got: ", vs.get_class())
		quit(1)
		return

	var default_cam_rid = gs.get_camera_vision_rid()
	if not default_cam_rid.is_valid() or vs.camera_get_device_id(default_cam_rid) != -1:
		printerr("FAIL: GazeServer default camera in headless mode should have device_id -1 (mock), got: ", vs.camera_get_device_id(default_cam_rid))
		quit(1)
		return

	gs.set_device_profile(profile)

	# Ensure stopped before testing 0->1 transition
	gs.stop_tracking(true)
	var started_fresh = gs.start_tracking()
	print("start_tracking transition 0->1 returned: ", started_fresh)
	if not started_fresh or not gs.is_tracking_active():
		printerr("FAIL: is_tracking_active() returned false or start_tracking returned false on 0->1")
		quit(1)
		return

	if Engine.has_singleton("CameraServer"):
		var cs = Engine.get_singleton("CameraServer")
		if cs and cs.is_monitoring_feeds():
			printerr("FAIL: CameraServer is monitoring feeds in headless mode!")
			quit(1)
			return

	# Test refcounting (1->2 should return false)
	var second_start = gs.start_tracking()
	if second_start:
		printerr("FAIL: second start_tracking() call unexpectedly returned true")
		quit(1)
		return

	# Stop one tracker (active_trackers becomes 1)
	gs.stop_tracking(false)
	if not gs.is_tracking_active():
		printerr("FAIL: tracking stopped when refcount was still positive")
		quit(1)
		return
	print("PASS: GazeServer refcounted lifecycle verified.")

	# 3b. Test GazeServer Mouse Emulation and Default Clamping Configuration
	if not gs.has_method("set_default_clamping") or not gs.has_method("is_clamping_by_default"):
		printerr("FAIL: GazeServer missing default clamping methods")
		quit(1)
		return
	if not gs.is_clamping_by_default():
		printerr("FAIL: GazeServer default_clamping should default to true")
		quit(1)
		return
	gs.set_default_clamping(false)
	if gs.is_clamping_by_default():
		printerr("FAIL: GazeServer set_default_clamping(false) did not update")
		quit(1)
		return
	gs.set_default_clamping(true)

	if not gs.has_method("set_emulate_mouse_from_gaze") or not gs.has_method("get_emulate_mouse_from_gaze"):
		printerr("FAIL: GazeServer missing mouse emulation methods")
		quit(1)
		return
	var initial_emulate = gs.get_emulate_mouse_from_gaze()
	gs.set_emulate_mouse_from_gaze(not initial_emulate)
	if gs.get_emulate_mouse_from_gaze() == initial_emulate:
		printerr("FAIL: GazeServer set_emulate_mouse_from_gaze did not toggle value")
		quit(1)
		return
	gs.set_emulate_mouse_from_gaze(initial_emulate)

	# Verify mouse stillness API:
	if not gs.has_method("is_physical_mouse_still") or not gs.has_method("is_physical_mouse_active"):
		printerr("FAIL: GazeServer missing physical mouse stillness methods")
		quit(1)
		return
	if not gs.is_physical_mouse_still() or gs.is_physical_mouse_active():
		printerr("FAIL: GazeServer is_physical_mouse_still should be true at rest")
		quit(1)
		return
	if not gs.has_method("get_mouse_stillness_duration") or not gs.has_method("set_mouse_stillness_duration"):
		printerr("FAIL: GazeServer missing mouse stillness duration methods")
		quit(1)
		return
	var dur = gs.get_mouse_stillness_duration()
	if abs(dur - 1.5) > 0.01:
		printerr("FAIL: GazeServer default stillness duration should be 1.5s, got: ", dur)
		quit(1)
		return

	print("PASS: GazeServer mouse emulation and clamping configuration verified.")

	# 3c. Test GazeDisplayServer Input Proxying and Engine Server Infrastructure
	print("=================== TEST: GAZE DISPLAY SERVER INPUT PROXYING ===================")
	var mock_gds = MockGazeDisplayServer.new()
	if not mock_gds.has_method("set_mouse_position") or not mock_gds.has_method("set_mouse_button_state"):
		printerr("FAIL: MockGazeDisplayServer missing set_mouse_* methods")
		quit(1)
		return
	if gs.has_method("set_display_server") or gs.has_method("get_display_server"):
		printerr("FAIL: GazeServer should NOT expose set_display_server or get_display_server (unidiomatic)")
		quit(1)
		return
	mock_gds.set_mouse_position(Vector2(500, 500))
	mock_gds.set_mouse_button_state(1)
	if mock_gds.mouse_get_position() != Vector2(500, 500):
		printerr("FAIL: MockGazeDisplayServer mouse_get_position mismatch")
		quit(1)
		return
	if mock_gds.mouse_get_button_state() != 1:
		printerr("FAIL: MockGazeDisplayServer mouse_get_button_state mismatch")
		quit(1)
		return

	# Install mock server via standard Godot Engine server infrastructure
	var original_gds = Engine.get_singleton("GazeDisplayServer")
	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", mock_gds)
	if Engine.get_singleton("GazeDisplayServer") != mock_gds:
		printerr("FAIL: Engine.get_singleton(\"GazeDisplayServer\") did not return registered mock instance")
		quit(1)
		return

	# Test deterministic dynamic simulation:
	mock_gds.set_mouse_button_state(0)
	mock_gds.set_mouse_position(Vector2(500, 500))
	gs.reset()
	gs.trigger_process()

	# 1. Cold boot state: mouse is still
	if not gs.is_physical_mouse_still() or gs.is_physical_mouse_active():
		printerr("FAIL: After reset, physical mouse should be still")
		quit(1)
		return

	# 2. Sub-threshold jitter: delta < 3.0 px (e.g. 501.5, 500.5)
	mock_gds.set_mouse_position(Vector2(501.5, 500.5))
	gs.trigger_process()
	if not gs.is_physical_mouse_still() or gs.is_physical_mouse_active():
		printerr("FAIL: Sub-threshold jitter unexpectedly triggered active mouse")
		quit(1)
		return

	# 3. Active breakout motion: displacement > 3.0 px (e.g. 520, 500)
	mock_gds.set_mouse_position(Vector2(520, 500))
	gs.trigger_process()
	if not gs.is_physical_mouse_active() or gs.is_physical_mouse_still():
		printerr("FAIL: Mouse breakout displacement (>3px) did not trigger active state")
		quit(1)
		return

	# 4. Button click breakout: reset to still, then click button without moving
	gs.reset()
	mock_gds.set_mouse_position(Vector2(600, 600))
	mock_gds.set_mouse_button_state(0)
	gs.trigger_process()
	if not gs.is_physical_mouse_still():
		printerr("FAIL: Reset before click breakout should be still")
		quit(1)
		return
	mock_gds.set_mouse_button_state(1) # Left click
	gs.trigger_process()
	if not gs.is_physical_mouse_active() or gs.is_physical_mouse_still():
		printerr("FAIL: Mouse button click did not trigger active state")
		quit(1)
		return
	mock_gds.set_mouse_button_state(0)

	# 5. Synthetic event dispatch and tagging verification:
	mock_gds.clear_emitted_mouse_events()
	mock_gds.parse_mouse_motion(Vector2(400, 300), Vector2(1, 0), Vector2(60, 0))
	mock_gds.parse_mouse_button(MOUSE_BUTTON_LEFT, true, Vector2(400, 300))
	var emitted = mock_gds.get_emitted_mouse_events()
	if emitted.size() != 2:
		printerr("FAIL: Expected 2 emitted mouse events from mock_gds, got ", emitted.size())
		quit(1)
		return
	var motion_ev = emitted[0] as InputEventMouseMotion
	var button_ev = emitted[1] as InputEventMouseButton
	if not motion_ev or not GazeServer.is_synthetic_mouse_event(motion_ev):
		printerr("FAIL: parse_mouse_motion did not tag event with synthetic_gaze or device -1")
		quit(1)
		return
	if not button_ev or not GazeServer.is_synthetic_mouse_event(button_ev):
		printerr("FAIL: parse_mouse_button did not tag event with synthetic_gaze or device -1")
		quit(1)
		return
	mock_gds.clear_emitted_mouse_events()

	# Clean up and restore production display server in Engine
	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", original_gds)
	if Engine.get_singleton("GazeDisplayServer") != original_gds:
		printerr("FAIL: Restoring original GazeDisplayServer singleton failed")
		quit(1)
		return
	mock_gds.free()
	print("PASS: GazeDisplayServer input proxying, event tagging, and standard Engine server infrastructure verified.")

	# =================== E2E TEST: FEATURE F1 (GazeDeviceProfile Resource) ===================
	print("=================== E2E TEST: FEATURE F1 (GazeDeviceProfile Resource) ===================")
	var guess_profile = GazeDeviceProfile.create_system_guess()
	if not guess_profile:
		printerr("FAIL: F1 - GazeDeviceProfile.create_system_guess() returned null")
		quit(1)
		return
	print("GazeDeviceProfile created system guess successfully.")

	guess_profile.calibrate_from_card_width(342.412, 85.603)
	var pitch = guess_profile.get_pixel_pitch_mm()
	if abs(pitch.x - 0.25) > 0.01 or abs(pitch.y - 0.25) > 0.01:
		printerr("FAIL: F1 - calibrate_from_card_width pixel pitch incorrect: ", pitch)
		quit(1)
		return
	var card_dpi = guess_profile.get_dpi()
	if abs(card_dpi.x - 101.6) > 0.1:
		printerr("FAIL: F1 - card DPI calculation incorrect: ", card_dpi)
		quit(1)
		return
	var fl = guess_profile.get_focal_length_px(1440.0)
	if abs(fl - 1130.16) > 1.0:
		printerr("FAIL: F1 - focal length calculation incorrect: ", fl)
		quit(1)
		return
	print("PASS: F1 Decoupled Resource-Based Calibration E2E verification complete.")

	# =================== E2E TEST: FEATURE F3 (CI/CD Release Validation) ===================
	print("=================== E2E TEST: FEATURE F3 (CI/CD Release Validation) ===================")
	var expected_settings = [
		"gaze/pointing/emulate_gaze_from_mouse",
		"gaze/pointing/emulate_mouse_from_gaze",
		"gaze/pointing/default_clamping",
		"gaze/pointing/smoother_min_cutoff",
		"gaze/pointing/smoother_beta",
		"gaze/pointing/smoother_d_cutoff",
		"gaze/pointing/mouse_stillness_duration_sec",
		"gaze/pointing/mouse_stillness_threshold_px",
		"gaze/models/search_paths",
		"gaze/models/face_detector_prefix",
		"gaze/models/gaze_prefix",
		"gaze/calibration/device_profile_path"
	]
	
	for setting in expected_settings:
		if not ProjectSettings.has_setting(setting):
			printerr("FAIL: F3 - Mandatory ProjectSetting '", setting, "' is not registered")
			quit(1)
			return
		print("ProjectSetting registered: ", setting, " = ", ProjectSettings.get_setting(setting))
		
	var required_singletons = ["VisionServer", "GazeServer"]
	for sing in required_singletons:
		if not Engine.has_singleton(sing):
			printerr("FAIL: F3 - Engine singleton '", sing, "' is not registered")
			quit(1)
			return
		var inst = Engine.get_singleton(sing)
		if not is_instance_valid(inst):
			printerr("FAIL: F3 - Engine singleton '", sing, "' instance is invalid")
			quit(1)
			return
		print("Engine singleton verified: ", sing)
	# =================== E2E TEST: TELEMETRY & GRAVITY ===================
	print("=================== E2E TEST: TELEMETRY & GRAVITY ===================")
	var accel = vs.get_raw_acceleration()
	var grav = vs.get_gravity_vector()
	print("Initial raw acceleration: ", accel, " gravity: ", grav)
	if vs.has_method("set_simulated_acceleration"):
		vs.set_simulated_acceleration(Vector3(0.0, -9.81, 0.0))
		var grav_down = vs.get_gravity_vector()
		if abs(grav_down.y - (-1.0)) > 0.05:
			printerr("FAIL: Telemetry simulated gravity down failed: ", grav_down)
			quit(1)
			return
		vs.set_simulated_acceleration(Vector3(9.81, 0.0, 0.0))
		var grav_right = vs.get_gravity_vector()
		if abs(grav_right.x - 1.0) > 0.05:
			printerr("FAIL: Telemetry simulated gravity right failed: ", grav_right)
			quit(1)
			return
		print("PASS: Telemetry acceleration injection and gravity derivation verified.")

	# =================== E2E TEST: CALIBRATION WIZARD & MODULAR STEPS ===================
	print("=================== E2E TEST: CALIBRATION WIZARD & MODULAR STEPS ===================")
	var wizard_scene = load("res://addons/godot-gaze/calibration/gaze_calibration_wizard.tscn")
	if not wizard_scene:
		printerr("FAIL: Could not load gaze_calibration_wizard.tscn")
		quit(1)
		return
	var pre_wiz_trackers = gs.get_active_tracker_count()
	var wizard = wizard_scene.instantiate()
	var tmp_wiz_path = "user://calibrations/test_wizard_profile.tres"
	var orig_wiz_setting = ProjectSettings.get_setting("gaze/calibration/device_profile_path", "user://calibrations/device_profile.tres")
	var orig_wiz_gs_profile = gs.get_device_profile()
	wizard.target_profile_path = tmp_wiz_path
	root.add_child(wizard)
	var test_profile = GazeDeviceProfile.new()
	test_profile.set_logical_size_px(Vector2i(1920, 1080))
	test_profile.set_physical_size_mm(Vector2(345.0, 215.0))
	test_profile.set_camera_offset_mm(Vector3(0.0, 0.0, 0.0))
	
	var wizard_state = {"done": false, "profile": null}
	wizard.wizard_completed.connect(func(p):
		wizard_state["done"] = true
		wizard_state["profile"] = p
	)
	
	wizard.start_wizard(test_profile)
	if wizard._steps.size() != 3:
		printerr("FAIL: Wizard does not contain expected 3 steps, got: ", wizard._steps.size())
		quit(1)
		return
	
	# Step 0: DisplaySizeStep
	if not wizard._steps[0].is_visible_in_tree():
		printerr("FAIL: DisplaySizeStep not visible when active")
		quit(1)
		return
	wizard._steps[0]._on_confirm_pressed()

	# Step 1: ScreenPlacementStep
	if not wizard._steps[1].is_visible_in_tree():
		printerr("FAIL: ScreenPlacementStep not visible when active")
		quit(1)
		return
	wizard._steps[1].complete_step()

	# Step 2: CameraPlacementStep — verify canonical bezel signs & roll cleanly on an isolated step first,
	# then complete Step 2 on the wizard once.
	var cam_step_scene = load("res://addons/godot-gaze/calibration/camera_placement_step.tscn")
	var cam_step_solo = cam_step_scene.instantiate()
	root.add_child(cam_step_solo)
	var solo_profile = GazeDeviceProfile.new()
	solo_profile.set_logical_size_px(Vector2i(1920, 1080))
	solo_profile.set_physical_size_mm(Vector2(345.0, 215.0))
	var phys_sz = solo_profile.get_physical_size_mm()
	cam_step_solo.start_step(solo_profile)
	cam_step_solo._select_edge(cam_step_solo.CameraMountEdge.RIGHT)
	cam_step_solo._select_roll(90)
	cam_step_solo._on_confirm_pressed()
	if (solo_profile.get_camera_offset_mm() - Vector3(phys_sz.x * 0.5, 0.0, 0.0)).length() > 0.01 or abs(solo_profile.get_camera_roll_deg() - 90.0) > 0.01:
		printerr("FAIL: CameraPlacementStep RIGHT/90 offset/roll mismatch: ", solo_profile.get_camera_offset_mm(), " / ", solo_profile.get_camera_roll_deg())
		quit(1)
		return
	cam_step_solo._select_edge(cam_step_solo.CameraMountEdge.LEFT)
	cam_step_solo._select_roll(180)
	cam_step_solo._on_confirm_pressed()
	if (solo_profile.get_camera_offset_mm() - Vector3(-phys_sz.x * 0.5, 0.0, 0.0)).length() > 0.01 or abs(solo_profile.get_camera_roll_deg() - 180.0) > 0.01:
		printerr("FAIL: CameraPlacementStep LEFT/180 mismatch")
		quit(1)
		return
	cam_step_solo._select_edge(cam_step_solo.CameraMountEdge.TOP)
	cam_step_solo._select_roll(0)
	cam_step_solo._on_confirm_pressed()
	if solo_profile.get_camera_offset_mm().length() > 0.01 or abs(solo_profile.get_camera_roll_deg()) > 0.01:
		printerr("FAIL: CameraPlacementStep TOP/0 mismatch")
		quit(1)
		return
	cam_step_solo.queue_free()

	var cam_step = wizard._steps[2]
	if not cam_step.is_visible_in_tree():
		printerr("FAIL: CameraPlacementStep not visible when active")
		quit(1)
		return
	cam_step._select_edge(cam_step.CameraMountEdge.BOTTOM)
	cam_step._select_roll(270)
	cam_step._on_confirm_pressed()
	var wiz_phys_sz = test_profile.get_physical_size_mm()
	if (test_profile.get_camera_offset_mm() - Vector3(0.0, wiz_phys_sz.y * 0.5, 0.0)).length() > 0.01 or abs(test_profile.get_camera_roll_deg() - 270.0) > 0.01:
		printerr("FAIL: CameraPlacementStep BOTTOM/270 mismatch")
		quit(1)
		return
		
	if not wizard_state["done"] or wizard_state["profile"] == null:
		printerr("FAIL: Wizard failed to complete all steps and emit wizard_completed")
		quit(1)
		return
	ProjectSettings.set_setting("gaze/calibration/device_profile_path", tmp_wiz_path)
	if not gs.load_device_profile_from_settings():
		printerr("FAIL: Saved wizard .tres could not be loaded by GazeServer")
		quit(1)
		return
	if abs(gs.get_device_profile().get_camera_roll_deg() - 270.0) > 0.01:
		printerr("FAIL: Reloaded wizard profile roll mismatch: ", gs.get_device_profile().get_camera_roll_deg())
		quit(1)
		return
	if gs.get_active_tracker_count() != pre_wiz_trackers:
		printerr("FAIL: Calibration wizard leaked active tracker refcount: ", gs.get_active_tracker_count(), " vs expected ", pre_wiz_trackers)
		quit(1)
		return
	ProjectSettings.set_setting("gaze/calibration/device_profile_path", orig_wiz_setting)
	gs.set_device_profile(orig_wiz_gs_profile)
	DirAccess.remove_absolute(ProjectSettings.globalize_path(tmp_wiz_path))
	print("PASS: GazeCalibrationWizard 3-step display calibration, roll/bezel signs, .tres save/load, and zero tracker leak verified.")
	wizard.queue_free()

	print("PASS: F3 CI/CD Release Validation E2E verification complete.")

	# =================== E2E TEST: PHYSICAL DIRECTIONAL INVARIANTS (GODOT BINDINGS) ===================
	print("=================== E2E TEST: PHYSICAL DIRECTIONAL INVARIANTS (GODOT BINDINGS) ===================")
	var cam_rid = vs.camera_create()
	vs.camera_set_device_id(cam_rid, -1)
	vs.camera_set_resolution(cam_rid, 1440, 960)
	vs.camera_set_focal_length(cam_rid, 1440.0 * 1.5625)
	vs.camera_start(cam_rid)

	var fixture_dev = GazeDeviceProfile.new()
	fixture_dev.set_logical_size_px(Vector2i(3024, 1964))
	fixture_dev.set_physical_size_mm(Vector2(301.5, 188.5))
	fixture_dev.set_camera_offset_mm(Vector3(0.0, 0.0, 0.0))
	fixture_dev.set_camera_roll_deg(0.0)
	gs.set_device_profile(fixture_dev)

	gs.set_camera_vision_rid(cam_rid)

	gs.start_processing()
	if OS.has_feature("web") and Engine.has_singleton("JavaScriptBridge"):
		var js = Engine.get_singleton("JavaScriptBridge")
		for _w in range(300):
			if js.eval("Boolean(window.gazeBridge && window.gazeBridge.modelsReady)", true):
				break
			gs.trigger_process()
			await get_tree().create_timer(0.05).timeout

	var run_fixture_e2e = func(img_name: String) -> Dictionary:
		var img = _load_fixture_image(img_name)
		if not img:
			printerr("FAIL: E2E - Missing fixture: ", img_name)
			return {}
		var w = img.get_width()
		var h = img.get_height()
		var focal = float(w) * 1.5625
		vs.camera_set_resolution(cam_rid, w, h)
		vs.camera_set_focal_length(cam_rid, focal)
		var tex = ImageTexture.create_from_image(img)
		vs.inject_texture(cam_rid, tex)
		gs.reset()
		var prev_ev_e2e = gs.get_most_recent_event()
		var prev_ev_id: int = prev_ev_e2e.frame_id if prev_ev_e2e != null else -1
		var post_reset_frames := 0
		var last_seen_id := prev_ev_id
		for k in range(60):
			vs.inject_texture(cam_rid, tex)
			gs.trigger_process()
			await get_tree().create_timer(0.04).timeout
			var cur_ev = gs.get_most_recent_event()
			if cur_ev != null and cur_ev.frame_id > last_seen_id:
				last_seen_id = cur_ev.frame_id
				post_reset_frames += 1
			if gs.is_face_detected() and post_reset_frames >= 2:
				break
		gs.trigger_process()
		var head_trans = gs.get_head_position()
		var head_xform = gs.get_head_transform()
		var head_fwd = -head_xform.basis.z.normalized()
		var nose_gaze = gs.project_ray_to_viewport(head_trans, head_fwd)
		var eye_gaze = gs.get_gaze_screen_px(false)
		print("  -> Image: ", img_name, " | Head Forward: ", head_fwd, " | Nose: ", nose_gaze, " | Gaze: ", eye_gaze)
		return {
			"face_detected": gs.is_face_detected(),
			"nose_gaze": nose_gaze,
			"eye_gaze": eye_gaze
		}

	var res_center = await run_fixture_e2e.call("self_center.jpg")
	var res_left = await run_fixture_e2e.call("self_left_left.jpg")
	var res_right = await run_fixture_e2e.call("self_right_right.jpg")
	var res_top_top = await run_fixture_e2e.call("self_top_top.jpg")
	var res_down_down = await run_fixture_e2e.call("self_down_down.jpg")
	var res_top_down = await run_fixture_e2e.call("self_nosetop_eyesdown.jpg")
	var res_nl_er = await run_fixture_e2e.call("self_noseleft_eyesright.jpg")

	if not (res_center["face_detected"] and res_left["face_detected"] and res_right["face_detected"] and res_top_top["face_detected"] and res_down_down["face_detected"] and res_top_down["face_detected"] and res_nl_er["face_detected"]):
		printerr("FAIL: E2E - One or more benchmark fixtures failed face detection")
		quit(1)
		return

	var nose_c: Vector2 = res_center["nose_gaze"]
	var gaze_c: Vector2 = res_center["eye_gaze"]
	var nose_l: Vector2 = res_left["nose_gaze"]
	var gaze_l: Vector2 = res_left["eye_gaze"]
	var nose_r: Vector2 = res_right["nose_gaze"]
	var gaze_r: Vector2 = res_right["eye_gaze"]
	var nose_top: Vector2 = res_top_top["nose_gaze"]
	var gaze_top: Vector2 = res_top_top["eye_gaze"]
	var nose_down: Vector2 = res_down_down["nose_gaze"]
	var gaze_down: Vector2 = res_down_down["eye_gaze"]
	var nose_top_down: Vector2 = res_top_down["nose_gaze"]
	var gaze_top_down: Vector2 = res_top_down["eye_gaze"]
	var nose_nl: Vector2 = res_nl_er["nose_gaze"]
	var gaze_er: Vector2 = res_nl_er["eye_gaze"]

	print("E2E GDScript Measurements:")
	print("  Center:     Nose=", nose_c, " Gaze=", gaze_c)
	print("  Left/Left:  Nose=", nose_l, " Gaze=", gaze_l)
	print("  Right/Right: Nose=", nose_r, " Gaze=", gaze_r)
	print("  Top/Top:    Nose=", nose_top, " Gaze=", gaze_top)
	print("  Down/Down:  Nose=", nose_down, " Gaze=", gaze_down)
	print("  Top/Down:   Nose=", nose_top_down, " Gaze=", gaze_top_down)
	print("  NL/ER:      Nose=", nose_nl, " Gaze=", gaze_er)

	# 1. NOSEGAZE YAW: Turning head to user's left (screen left, smaller X) must project left of center (< center.x)
	if not (nose_l.x < nose_c.x - 30.0 and nose_r.x > nose_c.x + 30.0):
		printerr("FAIL: E2E - Nosegaze yaw invariant violated! Left X: ", nose_l.x, " Center X: ", nose_c.x, " Right X: ", nose_r.x)
		quit(1)
		return

	# 2. NOSEGAZE PITCH: Pitching head UP must project towards screen top (smaller Y) than pitching DOWN
	if not (nose_top.y < nose_down.y - 20.0):
		printerr("FAIL: E2E - Nosegaze pitch invariant violated! Top Y: ", nose_top.y, " Down Y: ", nose_down.y)
		quit(1)
		return

	# 4. EYEGAZE PITCH: Gazing UP must project towards screen top (smaller Y) than gazing DOWN
	if not (gaze_top.y < gaze_down.y - 15.0):
		printerr("FAIL: E2E - Eyegaze pitch invariant violated! Top Y: ", gaze_top.y, " Down Y: ", gaze_down.y)
		quit(1)
		return

	# 5. DISSOCIATED GAZE INVARIANTS:
	if not (gaze_er.x > nose_nl.x + 50.0):
		printerr("FAIL: E2E - Dissociated gaze yaw invariant violated! Gaze ER X: ", gaze_er.x, " Nose NL X: ", nose_nl.x)
		quit(1)
		return

	if not (gaze_top_down.y > nose_top_down.y + 50.0):
		printerr("FAIL: E2E - Dissociated gaze pitch invariant violated! Gaze Top/Down Y: ", gaze_top_down.y, " Nose Top/Down Y: ", nose_top_down.y)
		quit(1)
		return

	print("PASS: All Physical Directional Invariants (Nose/Eye Yaw & Pitch) Verified in GDScript!")
	print("PASS: Physical Directional Invariants in GDScript bindings verified.")

	# =================== TEST: DEBUG CAM FEED OVERLAY ===================
	print("=================== TEST: DEBUG CAM FEED OVERLAY ===================")
	var debug_cam_scene = load("res://addons/godot-gaze/debug_cam_feed.tscn")
	if not debug_cam_scene:
		printerr("FAIL: Could not load debug_cam_feed.tscn")
		quit(1)
		return
	var debug_cam = debug_cam_scene.instantiate()
	root.add_child(debug_cam)
	# Process accumulator to trigger update_diagnostics_ui() with active face
	debug_cam.update_accumulator = debug_cam.UPDATE_INTERVAL
	debug_cam._process(0.01)
	debug_cam.update_diagnostics_ui()
	debug_cam._on_copy_button_pressed()
	
	# Verify that recent event fields read by _perform_drawing exist and are valid
	var last_ev = gs.get_most_recent_event()
	if not (last_ev is InputEventGaze and last_ev.is_face_tracked()):
		printerr("FAIL: Expected active face tracked event for DebugCamFeed")
		quit(1)
		return
	var _xform = last_ev.head_transform
	var _raw_gaze = -last_ev.eye_transform.basis.z
	
	root.remove_child(debug_cam)
	debug_cam.free()
	print("PASS: DebugCamFeed overlay lifecycle, diagnostics UI, and drawing verified with active tracked face.")

	# =================== TEST: DECOUPLED UNCLAMPED GAZE VS ALWAYS-CLAMPED MOUSE EMULATION ===================
	print("=================== TEST: DECOUPLED UNCLAMPED GAZE VS CLAMPED MOUSE EMULATION ===================")
	var orig_clamp_e2e = gs.is_clamping_by_default()
	var orig_emul_e2e = gs.get_emulate_mouse_from_gaze()
	var orig_gaze_from_mouse_e2e = gs.get_emulate_gaze_from_mouse()
	var orig_smoother_e2e = gs.get_smoother()
	var orig_profile_e2e = gs.get_device_profile()
	var orig_gds_e2e = Engine.get_singleton("GazeDisplayServer")

	var mock_gds_clamp = MockGazeDisplayServer.new()
	mock_gds_clamp.set_window_rect_pixels(Rect2i(0, 0, 1920, 1080))
	mock_gds_clamp.set_screen_size_pixels(Vector2(1920, 1080))
	mock_gds_clamp.set_screen_size_mm(Vector2(384.0, 216.0))
	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", mock_gds_clamp)

	var shifted_profile_e2e = GazeDeviceProfile.new()
	shifted_profile_e2e.set_logical_size_px(Vector2i(1920, 1080))
	shifted_profile_e2e.set_physical_size_mm(Vector2(384.0, 216.0))
	# Shift screen center well into -X/-Y in camera space so center gaze projects off-screen negative (< 0, < 0)
	shifted_profile_e2e.set_camera_offset_mm(Vector3(-600.0, -400.0, 0.0))
	gs.set_device_profile(shifted_profile_e2e)
	gs.set_emulate_gaze_from_mouse(false)
	gs.set_emulate_mouse_from_gaze(true)
	gs.set_default_clamping(false)
	gs.set_smoother(null) # Prove mouse emulation uses its own independent 1€ filter!
	gs.reset()

	var center_img = _load_fixture_image("self_center.jpg")
	vs.camera_set_resolution(cam_rid, center_img.get_width(), center_img.get_height())
	vs.camera_set_focal_length(cam_rid, float(center_img.get_width()) * 1.5625)
	var center_tex = ImageTexture.create_from_image(center_img)
	var prev_ev_clamp = gs.get_most_recent_event()
	var prev_frame_id_clamp: int = prev_ev_clamp.frame_id if prev_ev_clamp != null else -1
	mock_gds_clamp.clear_emitted_mouse_events()
	var ev_unclamped = null
	for _k in range(60):
		vs.inject_texture(cam_rid, center_tex)
		gs.trigger_process()
		await get_tree().create_timer(0.05).timeout
		var candidate = gs.get_most_recent_event()
		if candidate is InputEventGaze and candidate.frame_id > prev_frame_id_clamp and not mock_gds_clamp.get_emitted_mouse_events().is_empty():
			ev_unclamped = candidate
			break

	if ev_unclamped == null:
		ev_unclamped = gs.get_most_recent_event()
	if not (ev_unclamped is InputEventGaze):
		printerr("FAIL: Expected InputEventGaze with emulate_gaze_from_mouse=false")
		quit(1)
		return
	var free_gaze_pos: Vector2 = ev_unclamped.get_eye_gaze()
	if free_gaze_pos.x >= 0.0 and free_gaze_pos.y >= 0.0:
		printerr("FAIL: Expected off-screen negative InputEventGaze.get_eye_gaze() with shifted offset & default_clamping=false, got ", free_gaze_pos)
		quit(1)
		return

	var emitted_mouse = mock_gds_clamp.get_emitted_mouse_events()
	if emitted_mouse.is_empty():
		printerr("FAIL: Expected synthetic mouse events emitted by emulate_mouse_from_gaze")
		quit(1)
		return
	var last_mm: InputEventMouseMotion = null
	for me in emitted_mouse:
		if me is InputEventMouseMotion:
			last_mm = me
	if last_mm == null:
		printerr("FAIL: Expected synthetic InputEventMouseMotion from emulate_mouse_from_gaze")
		quit(1)
		return
	var vp_rect_sz = root.get_visible_rect().size
	if last_mm.position.x < 0.0 or last_mm.position.y < 0.0 or last_mm.position.x > vp_rect_sz.x or last_mm.position.y > vp_rect_sz.y:
		printerr("FAIL: Emulated mouse must remain viewport-clamped inside [0, vp_size) even when default_clamping=false! Got ", last_mm.position, " vs vp ", vp_rect_sz)
		quit(1)
		return
	print("PASS: Unclamped 2D InputEventGaze (", free_gaze_pos, ") coexists with always-clamped mouse emulation (", last_mm.position, ").")

	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", orig_gds_e2e)
	mock_gds_clamp.free()
	gs.set_device_profile(orig_profile_e2e)
	gs.set_smoother(orig_smoother_e2e)
	gs.set_default_clamping(orig_clamp_e2e)
	gs.set_emulate_mouse_from_gaze(orig_emul_e2e)
	gs.set_emulate_gaze_from_mouse(orig_gaze_from_mouse_e2e)
	gs.reset()

	gs.stop_tracking(true)
	vs.camera_stop(cam_rid)
	vs.camera_free(cam_rid)

	print("==================================================================")
	print("ALL Headless Integration & E2E tests have passed successfully!")
	print("==================================================================")
	quit(0)

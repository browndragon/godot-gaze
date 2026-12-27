extends "res://addons/gut/test.gd"

func test_00_start_tracking_fails_fast_when_models_missing():
	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	assert_not_null(gs, "GazeServer singleton must exist")
	assert_not_null(vs, "VisionServer singleton must exist")

	while gs.get_active_tracker_count() > 0:
		gs.stop_tracking(true)

	# Run before any other test initializes gs's native pipeline so missing models are exercised directly.
	var orig_search_paths = ProjectSettings.get_setting("gaze/models/search_paths")
	ProjectSettings.set_setting("gaze/models/search_paths", "res://nonexistent_dir_5_1")

	var started: bool = gs.start_tracking()
	assert_false(started, "start_tracking() must fail fast (return false) when required models cannot be loaded")
	assert_eq(gs.get_active_tracker_count(), 0, "active_trackers must remain 0 when start_tracking() fails")
	assert_false(gs.is_tracking_active(), "is_tracking_active() must remain false when start_tracking() fails")

	while gs.get_active_tracker_count() > 0:
		gs.stop_tracking(true)
	ProjectSettings.set_setting("gaze/models/search_paths", orig_search_paths)

func test_gaze_server_debug_outputs_refcounting():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs, "GazeServer singleton must exist")

	# Initial state: debug outputs should be inactive (refcount 0)
	assert_false(gs.is_debug_outputs_requested(), "Debug outputs should be inactive initially")

	# First consumer requests debug outputs
	gs.set_debug_outputs_requested(true)
	assert_true(gs.is_debug_outputs_requested(), "Debug outputs should be active after 1st request")

	# Second consumer requests debug outputs
	gs.set_debug_outputs_requested(true)
	assert_true(gs.is_debug_outputs_requested(), "Debug outputs should stay active after 2nd request")

	# First consumer releases -> still active because 1 consumer remains
	gs.set_debug_outputs_requested(false)
	assert_true(gs.is_debug_outputs_requested(), "Debug outputs should stay active after 1 release")

	# Second consumer releases -> inactive
	gs.set_debug_outputs_requested(false)
	assert_false(gs.is_debug_outputs_requested(), "Debug outputs should be inactive after all consumers release")

func test_pipeline_config_debug_preview_size_and_settings():
	assert_true(ProjectSettings.has_setting("gaze/config/debug_preview_width"), "gaze/config/debug_preview_width must be registered")
	assert_true(ProjectSettings.has_setting("gaze/config/debug_preview_height"), "gaze/config/debug_preview_height must be registered")
	assert_eq(int(ProjectSettings.get_setting("gaze/config/debug_preview_width")), 320, "Default debug_preview_width must be 320")
	assert_eq(int(ProjectSettings.get_setting("gaze/config/debug_preview_height")), 240, "Default debug_preview_height must be 240")

	var cfg = GazePipelineConfig.new()
	assert_not_null(cfg, "GazePipelineConfig must be instantiable")
	assert_eq(cfg.debug_preview_size, Vector2i(320, 240), "Default debug_preview_size must be (320, 240)")
	cfg.debug_preview_size = Vector2i(160, 120)
	assert_eq(cfg.debug_preview_size, Vector2i(160, 120), "Updated debug_preview_size must persist")
	cfg.debug_preview_size = Vector2i(0, 120)
	assert_eq(cfg.debug_preview_size, Vector2i(160, 120), "Invalid non-positive debug_preview_size must be rejected")

func test_gaze_server_device_profile_injection():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs, "GazeServer singleton must exist")

	var profile = GazeDeviceProfile.new()
	profile.set_logical_size_px(Vector2i(1920, 1080))
	profile.set_physical_size_mm(Vector2(345.0, 215.0))
	profile.set_camera_offset_mm(Vector3(10.0, 100.0, 0.0))

	gs.set_device_profile(profile)
	var active_profile = gs.get_device_profile()
	assert_not_null(active_profile, "Active device profile should not be null")
	assert_eq(active_profile.get_logical_size_px(), Vector2i(1920, 1080), "Logical size matches")
	assert_eq(active_profile.get_physical_size_mm(), Vector2(345.0, 215.0), "Physical size matches")
	assert_eq(active_profile.get_camera_offset_mm(), Vector3(10.0, 100.0, 0.0), "Camera offset matches")

func test_gaze_server_tracking_lifecycle_and_camera_recovery():
	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	assert_not_null(gs, "GazeServer singleton must exist")
	assert_not_null(vs, "VisionServer singleton must exist")

	# Initial state: active trackers must be zero (no premature autostart at server constructor level)
	assert_eq(gs.get_active_tracker_count(), 0, "Initial tracker count must be zero")

	# Start tracking: transitions 0 -> 1
	var transitioned = gs.start_tracking()
	assert_true(transitioned, "First start_tracking must transition from 0 -> 1")
	assert_eq(gs.get_active_tracker_count(), 1, "Active trackers count must be 1")

	# Second start tracking: refcount becomes 2, does not transition from 0
	var transitioned_second = gs.start_tracking()
	assert_false(transitioned_second, "Second start_tracking must not transition from 0")
	assert_eq(gs.get_active_tracker_count(), 2, "Active trackers count must be 2")

	# Unref tracker: refcount becomes 1
	gs.stop_tracking(false)
	assert_eq(gs.get_active_tracker_count(), 1, "Active trackers count must be 1")

	# Full stop
	gs.stop_tracking(true)
	assert_eq(gs.get_active_tracker_count(), 0, "Active trackers count must return to 0 after immediate stop")

func test_gaze_server_domain_telemetry_apis():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs, "GazeServer singleton must exist")

	# Landmarks should return a valid PackedVector2Array
	var landmarks = gs.get_face_landmarks_2d()
	assert_not_null(landmarks, "get_face_landmarks_2d should return a PackedVector2Array")

	# Eye crops should return an Array
	var crops = gs.get_eye_crops()
	assert_not_null(crops, "get_eye_crops should return an Array")

	# Face detected should return a boolean
	var detected = gs.is_face_detected()
	assert_true(detected is bool, "is_face_detected should return a boolean")

func test_mouse_emulation_settings_and_api():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs, "GazeServer singleton must exist")
	
	# ProjectSetting checks
	assert_true(ProjectSettings.has_setting("gaze/pointing/mouse_stillness_duration_sec"), "gaze/pointing/mouse_stillness_duration_sec must be registered")
	assert_true(ProjectSettings.has_setting("gaze/pointing/mouse_emulation_transition_sec"), "gaze/pointing/mouse_emulation_transition_sec must be registered")
	
	var default_stillness = ProjectSettings.get_setting("gaze/pointing/mouse_stillness_duration_sec")
	assert_almost_eq(default_stillness, 1.5, 0.01, "Default stillness duration setting should be 1.5 seconds")
	
	var default_trans = ProjectSettings.get_setting("gaze/pointing/mouse_emulation_transition_sec")
	assert_almost_eq(default_trans, 0.3, 0.01, "Default transition setting should be 0.3 seconds")
	
	# Default runtime getter checks
	assert_almost_eq(gs.get_mouse_stillness_duration(), 1.5, 0.01, "GazeServer default stillness duration should be 1.5 seconds")
	assert_almost_eq(gs.get_mouse_emulation_transition_sec(), 0.3, 0.01, "GazeServer default transition should be 0.3 seconds")
	
	# Runtime modifications
	gs.set_mouse_stillness_duration(3.5)
	assert_almost_eq(gs.get_mouse_stillness_duration(), 3.5, 0.01, "GazeServer should reflect updated stillness duration")
	
	gs.set_mouse_emulation_transition_sec(0.5)
	assert_almost_eq(gs.get_mouse_emulation_transition_sec(), 0.5, 0.01, "GazeServer should reflect updated transition")
	
	# Reset
	gs.set_mouse_stillness_duration(1.5)
	gs.set_mouse_emulation_transition_sec(0.3)

func test_mouse_emulation_state_and_head_pose_preservation():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs, "GazeServer singleton must exist")

	assert_true(ClassDB.class_has_method("GazeServer", "is_mouse_emulated"), "is_mouse_emulated method must be registered")
	var is_emulated = gs.is_mouse_emulated()
	assert_true(is_emulated is bool, "is_mouse_emulated must return a bool")

	# Simulate camera face detection with custom head pose and eye openness
	var custom_head_pos = Vector3(50.0, -30.0, -450.0)
	var custom_head_rot = Vector3(5.0, 10.0, -2.0)
	gs.set_face_pose(custom_head_pos, custom_head_rot, true)
	gs.set_eye_openness(0.85, 0.15) # Wink state

	var ev = gs.create_default_event()
	assert_not_null(ev, "Created default event should not be null")
	assert_true(ev is InputEventGaze, "Event must be InputEventGaze")
	assert_almost_eq(ev.head_transform.origin.x, 50.0, 0.1, "Head X matches camera pose")
	assert_almost_eq(ev.head_transform.origin.z, -450.0, 0.1, "Head Z matches camera pose")
	assert_almost_eq(ev.left_eye_openness, 0.85, 0.01, "Left eye openness matches camera")
	assert_almost_eq(ev.right_eye_openness, 0.15, 0.01, "Right eye openness matches camera")

	var missing_ev = gs.create_default_missing_event(InputEventGazeMissing.REASON_OCCLUDED)
	assert_not_null(missing_ev, "Created default missing event should not be null")
	assert_almost_eq(missing_ev.left_eye_openness, 0.85, 0.01, "Missing event left eye openness matches server state")
	assert_almost_eq(missing_ev.right_eye_openness, 0.15, 0.01, "Missing event right eye openness matches server state")

func test_mock_vision_server_headless_injection():
	var vs = Engine.get_singleton("VisionServer")
	assert_not_null(vs, "VisionServer singleton must exist")
	assert_eq(vs.get_class(), "MockVisionServer", "VisionServer singleton must be MockVisionServer in headless mode")

func test_smoother_project_settings_default_filtering_mm_unit_and_unclamped_events():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs, "GazeServer singleton must exist")

	assert_true(ProjectSettings.has_setting("gaze/pointing/smoother_min_cutoff"), "gaze/pointing/smoother_min_cutoff must be registered")
	assert_true(ProjectSettings.has_setting("gaze/pointing/smoother_beta"), "gaze/pointing/smoother_beta must be registered")
	assert_true(ProjectSettings.has_setting("gaze/pointing/smoother_d_cutoff"), "gaze/pointing/smoother_d_cutoff must be registered")
	if ProjectSettings.has_setting("gaze/pointing/smoother_min_cutoff"):
		assert_almost_eq(float(ProjectSettings.get_setting("gaze/pointing/smoother_min_cutoff")), 0.1, 0.001, "Default smoother_min_cutoff must be 0.1")
	if ProjectSettings.has_setting("gaze/pointing/smoother_beta"):
		assert_almost_eq(float(ProjectSettings.get_setting("gaze/pointing/smoother_beta")), 0.005, 0.0001, "Default smoother_beta must be 0.005")
	if ProjectSettings.has_setting("gaze/pointing/smoother_d_cutoff"):
		assert_almost_eq(float(ProjectSettings.get_setting("gaze/pointing/smoother_d_cutoff")), 1.0, 0.001, "Default smoother_d_cutoff must be 1.0")

	var orig_profile = gs.get_device_profile()
	var orig_smoother = gs.get_smoother()
	var orig_clamp = gs.is_clamping_by_default()

	var profile = GazeDeviceProfile.new()
	profile.set_logical_size_px(Vector2i(1920, 1080))
	profile.set_physical_size_mm(Vector2(384.0, 216.0)) # 0.20 mm/px
	profile.set_camera_offset_mm(Vector3.ZERO)
	gs.set_device_profile(profile)
	gs.set_face_pose(Vector3(0.0, 0.0, -500.0), Vector3.ZERO, true)
	gs.set_default_clamping(false)
	gs.reset()

	# 1. Default smoother must attenuate alternating +-200px jitter in get_gaze_screen_px(true)
	#    AND create_default_event().get_eye_gaze(), and get_gaze_screen_mm(true) must stay in mm.
	var gds = Engine.get_singleton("GazeDisplayServer")
	var prev_ev_pos := Vector2.ZERO
	var prev_raw_canvas := Vector2.ZERO
	var last_ev_step := 0.0
	var last_raw_canvas_step := 0.0
	var last_raw_px := Vector2.ZERO
	var last_smoothed_px := Vector2.ZERO
	var last_smoothed_mm := Vector2.ZERO
	var orig_cam = Vector3(0.0, 0.0, -500.0)
	var dir_a = Vector3(40.0, 0.0, 500.0).normalized()   # ~760px (-40mm from center)
	var dir_b = Vector3(-40.0, 0.0, 500.0).normalized()  # ~1160px (+40mm from center)

	for i in range(10):
		OS.delay_msec(16)
		gs.set_gaze(orig_cam, dir_a if (i % 2 == 0) else dir_b)
		last_raw_px = gs.get_gaze_screen_px(false)
		last_smoothed_px = gs.get_gaze_screen_px(true)
		last_smoothed_mm = gs.get_gaze_screen_mm(true)
		var raw_canvas: Vector2 = gds.window_px_to_canvas(last_raw_px) if gds else last_raw_px
		var ev = gs.create_default_event()
		var ev_pos: Vector2 = ev.get_eye_gaze()
		if i > 0:
			last_ev_step = abs(ev_pos.x - prev_ev_pos.x)
			last_raw_canvas_step = abs(raw_canvas.x - prev_raw_canvas.x)
		prev_ev_pos = ev_pos
		prev_raw_canvas = raw_canvas

	assert_lt(abs(last_smoothed_px.x - 960.0), abs(last_raw_px.x - 960.0) * 0.75, "Default screen_smoother must attenuate jitter around center vs raw px")
	assert_lt(last_ev_step, last_raw_canvas_step * 0.75, "create_default_event().get_eye_gaze() must reflect smoothed 2D gaze (attenuated vs raw canvas step)")
	assert_lt(abs(last_smoothed_mm.x), 80.0, "get_gaze_screen_mm(true) must stay in mm scale (not pixel scale)")

	# 2. set_smoother(null) passes raw unsmoothed gaze through create_default_event()
	gs.set_smoother(null)
	gs.set_gaze(orig_cam, dir_a)
	var unsmoothed_raw = gs.get_gaze_screen_px(false)
	var unsmoothed_smoothed = gs.get_gaze_screen_px(true)
	assert_almost_eq(unsmoothed_smoothed.x, unsmoothed_raw.x, 0.01, "set_smoother(null) must pass raw gaze through get_gaze_screen_px(true)")

	# 3. Off-screen ray must preserve negative coordinates when default_clamping == false
	gs.set_gaze(orig_cam, Vector3(300.0, 200.0, 500.0).normalized())
	var offscreen_ev = gs.create_default_event()
	assert_lt(offscreen_ev.get_eye_gaze().x, -50.0, "CLAMPING_DEFAULT with default_clamping=false must preserve negative off-screen X")
	assert_lt(offscreen_ev.get_eye_gaze().y, -50.0, "CLAMPING_DEFAULT with default_clamping=false must preserve negative off-screen Y")

	# Restore
	gs.set_smoother(orig_smoother)
	gs.set_default_clamping(orig_clamp)
	gs.set_device_profile(orig_profile)
	gs.reset()


func _load_fixture_texture(filename: String) -> ImageTexture:
	var img := Image.new()
	var err := img.load("../tests/resources/" + filename)
	if err != OK:
		err = img.load("res://tests/resources/" + filename)
	if err != OK:
		err = img.load("res://addons/godot-gaze/tests/resources/" + filename)
	assert_eq(err, OK, "Failed to load fixture: " + filename)
	return ImageTexture.create_from_image(img)

func _drive_pipeline_frame(gs, vs, cam_rid: RID, tex: ImageTexture, delay_ms: int = 16, frames_to_advance: int = 1) -> int:
	vs.inject_texture(cam_rid, tex)
	var advanced := 0
	var prev_id: int = 0
	var prev_ev = gs.get_most_recent_event()
	if prev_ev:
		prev_id = prev_ev.get_frame_id()
	for _retry in range(80 * maxi(frames_to_advance, 1)):
		OS.delay_msec(delay_ms)
		gs.trigger_process()
		var cur_ev = gs.get_most_recent_event()
		if cur_ev and cur_ev.get_frame_id() != prev_id:
			prev_id = cur_ev.get_frame_id()
			advanced += 1
			if advanced >= frames_to_advance:
				return prev_id
	return -1

func test_one_euro_smoother_nan_guard_does_not_poison_state():
	var smoother = OneEuroSmoother.new()
	smoother.min_cutoff = 0.1
	smoother.beta = 0.005
	smoother.d_cutoff = 1.0
	var state = smoother._smoother_init()

	var f1: Vector2 = smoother._smoother_next(state, 1.0, Vector2(100.0, 200.0))
	assert_true(f1.is_finite(), "First finite sample should stay finite")

	var f_nan: Vector2 = smoother._smoother_next(state, 1.016, Vector2(NAN, NAN))
	assert_false(f_nan.is_finite(), "Non-finite input should be passed back without mutating filter")

	var f2: Vector2 = smoother._smoother_next(state, 1.033, Vector2(100.0, 200.0))
	assert_true(f2.is_finite(), "OneEuroSmoother state must NOT be poisoned by prior NAN sample")
	assert_almost_eq(f2.x, 100.0, 1.0, "Smoothed X must remain near 100.0 after NAN guard")
	assert_almost_eq(f2.y, 200.0, 1.0, "Smoothed Y must remain near 200.0 after NAN guard")

func test_emulated_mouse_nan_resilience_velocity_and_dpi_invariance():
	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	assert_not_null(gs)
	assert_not_null(vs)

	while gs.get_active_tracker_count() > 0:
		gs.stop_tracking(true)

	var orig_gds = Engine.get_singleton("GazeDisplayServer")
	var orig_profile = gs.get_device_profile()
	var orig_cam_rid = gs.get_camera_vision_rid()
	var orig_emul_mouse = gs.get_emulate_mouse_from_gaze()
	var orig_emul_gaze = gs.get_emulate_gaze_from_mouse()

	var mock_gds = MockGazeDisplayServer.new()
	mock_gds.set_screen_size_pixels(Vector2(1920, 1080))
	mock_gds.set_screen_size_mm(Vector2(384.0, 216.0)) # 0.20 mm/px
	mock_gds.set_window_rect_pixels(Rect2i(0, 0, 1920, 1080))
	mock_gds.set_mouse_position(Vector2(0, 0))
	mock_gds.set_mouse_button_state(0)
	assert_eq(mock_gds.mouse_get_position(), Vector2(0, 0), "MockGazeDisplayServer must preserve valid (0, 0) mouse position")
	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", mock_gds)

	var cam_rid = vs.camera_create()
	vs.camera_set_device_id(cam_rid, -1)
	gs.set_camera_vision_rid(cam_rid)
	gs.set_emulate_gaze_from_mouse(false)
	gs.set_emulate_mouse_from_gaze(true)

	var prof_20 = GazeDeviceProfile.new()
	prof_20.set_logical_size_px(Vector2i(1920, 1080))
	prof_20.set_physical_size_mm(Vector2(384.0, 216.0)) # 0.20 mm/px
	prof_20.set_camera_offset_mm(Vector3.ZERO)
	gs.set_device_profile(prof_20)
	gs.reset()
	assert_true(gs.start_tracking(), "Mock camera tracking must start")

	var tex_left = _load_fixture_texture("self_left_left.jpg")
	var tex_right = _load_fixture_texture("self_right_right.jpg")
	var tex_center = _load_fixture_texture("self_center.jpg")
	var tex_wink = _load_fixture_texture("eyes_both_wink.jpg")

	# 1. Realistic velocity check (catch 10,000x dt_event=0.0001s bug)
	mock_gds.clear_emitted_mouse_events()
	_drive_pipeline_frame(gs, vs, cam_rid, tex_left, 16, 1)
	_drive_pipeline_frame(gs, vs, cam_rid, tex_right, 20, 2)
	var motion_events: Array = []
	for ev in mock_gds.get_emitted_mouse_events():
		if ev is InputEventMouseMotion:
			motion_events.append(ev)
	assert_gt(motion_events.size(), 1, "Must emit at least 2 InputEventMouseMotion events")
	if motion_events.size() >= 2:
		var ev2: InputEventMouseMotion = motion_events[motion_events.size() - 1]
		assert_true(ev2.position.is_finite(), "Mouse position must be finite")
		assert_true(ev2.velocity.is_finite(), "Mouse velocity must be finite")
		assert_gt(ev2.relative.length(), 1.0, "Switching tex_left -> tex_right must produce non-trivial mouse delta")
		var implied_dt: float = ev2.relative.length() / maxf(ev2.velocity.length(), 1e-6)
		assert_gt(implied_dt, 0.005, "Emulated mouse velocity dt must reflect real frame interval, got implied_dt=" + str(implied_dt))

	# 2. NaN resilience + preserved blink-click check:
	# Force off-plane projection (NAN screen gaze) while face_detected=true & eyes blinking!
	var prof_nan = GazeDeviceProfile.new()
	prof_nan.set_logical_size_px(Vector2i(1920, 1080))
	prof_nan.set_physical_size_mm(Vector2(384.0, 216.0))
	prof_nan.set_camera_offset_mm(Vector3(0.0, 0.0, -2000.0)) # behind face plane -> project_gaze returns NAN
	gs.set_device_profile(prof_nan)
	mock_gds.clear_emitted_mouse_events()
	for _blink_step in range(4):
		_drive_pipeline_frame(gs, vs, cam_rid, tex_wink, 65, 1)
	var saw_button_down := false
	for ev in mock_gds.get_emitted_mouse_events():
		if ev is InputEventMouseMotion:
			assert_true(ev.position.is_finite(), "Must NOT emit NAN mouse motion when gaze projection fails")
			assert_true(ev.velocity.is_finite(), "Must NOT emit NAN mouse velocity when gaze projection fails")
		elif ev is InputEventMouseButton and ev.pressed:
			saw_button_down = true
			assert_true(ev.position.is_finite(), "Blink click position must stay finite")
	assert_true(saw_button_down, "Blink-to-click must still trigger while gaze projection is non-finite")
	# Release blink with open eyes and drain any queued wink frame
	gs.set_device_profile(prof_20)
	_drive_pipeline_frame(gs, vs, cam_rid, tex_center, 16, 2)
	mock_gds.clear_emitted_mouse_events()
	_drive_pipeline_frame(gs, vs, cam_rid, tex_center, 16, 1)
	var recovered_motions: Array = []
	for ev in mock_gds.get_emitted_mouse_events():
		if ev is InputEventMouseMotion:
			recovered_motions.append(ev)
	assert_gt(recovered_motions.size(), 0, "Emulated mouse must resume emitting finite motions after NAN frame")
	if recovered_motions.size() > 0:
		var rec_ev: InputEventMouseMotion = recovered_motions[recovered_motions.size() - 1]
		assert_true(rec_ev.position.is_finite(), "Emulated mouse position must stay finite after prior NAN gaze")

	# 3. Physical-mm DPI invariance check: compare 0.20 mm/px (1920x1080) vs 0.10 mm/px (3840x2160) on same 384x216mm display
	var run_mm_trajectory := func(log_sz: Vector2i, pitch_mm: float) -> Dictionary:
		gs.stop_tracking(true)
		mock_gds.set_screen_size_pixels(Vector2(log_sz))
		mock_gds.set_window_rect_pixels(Rect2i(0, 0, log_sz.x, log_sz.y))
		var p := GazeDeviceProfile.new()
		p.set_logical_size_px(log_sz)
		p.set_physical_size_mm(Vector2(384.0, 216.0))
		p.set_camera_offset_mm(Vector3.ZERO)
		gs.set_device_profile(p)
		vs.inject_texture(cam_rid, tex_center)
		gs.reset()
		assert_true(gs.start_tracking(), "Fresh tracking start must succeed for DPI invariance run")
		mock_gds.clear_emitted_mouse_events()

		_drive_pipeline_frame(gs, vs, cam_rid, tex_center, 50, 2)
		var center_pos := Vector2.ZERO
		for ev in mock_gds.get_emitted_mouse_events():
			if ev is InputEventMouseMotion:
				center_pos = ev.position
		var mm_center := center_pos * pitch_mm - Vector2(384.0, 216.0) * 0.5

		# Inject tex_left and pop the stale 2nd tex_center so tex_left enters worker cleanly.
		vs.inject_texture(cam_rid, tex_left)
		var prev_id: int = 0
		var prev_ev = gs.get_most_recent_event()
		if prev_ev:
			prev_id = prev_ev.get_frame_id()
		var t0_usec: int = Time.get_ticks_usec()
		OS.delay_msec(60)
		for _poll in range(80):
			gs.trigger_process()
			var cur_ev = gs.get_most_recent_event()
			if cur_ev and cur_ev.get_frame_id() != prev_id:
				prev_id = cur_ev.get_frame_id()
				t0_usec = Time.get_ticks_usec()
				break
			OS.delay_msec(5)

		# Sample tex_left after a tight 120ms dt target so both DPIs filter with matching dt on shared VMs.
		mock_gds.clear_emitted_mouse_events()
		OS.delay_msec(90)
		while Time.get_ticks_usec() - t0_usec < 120000:
			pass
		for _poll in range(80):
			gs.trigger_process()
			var cur_ev = gs.get_most_recent_event()
			if cur_ev and cur_ev.get_frame_id() != prev_id:
				break
			OS.delay_msec(5)

		var last_pos := Vector2.ZERO
		for ev in mock_gds.get_emitted_mouse_events():
			if ev is InputEventMouseMotion:
				last_pos = ev.position
		return {
			"center": mm_center,
			"left": last_pos * pitch_mm - Vector2(384.0, 216.0) * 0.5,
		}

	var res_20: Dictionary = run_mm_trajectory.call(Vector2i(1920, 1080), 0.20)
	var res_10: Dictionary = run_mm_trajectory.call(Vector2i(3840, 2160), 0.10)
	assert_gt(res_20["left"].distance_to(res_20["center"]), 10.0, "Physical-mm DPI trajectory must exercise a non-degenerate gaze step")
	assert_lt((res_20["left"] - res_10["left"]).length(), 1.5, "Physical-mm mouse filtering must be DPI-invariant across 0.20 vs 0.10 mm/px")

	# Restore
	gs.stop_tracking(true)
	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", orig_gds)
	mock_gds.free()
	gs.set_camera_vision_rid(orig_cam_rid)
	vs.camera_free(cam_rid)
	gs.set_device_profile(orig_profile)
	gs.set_emulate_mouse_from_gaze(orig_emul_mouse)
	gs.set_emulate_gaze_from_mouse(orig_emul_gaze)
	gs.reset()

func test_mouse_gaze_emulation_unprojection_roundtrip():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs)

	while gs.get_active_tracker_count() > 0:
		gs.stop_tracking(true)

	var orig_gds = Engine.get_singleton("GazeDisplayServer")
	var orig_profile = gs.get_device_profile()
	var orig_emul_mouse = gs.get_emulate_mouse_from_gaze()
	var orig_emul_gaze = gs.get_emulate_gaze_from_mouse()

	var mock_gds = MockGazeDisplayServer.new()
	mock_gds.set_screen_size_pixels(Vector2(1920, 1080))
	mock_gds.set_screen_size_mm(Vector2(384.0, 216.0))
	mock_gds.set_window_rect_pixels(Rect2i(0, 0, 1920, 1080))
	mock_gds.set_mouse_position(Vector2(1300.0, 300.0))
	mock_gds.set_mouse_button_state(0)
	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", mock_gds)

	var profile = GazeDeviceProfile.new()
	profile.set_logical_size_px(Vector2i(1920, 1080))
	profile.set_physical_size_mm(Vector2(384.0, 216.0))
	profile.set_camera_offset_mm(Vector3(20.0, 120.0, 15.0))
	gs.set_device_profile(profile)
	gs.set_emulate_mouse_from_gaze(false)
	gs.set_emulate_gaze_from_mouse(true)
	gs.reset()

	var prev_id: int = 0
	var prev_ev = gs.get_most_recent_event()
	if prev_ev:
		prev_id = prev_ev.get_frame_id()

	# Tick 1: Establish MouseStillnessArbitrator anchor without movement.
	gs.trigger_process()

	# Tick 2 (Check A): Move cursor across anchor bubble under non-zero 3D offset.
	mock_gds.set_mouse_position(Vector2(1400.0, 300.0))
	OS.delay_msec(20)
	gs.trigger_process()
	assert_true(gs.is_mouse_emulated(), "Cursor movement must activate mouse-gaze emulation")
	var ev = gs.get_most_recent_event()
	assert_not_null(ev, "trigger_process with emulate_gaze_from_mouse must emit an InputEventGaze")
	assert_true(ev is InputEventGaze, "Synthesized event must be InputEventGaze")
	if ev is InputEventGaze:
		assert_ne(ev.get_frame_id(), prev_id, "Synthesized event must have advanced frame_id beyond prior event")
		var origin: Vector3 = ev.eye_transform.origin
		var dir: Vector3 = -ev.eye_transform.basis.z.normalized()
		var expected_dir: Vector3 = (profile.unproject_px_to_cam_mm(Vector2(1400.0, 300.0)) - origin).normalized()
		assert_lt(dir.distance_to(expected_dir), 0.0001, "Synthesized eye_transform ray must delegate directly to profile.unproject_px_to_cam_mm under non-zero 3D offset")
		var offset_rt_px: Vector2 = profile.project_gaze_screen_px(origin, dir)
		assert_true(offset_rt_px.is_finite(), "Non-zero 3D offset roundtrip pixel must be finite")
		assert_lt(offset_rt_px.distance_to(Vector2(1400.0, 300.0)), 1.0, "Non-zero 3D offset unprojection ray must project back to exact cursor coordinate")

	# Tick 3 (Check B): Canonical zero-offset project_gaze_screen_px roundtrip.
	profile.set_camera_offset_mm(Vector3.ZERO)
	mock_gds.set_mouse_position(Vector2(1450.0, 320.0))
	OS.delay_msec(20)
	gs.trigger_process()
	var ev2 = gs.get_most_recent_event()
	assert_true(ev2 is InputEventGaze, "Second synthesized event must be InputEventGaze")
	if ev is InputEventGaze and ev2 is InputEventGaze:
		assert_ne(ev2.get_frame_id(), ev.get_frame_id(), "Zero-offset check must advance frame_id")
		var origin2: Vector3 = ev2.eye_transform.origin
		var dir2: Vector3 = -ev2.eye_transform.basis.z.normalized()
		var roundtrip_px: Vector2 = profile.project_gaze_screen_px(origin2, dir2)
		assert_true(roundtrip_px.is_finite(), "Roundtrip projected pixel must be finite")
		assert_lt(roundtrip_px.distance_to(Vector2(1450.0, 320.0)), 1.0, "Mouse unprojection ray must project back to exact cursor coordinate")

	Engine.unregister_singleton("GazeDisplayServer")
	Engine.register_singleton("GazeDisplayServer", orig_gds)
	mock_gds.free()
	gs.set_device_profile(orig_profile)
	gs.set_emulate_mouse_from_gaze(orig_emul_mouse)
	gs.set_emulate_gaze_from_mouse(orig_emul_gaze)
	gs.reset()

func test_device_profile_tres_persistence_roundtrip_and_corrupt_handling():
	var gs = Engine.get_singleton("GazeServer")
	var orig_profile = gs.get_device_profile()
	var orig_setting = ProjectSettings.get_setting("gaze/calibration/device_profile_path", "user://calibrations/device_profile.tres")

	var tmp_dir = "user://calibrations"
	DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path(tmp_dir))
	var valid_path = "user://calibrations/gut_test_profile.tres"
	var corrupt_path = "user://calibrations/gut_corrupt_profile.tres"

	var custom = GazeDeviceProfile.new()
	custom.set_pixel_pitch_mm(Vector2(0.185, 0.195))
	custom.set_logical_size_px(Vector2i(2560, 1600))
	custom.set_camera_offset_mm(Vector3(12.5, -80.0, 10.0))
	custom.set_camera_roll_deg(90.0)
	custom.set_camera_hfov_deg(52.0)
	assert_eq(ResourceSaver.save(custom, valid_path), OK, "Must save custom .tres profile")

	ProjectSettings.set_setting("gaze/calibration/device_profile_path", valid_path)
	assert_true(gs.load_device_profile_from_settings(), "load_device_profile_from_settings must return true for valid .tres")
	var reloaded = gs.get_device_profile()
	assert_not_null(reloaded)
	assert_lt(reloaded.get_pixel_pitch_mm().distance_to(Vector2(0.185, 0.195)), 1e-4, "pixel_pitch_mm must persist")
	assert_eq(reloaded.get_logical_size_px(), Vector2i(2560, 1600), "logical_size_px must persist")
	assert_lt(reloaded.get_camera_offset_mm().distance_to(Vector3(12.5, -80.0, 10.0)), 1e-4, "camera_offset_mm must persist")
	assert_lt(abs(reloaded.get_camera_roll_deg() - 90.0), 1e-4, "camera_roll_deg must persist")
	assert_lt(abs(reloaded.get_camera_hfov_deg() - 52.0), 1e-4, "camera_hfov_deg must persist")

	# Corrupt .tres handling: must log error, return false, and keep valid active profile
	var cf = FileAccess.open(corrupt_path, FileAccess.WRITE)
	assert_not_null(cf)
	cf.store_string("[gd_resource type=\"INVALID_NOT_A_RESOURCE\"]\ncorrupt_garbage\n")
	cf.close()
	ProjectSettings.set_setting("gaze/calibration/device_profile_path", corrupt_path)
	assert_false(gs.load_device_profile_from_settings(), "Corrupt .tres must return false")
	assert_not_null(gs.get_device_profile(), "Active profile must remain valid after corrupt .tres")
	assert_eq(gs.get_device_profile().get_logical_size_px(), Vector2i(2560, 1600), "Previous valid profile retained on corrupt reload")

	DirAccess.remove_absolute(ProjectSettings.globalize_path(valid_path))
	DirAccess.remove_absolute(ProjectSettings.globalize_path(corrupt_path))
	ProjectSettings.set_setting("gaze/calibration/device_profile_path", orig_setting)
	gs.set_device_profile(orig_profile)

func test_device_profile_hfov_focal_length_plumbing():
	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	var orig_profile = gs.get_device_profile()
	var orig_cam_rid = gs.get_camera_vision_rid()

	var img_path = "tests/resources/self_center.jpg"
	if not FileAccess.file_exists(img_path):
		img_path = "../tests/resources/self_center.jpg"
	var img = Image.load_from_file(img_path)
	assert_not_null(img, "self_center.jpg must load")
	var tex = ImageTexture.create_from_image(img)

	var cam_rid = vs.camera_create()
	vs.camera_set_device_id(cam_rid, -1)
	assert_true(gs.start_tracking(), "start_tracking must initialize pipeline for HFOV focal test")
	vs.camera_set_resolution(cam_rid, img.get_width(), img.get_height())
	vs.camera_set_focal_length(cam_rid, -1.0) # Unset so GazeServer falls back to GazeDeviceProfile
	vs.camera_start(cam_rid)
	gs.set_camera_vision_rid(cam_rid)
	gs.start_processing()

	var prof = GazeDeviceProfile.new()
	prof.set_logical_size_px(Vector2i(1920, 1080))
	prof.set_physical_size_mm(Vector2(384.0, 216.0))
	prof.set_camera_hfov_deg(65.0)
	gs.set_device_profile(prof)
	gs.reset()
	vs.inject_texture(cam_rid, tex)
	gs.trigger_process()
	await gs.gaze_frame_ready
	assert_true(gs.is_face_detected(), "Face must be detected at 65 deg HFOV")
	var z_65: float = abs(gs.get_head_position().z)

	prof.set_camera_hfov_deg(40.0)
	gs.reset()
	vs.inject_texture(cam_rid, tex)
	gs.trigger_process()
	await gs.gaze_frame_ready
	assert_true(gs.is_face_detected(), "Face must be detected at 40 deg HFOV")
	var z_40: float = abs(gs.get_head_position().z)

	var expected_ratio: float = tan(deg_to_rad(32.5)) / tan(deg_to_rad(20.0))
	var actual_ratio: float = z_40 / z_65
	assert_lt(abs(actual_ratio - expected_ratio) / expected_ratio, 0.05, "Solved depth z must scale with GazeDeviceProfile.camera_hfov_deg")

	gs.stop_processing()
	gs.stop_tracking(true)
	vs.camera_stop(cam_rid)
	vs.camera_free(cam_rid)
	gs.set_camera_vision_rid(orig_cam_rid)
	gs.set_device_profile(orig_profile)
	gs.reset()


class ReentrantTestFactory extends GazeEventFactory:
	var server: Object = null
	var invocations: int = 0
	var reentrant_profile_ok: bool = true

	func create_gaze_event() -> InputEventGazeBase:
		invocations += 1
		if server:
			var prof = server.get_device_profile()
			server.set_device_profile(prof)
			var _ht: Transform3D = server.get_head_transform()
			var _fd: bool = server.is_face_detected()
			if prof == null:
				reentrant_profile_ok = false
			return server.create_default_event()
		return InputEventGaze.new()

	func create_missing_event(reason: int) -> InputEventGazeBase:
		if server:
			return server.create_default_missing_event(reason)
		var ev = InputEventGazeMissing.new()
		ev.set_reason(reason)
		return ev

func test_5_3_zero_zombie_api_and_settings_audit():
	assert_false(Engine.has_singleton("GazeVisionServer"), "Legacy GazeVisionServer singleton alias must be deleted")
	assert_false(ClassDB.class_has_method("VisionServer", "inject_texture"), "Production VisionServer must not expose inject_texture")
	assert_true(ClassDB.class_has_method("MockVisionServer", "inject_texture"), "MockVisionServer must expose inject_texture")
	assert_false(ClassDB.class_has_method("InputEventGaze", "get_gaze_transform"), "Legacy InputEventGaze.get_gaze_transform must be deleted")
	assert_false(ClassDB.class_has_method("InputEventGaze", "set_gaze_transform"), "Legacy InputEventGaze.set_gaze_transform must be deleted")

	var removed_gs_methods = [
		"set_mouse_emulation_dwell_sec",
		"get_mouse_emulation_dwell_sec",
		"camera_set_preview_requested",
		"set_camera_preview_requested",
		"is_camera_preview_requested",
		"set_crop_requested",
		"is_crop_requested",
		"get_head_pose_origin_mm",
		"get_face_landmarks",
		"get_debug_landmarks",
		"get_gaze_screen",
		"get_projected_gaze",
		"get_projected_gaze_mm",
	]
	for m in removed_gs_methods:
		assert_false(ClassDB.class_has_method("GazeServer", m), "Legacy GazeServer method '%s' must be deleted" % m)

	var removed_vs_methods = [
		"camera_set_preview_requested",
		"camera_is_preview_requested",
	]
	for m in removed_vs_methods:
		assert_false(ClassDB.class_has_method("VisionServer", m), "Legacy VisionServer method '%s' must be deleted" % m)

	assert_true(ClassDB.class_has_method("GazeServer", "set_debug_outputs_requested"), "GazeServer must expose set_debug_outputs_requested")
	assert_true(ClassDB.class_has_method("GazeServer", "is_debug_outputs_requested"), "GazeServer must expose is_debug_outputs_requested")
	assert_true(ClassDB.class_has_method("VisionServer", "camera_set_debug_outputs_requested"), "VisionServer must expose camera_set_debug_outputs_requested")
	assert_true(ClassDB.class_has_method("VisionServer", "camera_is_debug_outputs_requested"), "VisionServer must expose camera_is_debug_outputs_requested")

	var removed_settings = [
		"gaze/general/autostart",
		"gaze/pointing/mouse_emulation_dwell_sec",
		"gaze/models/yunet_prefix",
		"gaze/vision/driver",
		"gaze/debug/overlay_scene_path",
		"gaze/blink/openness_threshold",
		"gaze/blink/allow_single_eye",
		"gaze/blink/min_duration",
		"gaze/config/nose_y",
		"gaze/config/nose_z",
		"gaze/config/pitch_t_gain",
		"gaze/config/yaw_t_gain",
		"gaze/config/ipd_mm",
	]
	for k in removed_settings:
		assert_false(ProjectSettings.has_setting(k), "Legacy/unread ProjectSetting '%s' must not be registered" % k)

	assert_eq(
		ProjectSettings.get_setting("gaze/models/acceptable_suffixes"),
		PackedStringArray([".ort"]),
		"Only .ort suffix must be accepted for native model loading"
	)

func test_5_3_one_euro_smoother_canonical_defaults():
	var sm = OneEuroSmoother.new()
	assert_not_null(sm)
	assert_almost_eq(sm.min_cutoff, 0.1, 1e-6, "OneEuroSmoother.min_cutoff default must match ProjectSettings (0.1)")
	assert_almost_eq(sm.beta, 0.005, 1e-6, "OneEuroSmoother.beta default must match ProjectSettings (0.005)")
	assert_almost_eq(sm.d_cutoff, 1.0, 1e-6, "OneEuroSmoother.d_cutoff default must match ProjectSettings (1.0)")
	assert_almost_eq(float(ProjectSettings.get_setting("gaze/pointing/smoother_min_cutoff")), 0.1, 1e-6)
	assert_almost_eq(float(ProjectSettings.get_setting("gaze/pointing/smoother_beta")), 0.005, 1e-6)
	assert_almost_eq(float(ProjectSettings.get_setting("gaze/pointing/smoother_d_cutoff")), 1.0, 1e-6)

func test_5_3_production_vs_mock_vision_server_boundary():
	var prod_vs = ClassDB.instantiate("VisionServer")
	assert_not_null(prod_vs, "Standalone production VisionServer must instantiate for boundary test")
	assert_false(prod_vs.has_method("inject_texture"), "Production VisionServer must not have inject_texture method")
	var prod_rid = prod_vs.camera_create()
	prod_vs.camera_set_device_id(prod_rid, -1)
	assert_false(prod_vs.camera_start(prod_rid), "Production VisionServer.camera_start must fail fast on negative/virtual device_id")
	prod_vs.camera_free(prod_rid)
	prod_vs.free()

	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	assert_true(vs.has_method("inject_texture"), "Active headless VisionServer singleton must be MockVisionServer with inject_texture")
	var orig_cam_rid = gs.get_camera_vision_rid()

	var img_path = "tests/resources/self_center.jpg"
	if not FileAccess.file_exists(img_path):
		img_path = "../tests/resources/self_center.jpg"
	var img = Image.load_from_file(img_path)
	assert_not_null(img, "self_center.jpg must load")
	var tex = ImageTexture.create_from_image(img)

	var cam_rid = vs.camera_create()
	vs.camera_set_device_id(cam_rid, -1)
	vs.camera_set_resolution(cam_rid, img.get_width(), img.get_height())
	vs.camera_start(cam_rid)
	gs.set_camera_vision_rid(cam_rid)
	assert_true(gs.start_tracking(), "start_tracking must succeed for timestamp monotonicity test")
	gs.start_processing()
	gs.reset()

	var timestamps: Array = []
	var ts_cb = func(gf: GazeFrame):
		timestamps.append(gf.timestamp)
	gs.gaze_frame_ready.connect(ts_cb)

	for _i in range(2):
		vs.inject_texture(cam_rid, tex)
		gs.trigger_process()
		await gs.gaze_frame_ready

	gs.gaze_frame_ready.disconnect(ts_cb)
	assert_gte(timestamps.size(), 2, "Must receive at least two completed GazeFrame timestamps")
	if timestamps.size() >= 2:
		assert_gt(float(timestamps[0]), 0.0, "Injected frame timestamp must be positive")
		assert_gt(float(timestamps[1]), float(timestamps[0]), "Consecutive MockVisionServer injections must produce strictly increasing monotonic timestamps")

	gs.stop_processing()
	gs.stop_tracking(true)
	vs.camera_stop(cam_rid)
	vs.camera_free(cam_rid)
	gs.set_camera_vision_rid(orig_cam_rid)
	gs.reset()

func test_5_3_reentrant_signals_and_event_factory_no_deadlock():
	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	var orig_cam_rid = gs.get_camera_vision_rid()
	var orig_factory = gs.get_event_factory()
	var orig_profile = gs.get_device_profile()

	var img_path = "tests/resources/self_center.jpg"
	if not FileAccess.file_exists(img_path):
		img_path = "../tests/resources/self_center.jpg"
	var img = Image.load_from_file(img_path)
	assert_not_null(img, "self_center.jpg must load")
	var tex = ImageTexture.create_from_image(img)

	var custom_factory = ReentrantTestFactory.new()
	custom_factory.server = gs
	gs.set_event_factory(custom_factory)

	var counts = {"began": 0, "ready": 0}
	var began_cb = func(_gf: GazeFrame):
		counts["began"] += 1
		var _hp: Vector3 = gs.get_head_position()
		var _sp: Vector2 = gs.get_gaze_screen_px(true)
	var ready_cb = func(_gf: GazeFrame):
		counts["ready"] += 1
		var _hp: Vector3 = gs.get_head_position()
		var _sp: Vector2 = gs.get_gaze_screen_px(false)
		if counts["ready"] == 2:
			gs.reset()

	gs.gaze_frame_began.connect(began_cb)
	gs.gaze_frame_ready.connect(ready_cb)

	var cam_rid = vs.camera_create()
	vs.camera_set_device_id(cam_rid, -1)
	vs.camera_set_resolution(cam_rid, img.get_width(), img.get_height())
	vs.camera_start(cam_rid)
	gs.set_camera_vision_rid(cam_rid)
	assert_true(gs.start_tracking(), "start_tracking must succeed for reentrancy test")
	gs.start_processing()
	gs.reset()

	var frame_ids: Array = []
	for _i in range(2):
		vs.inject_texture(cam_rid, tex)
		gs.trigger_process()
		await gs.gaze_frame_ready
		var ev = gs.get_most_recent_event()
		if ev:
			frame_ids.append(ev.get_frame_id())

	gs.gaze_frame_began.disconnect(began_cb)
	gs.gaze_frame_ready.disconnect(ready_cb)

	assert_eq(counts["began"], 2, "gaze_frame_began callback must execute twice without deadlock")
	assert_eq(counts["ready"], 2, "gaze_frame_ready callback must execute twice (including gs.reset()) without deadlock")
	assert_gte(custom_factory.invocations, 2, "Reentrant GazeEventFactory must execute without deadlock")
	assert_true(custom_factory.reentrant_profile_ok, "Reentrant GazeEventFactory must read non-null device_profile")
	assert_eq(frame_ids.size(), 2, "Must record two events with advancing frame_ids")
	if frame_ids.size() == 2:
		assert_gt(int(frame_ids[1]), int(frame_ids[0]), "frame_id must strictly increase across consecutive frames")

	gs.stop_processing()
	gs.stop_tracking(true)
	vs.camera_stop(cam_rid)
	vs.camera_free(cam_rid)
	gs.set_camera_vision_rid(orig_cam_rid)
	gs.set_event_factory(orig_factory)
	gs.set_device_profile(orig_profile)
	gs.reset()


func test_camera_placement_step_claims_and_releases_debug_outputs() -> void:
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs)
	assert_false(gs.is_debug_outputs_requested(), "Precondition: debug outputs must be inactive")

	var step_scene: PackedScene = load("res://addons/godot-gaze/calibration/camera_placement_step.tscn")
	var step = step_scene.instantiate()
	add_child_autofree(step)

	var profile = GazeDeviceProfile.create_system_guess()
	step.start_step(profile)
	assert_true(gs.is_debug_outputs_requested(), "CameraPlacementStep.start_step must request debug outputs for preview texture")

	step.complete_step()
	assert_false(gs.is_debug_outputs_requested(), "CameraPlacementStep.complete_step must release debug outputs")

	step.start_step(profile)
	assert_true(gs.is_debug_outputs_requested(), "CameraPlacementStep.start_step must re-claim debug outputs")
	step.cancel_step()
	assert_false(gs.is_debug_outputs_requested(), "CameraPlacementStep.cancel_step must release debug outputs")


func test_tracking_stability_settings_and_server_overrides() -> void:
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs)

	assert_true(ProjectSettings.has_setting("gaze/config/roll_hint_hysteresis_deg"))
	assert_true(ProjectSettings.has_setting("gaze/config/tracking_roi_lm_ratio_min"))
	assert_true(ProjectSettings.has_setting("gaze/config/tracking_roi_lm_ratio_max"))
	assert_almost_eq(float(ProjectSettings.get_setting("gaze/config/roll_hint_hysteresis_deg")), 1.0, 1e-4)
	assert_almost_eq(float(ProjectSettings.get_setting("gaze/config/tracking_roi_lm_ratio_min")), 0.55, 1e-4)
	assert_almost_eq(float(ProjectSettings.get_setting("gaze/config/tracking_roi_lm_ratio_max")), 1.15, 1e-4)

	var orig_hyst: float = gs.get_roll_hint_hysteresis_deg()
	var orig_min: float = gs.get_tracking_roi_lm_ratio_min()
	var orig_max: float = gs.get_tracking_roi_lm_ratio_max()

	assert_almost_eq(orig_hyst, 1.0, 1e-4)
	assert_almost_eq(orig_min, 0.55, 1e-4)
	assert_almost_eq(orig_max, 1.15, 1e-4)

	gs.roll_hint_hysteresis_deg = 4.5
	assert_almost_eq(gs.get_roll_hint_hysteresis_deg(), 4.5, 1e-4)
	gs.set_roll_hint_hysteresis_deg(0.0)
	assert_almost_eq(gs.roll_hint_hysteresis_deg, 0.0, 1e-4)

	gs.tracking_roi_lm_ratio_max = 1.25
	gs.tracking_roi_lm_ratio_min = 0.50
	assert_almost_eq(gs.get_tracking_roi_lm_ratio_min(), 0.50, 1e-4)
	assert_almost_eq(gs.get_tracking_roi_lm_ratio_max(), 1.25, 1e-4)

	var cfg := GazePipelineConfig.new()
	assert_almost_eq(cfg.roll_hint_hysteresis_deg, 1.0, 1e-4)
	assert_almost_eq(cfg.tracking_roi_lm_ratio_min, 0.55, 1e-4)
	assert_almost_eq(cfg.tracking_roi_lm_ratio_max, 1.15, 1e-4)
	cfg.roll_hint_hysteresis_deg = 2.0
	cfg.tracking_roi_lm_ratio_max = 1.30
	cfg.tracking_roi_lm_ratio_min = 0.48
	assert_almost_eq(cfg.get_roll_hint_hysteresis_deg(), 2.0, 1e-4)
	assert_almost_eq(cfg.get_tracking_roi_lm_ratio_min(), 0.48, 1e-4)
	assert_almost_eq(cfg.get_tracking_roi_lm_ratio_max(), 1.30, 1e-4)

	gs.set_roll_hint_hysteresis_deg(orig_hyst)
	gs.set_tracking_roi_lm_ratio_min(orig_min)
	gs.set_tracking_roi_lm_ratio_max(orig_max)


func test_camera_permission_status_enum_and_signal_forwarding() -> void:
	var gs = Engine.get_singleton("GazeServer")
	var vs = Engine.get_singleton("VisionServer")
	assert_not_null(gs)
	assert_not_null(vs)
	assert_eq(vs.get_class(), "MockVisionServer")

	assert_eq(GazeServer.CAMERA_PERMISSION_UNKNOWN, 0)
	assert_eq(GazeServer.CAMERA_PERMISSION_PROMPTING, 1)
	assert_eq(GazeServer.CAMERA_PERMISSION_GRANTED, 2)
	assert_eq(GazeServer.CAMERA_PERMISSION_DENIED, 3)
	assert_eq(GazeServer.CAMERA_PERMISSION_RESTRICTED, 4)
	assert_eq(GazeServer.CAMERA_PERMISSION_TIMED_OUT, 5)

	var seen: Array[int] = []
	var cb := func(status: int) -> void:
		seen.append(status)
	gs.camera_permission_changed.connect(cb)

	vs.clear_simulated_permission_status()
	seen.clear()
	assert_eq(gs.get_camera_permission_status(), GazeServer.CAMERA_PERMISSION_UNKNOWN)

	# PROMPTING -> DENIED with duplicate suppression
	vs.set_simulated_permission_status(GazeServer.CAMERA_PERMISSION_PROMPTING)
	vs.set_simulated_permission_status(GazeServer.CAMERA_PERMISSION_PROMPTING)
	vs.set_simulated_permission_status(GazeServer.CAMERA_PERMISSION_DENIED)
	vs.set_simulated_permission_status(GazeServer.CAMERA_PERMISSION_DENIED)
	assert_eq(gs.get_camera_permission_status(), GazeServer.CAMERA_PERMISSION_DENIED)
	assert_eq(seen, [GazeServer.CAMERA_PERMISSION_PROMPTING, GazeServer.CAMERA_PERMISSION_DENIED])

	# start_processing fails while permission is DENIED / RESTRICTED / TIMED_OUT
	assert_false(gs.start_processing(), "start_processing must fail when camera permission is DENIED")
	vs.set_simulated_permission_status(GazeServer.CAMERA_PERMISSION_RESTRICTED)
	assert_false(gs.start_processing(), "start_processing must fail when camera permission is RESTRICTED")
	vs.set_simulated_permission_status(GazeServer.CAMERA_PERMISSION_TIMED_OUT)
	assert_false(gs.start_processing(), "start_processing must fail when camera permission is TIMED_OUT")

	# Transition to GRANTED emits signal and allows start_processing
	vs.set_simulated_permission_status(GazeServer.CAMERA_PERMISSION_GRANTED)
	assert_eq(gs.get_camera_permission_status(), GazeServer.CAMERA_PERMISSION_GRANTED)
	assert_true(gs.start_processing(), "start_processing must succeed when camera permission is GRANTED")

	gs.stop_processing()
	vs.clear_simulated_permission_status()
	assert_eq(gs.get_camera_permission_status(), GazeServer.CAMERA_PERMISSION_UNKNOWN)
	gs.camera_permission_changed.disconnect(cb)







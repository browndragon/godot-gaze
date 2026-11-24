extends "res://addons/gut/test.gd"

func test_gaze_server_camera_preview_refcounting():
	var gs = Engine.get_singleton("GazeServer")
	assert_not_null(gs, "GazeServer singleton must exist")
	
	# Initial state: preview should be inactive (refcount 0)
	assert_false(gs.is_camera_preview_requested(), "Preview should be inactive initially")

	# First consumer requests preview
	gs.camera_set_preview_requested(true)
	assert_true(gs.is_camera_preview_requested(), "Preview should be active after 1st request")

	# Second consumer requests preview
	gs.camera_set_preview_requested(true)
	assert_true(gs.is_camera_preview_requested(), "Preview should stay active after 2nd request")

	# First consumer releases preview -> still active because 1 consumer remains
	gs.camera_set_preview_requested(false)
	assert_true(gs.is_camera_preview_requested(), "Preview should stay active after 1 release")

	# Second consumer releases preview -> inactive
	gs.camera_set_preview_requested(false)
	assert_false(gs.is_camera_preview_requested(), "Preview should be inactive after all consumers release")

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
	var landmarks = gs.get_face_landmarks()
	assert_not_null(landmarks, "get_face_landmarks should return a PackedVector2Array")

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
	assert_true(ProjectSettings.has_setting("gaze/pointing/mouse_emulation_dwell_sec"), "gaze/pointing/mouse_emulation_dwell_sec must be registered")
	assert_true(ProjectSettings.has_setting("gaze/pointing/mouse_emulation_transition_sec"), "gaze/pointing/mouse_emulation_transition_sec must be registered")
	
	var default_dwell = ProjectSettings.get_setting("gaze/pointing/mouse_emulation_dwell_sec")
	assert_almost_eq(default_dwell, 1.5, 0.01, "Default dwell setting should be 1.5 seconds")
	
	var default_trans = ProjectSettings.get_setting("gaze/pointing/mouse_emulation_transition_sec")
	assert_almost_eq(default_trans, 0.3, 0.01, "Default transition setting should be 0.3 seconds")
	
	# Default runtime getter checks
	assert_almost_eq(gs.get_mouse_emulation_dwell_sec(), 1.5, 0.01, "GazeServer default dwell should be 1.5 seconds")
	assert_almost_eq(gs.get_mouse_emulation_transition_sec(), 0.3, 0.01, "GazeServer default transition should be 0.3 seconds")
	
	# Runtime modifications
	gs.set_mouse_emulation_dwell_sec(3.5)
	assert_almost_eq(gs.get_mouse_emulation_dwell_sec(), 3.5, 0.01, "GazeServer should reflect updated dwell")
	
	gs.set_mouse_emulation_transition_sec(0.5)
	assert_almost_eq(gs.get_mouse_emulation_transition_sec(), 0.5, 0.01, "GazeServer should reflect updated transition")
	
	# Reset
	gs.set_mouse_emulation_dwell_sec(1.5)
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





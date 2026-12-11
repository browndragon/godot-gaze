extends "res://addons/gut/test.gd"

func test_mouse_emulation_configuration_and_synthetic_event_tagging():
	var gs = Engine.get_singleton("GazeServer")
	var gds = Engine.get_singleton("GazeDisplayServer")
	assert_not_null(gs)
	assert_not_null(gds)

	var orig_gaze_from_mouse = gs.get_emulate_gaze_from_mouse()
	var orig_mouse_from_gaze = gs.get_emulate_mouse_from_gaze()
	var orig_still_dur = gs.get_mouse_stillness_duration()
	var orig_still_thresh = gs.get_mouse_stillness_threshold_px()
	var orig_trans = gs.get_mouse_emulation_transition_sec()
	var orig_clamp = gs.is_clamping_by_default()

	gs.set_emulate_gaze_from_mouse(true)
	assert_true(gs.get_emulate_gaze_from_mouse())
	gs.set_emulate_gaze_from_mouse(false)
	assert_false(gs.get_emulate_gaze_from_mouse())

	gs.set_emulate_mouse_from_gaze(false)
	assert_false(gs.get_emulate_mouse_from_gaze())
	gs.set_emulate_mouse_from_gaze(true)
	assert_true(gs.get_emulate_mouse_from_gaze())

	gs.set_mouse_stillness_duration(0.25)
	assert_almost_eq(gs.get_mouse_stillness_duration(), 0.25, 0.001)
	gs.set_mouse_stillness_threshold_px(3.5)
	assert_almost_eq(gs.get_mouse_stillness_threshold_px(), 3.5, 0.001)
	gs.set_mouse_emulation_transition_sec(0.15)
	assert_almost_eq(gs.get_mouse_emulation_transition_sec(), 0.15, 0.001)

	gs.set_default_clamping(false)
	assert_false(gs.is_clamping_by_default())
	gs.set_default_clamping(true)
	assert_true(gs.is_clamping_by_default())

	var regular_motion = InputEventMouseMotion.new()
	regular_motion.device = 0
	assert_false(GazeServer.is_synthetic_mouse_event(regular_motion), "Hardware mouse event must not be flagged synthetic")

	var synthetic_motion = InputEventMouseMotion.new()
	synthetic_motion.device = GazeServer.DEVICE_ID_GAZE_SYNTHETIC
	assert_true(GazeServer.is_synthetic_mouse_event(synthetic_motion), "DEVICE_ID_GAZE_SYNTHETIC must be flagged synthetic")

	# Restore settings
	gs.set_emulate_gaze_from_mouse(orig_gaze_from_mouse)
	gs.set_emulate_mouse_from_gaze(orig_mouse_from_gaze)
	gs.set_mouse_stillness_duration(orig_still_dur)
	gs.set_mouse_stillness_threshold_px(orig_still_thresh)
	gs.set_mouse_emulation_transition_sec(orig_trans)
	gs.set_default_clamping(orig_clamp)

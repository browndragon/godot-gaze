extends "res://addons/gut/test.gd"

const WizardScene = preload("res://addons/godot-gaze/calibration/gaze_calibration_wizard.tscn")

func test_device_profile_serialization_mutators_and_signals():
	var cases = [
		{
			"pixel_pitch_mm": Vector2(0.28, 0.28),
			"logical_size_px": Vector2i(1920, 1080),
			"camera_offset_mm": Vector3(12.5, -5.0, 20.0),
			"camera_roll_deg": -3.5,
			"camera_hfov_deg": 65.0,
		},
		{
			"pixel_pitch_mm": Vector2(0.05, 0.05),
			"logical_size_px": Vector2i(3840, 2160),
			"camera_offset_mm": Vector3(-50.0, 150.0, 10.0),
			"camera_roll_deg": 90.0,
			"camera_hfov_deg": 80.0,
		},
	]

	for i in range(cases.size()):
		var dev_path = "user://gut_gaze_profile_%d.tres" % i
		var c = cases[i]
		var profile = GazeDeviceProfile.new()
		profile.set_pixel_pitch_mm(c["pixel_pitch_mm"])
		profile.set_logical_size_px(c["logical_size_px"])
		profile.set_camera_offset_mm(c["camera_offset_mm"])
		profile.set_camera_roll_deg(c["camera_roll_deg"])
		profile.set_camera_hfov_deg(c["camera_hfov_deg"])

		assert_eq(ResourceSaver.save(profile, dev_path), OK)
		var loaded = ResourceLoader.load(dev_path, "", ResourceLoader.CACHE_MODE_REPLACE)
		assert_true(loaded is GazeDeviceProfile)
		assert_lt((loaded.pixel_pitch_mm - c["pixel_pitch_mm"]).length(), 0.0001)
		assert_eq(loaded.logical_size_px, c["logical_size_px"])
		assert_lt((loaded.camera_offset_mm - c["camera_offset_mm"]).length(), 0.0001)
		assert_almost_eq(loaded.camera_roll_deg, c["camera_roll_deg"], 0.0001)
		assert_almost_eq(loaded.camera_hfov_deg, c["camera_hfov_deg"], 0.0001)

	var p = GazeDeviceProfile.new()
	var changed_count = [0]
	p.changed.connect(func(): changed_count[0] += 1)
	p.set_logical_size_px(Vector2i(1000, 500))
	p.set_pixel_pitch_mm(Vector2(0.5, 0.5))
	assert_almost_eq(p.get_physical_size_mm().x, 500.0, 0.01)
	assert_almost_eq(p.get_physical_size_mm().y, 250.0, 0.01)
	assert_almost_eq(p.get_dpi().x, 50.8, 0.1)

	p.set_physical_size_mm(Vector2(200.0, 100.0))
	assert_almost_eq(p.get_pixel_pitch_mm().x, 0.2, 0.001)
	p.calibrate_from_card_width(400.0, 85.603)
	assert_almost_eq(p.get_pixel_pitch_mm().x, 85.603 / 400.0, 0.0001)
	assert_eq(changed_count[0], 4)

	assert_almost_eq(GazeDeviceProfile.get_focal_length_under_scaling(1000.0, 100.0, 200.0), 2000.0, 0.01)
	assert_gt(GazeDeviceProfile.get_card_width_px(65.0, 500.0, 1280.0, 85.603), 0.0)
	var hfov = GazeDeviceProfile.diagonal_to_horizontal_fov(78.0, 16.0, 9.0)
	assert_true(hfov > 0.0 and hfov < 78.0)

	var guess = GazeDeviceProfile.create_system_guess()
	assert_true(guess is GazeDeviceProfile)
	assert_gt(guess.get_logical_size_px().x, 0)
	assert_gt(guess.get_physical_size_mm().x, 0.0)

func test_calibration_wizard_scene_step_progression_and_cancel():
	var wizard = WizardScene.instantiate()
	assert_not_null(wizard)
	wizard.auto_save_to_user_dir = false
	add_child(wizard)

	var canceled = [false]
	wizard.wizard_canceled.connect(func(): canceled[0] = true)

	var p = GazeDeviceProfile.create_system_guess()
	wizard.start_wizard(p)
	assert_true(wizard.display_size_step.visible, "Step 0 (DisplaySizeStep) must be visible on start")
	assert_false(wizard.screen_placement_step.visible)
	assert_false(wizard.camera_placement_step.visible)

	wizard._on_step_finished(p)
	assert_false(wizard.display_size_step.visible)
	assert_true(wizard.screen_placement_step.visible, "Step 1 (ScreenPlacementStep) must follow DisplaySizeStep")

	wizard._on_step_canceled()
	assert_true(canceled[0], "wizard_canceled must emit when step cancels")

	remove_child(wizard)
	wizard.free()

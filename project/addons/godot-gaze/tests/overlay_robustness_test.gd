# res://addons/godot-gaze/tests/overlay_robustness_test.gd
extends SceneTree

# Mock subclass to capture drawing coordinates and prevent canvas errors in headless mode
class MockDebugCamFeed extends "res://addons/godot-gaze/debug_cam_feed.gd":
	var draw_circle_calls = []
	var draw_line_calls = []

	func gd_draw_circle(pos: Vector2, radius: float, color: Color):
		draw_circle_calls.append({"position": pos, "radius": radius, "color": color})

	func gd_draw_line(from: Vector2, to: Vector2, color: Color, width: float):
		draw_line_calls.append({"from": from, "to": to, "color": color, "width": width})

	func gd_draw_rect(_rect: Rect2, _color: Color, _filled: bool = true, _width: float = -1.0):
		pass

	func gd_draw_polygon(_points: PackedVector2Array, _colors: PackedColorArray):
		pass

	func gd_draw_arc(_center: Vector2, _radius: float, _start_angle: float, _end_angle: float, _point_count: int, _color: Color, _width: float = -1.0, _antialiased: bool = false):
		pass

	func gd_draw_string(_font, _pos: Vector2, _text: String, _align = 0, _width: float = -1.0, _size: int = 16, _col: Color = Color.WHITE):
		pass

	func clear_draw_calls():
		draw_circle_calls.clear()
		draw_line_calls.clear()

func _init():
	print("=================== OVERLAY ROBUSTNESS & LEAK TESTS ===================")
	
	var scene_path = "res://addons/godot-gaze/debug_cam_feed.tscn"
	var overlay_scene = load(scene_path)
	if overlay_scene == null:
		printerr("FAIL: Unable to load debug_cam_feed.tscn")
		quit(1)
		return
		
	# Test 1: Instantiation and tree lifecycle
	print("Test 1: Overlay instantiation and tree lifecycle...")
	var overlay1 = overlay_scene.instantiate()
	root.add_child(overlay1)
	overlay1._process(0.016)
	overlay1.queue_redraw()
	root.remove_child(overlay1)
	overlay1.free()
	print("Test 1 Passed: Lifecycle cleanly handled.")

	# Test 2: Preview state updates on tree visibility
	print("Test 2: Preview state visibility check...")
	var overlay2 = overlay_scene.instantiate()
	root.add_child(overlay2)
	overlay2.visible = true
	overlay2._update_preview_state()
	var gs = Engine.get_singleton("GazeServer")
	if gs and not gs.is_debug_outputs_requested():
		printerr("FAIL: Debug outputs requested was not set to true when overlay is visible")
		quit(1)
		return
	overlay2.visible = false
	overlay2._update_preview_state()
	if gs and gs.is_debug_outputs_requested():
		printerr("FAIL: Debug outputs requested was not set to false when overlay is hidden")
		quit(1)
		return
	root.remove_child(overlay2)
	overlay2.free()
	print("Test 2 Passed: Preview state tracking verified.")

	# Test 3: Aspect-Ratio Drawing Math Verification
	print("Test 3: Verifying get_texture_drawn_rect math logic...")
	var overlay3 = overlay_scene.instantiate()
	root.add_child(overlay3)
	var cam_rect_3 = overlay3.get_texture_rect("CameraFeedRect")
	if cam_rect_3.stretch_mode != TextureRect.STRETCH_KEEP_ASPECT_CENTERED:
		printerr("FAIL: CameraFeedRect must default to STRETCH_KEEP_ASPECT_CENTERED (5), got ", cam_rect_3.stretch_mode)
		quit(1)
		return
	if cam_rect_3.get_parent():
		cam_rect_3.get_parent().remove_child(cam_rect_3)
	cam_rect_3.custom_minimum_size = Vector2(0, 0)
	cam_rect_3.size = Vector2(800, 600)
	cam_rect_3.stretch_mode = TextureRect.STRETCH_KEEP_ASPECT_CENTERED
	
	# Case A: Same aspect ratio (4:3)
	var tex_a = ImageTexture.create_from_image(Image.create(400, 300, false, Image.FORMAT_RGB8))
	cam_rect_3.texture = tex_a
	var rect_a = overlay3.get_texture_drawn_rect(cam_rect_3)
	print("  Case A (400x300 inside 800x600) -> ", rect_a)
	if rect_a.position != Vector2(0, 0) or rect_a.size != Vector2(800, 600):
		printerr("FAIL: Case A texture drawn rect incorrect")
		quit(1)
		return
		
	# Case B: Narrow texture (pillarboxed)
	var tex_b = ImageTexture.create_from_image(Image.create(200, 300, false, Image.FORMAT_RGB8))
	cam_rect_3.texture = tex_b
	var rect_b = overlay3.get_texture_drawn_rect(cam_rect_3)
	print("  Case B (200x300 inside 800x600) -> ", rect_b)
	if abs(rect_b.position.x - 200.0) > 0.01 or rect_b.position.y != 0.0 or abs(rect_b.size.x - 400.0) > 0.01 or rect_b.size.y != 600.0:
		printerr("FAIL: Case B texture drawn rect incorrect")
		quit(1)
		return
		
	# Case C: Wide texture (letterboxed)
	var tex_c = ImageTexture.create_from_image(Image.create(600, 300, false, Image.FORMAT_RGB8))
	cam_rect_3.texture = tex_c
	var rect_c = overlay3.get_texture_drawn_rect(cam_rect_3)
	print("  Case C (600x300 inside 800x600) -> ", rect_c)
	if rect_c.position.x != 0.0 or abs(rect_c.position.y - 100.0) > 0.01 or rect_c.size.x != 800.0 or abs(rect_c.size.y - 400.0) > 0.01:
		printerr("FAIL: Case C texture drawn rect incorrect")
		quit(1)
		return
		
	# Case D: Zero height rectangle (800x0)
	cam_rect_3.size = Vector2(800, 0)
	var rect_d = overlay3.get_texture_drawn_rect(cam_rect_3)
	if rect_d.position != Vector2(0, 0) or rect_d.size != Vector2(0, 0):
		printerr("FAIL: Case D texture drawn rect incorrect")
		quit(1)
		return

	# Case E: Zero dimension rectangle (0x0)
	cam_rect_3.size = Vector2(0, 0)
	var rect_e = overlay3.get_texture_drawn_rect(cam_rect_3)
	if rect_e.position != Vector2(0, 0) or rect_e.size != Vector2(0, 0):
		printerr("FAIL: Case E texture drawn rect incorrect")
		quit(1)
		return
		
	root.remove_child(overlay3)
	overlay3.free()
	cam_rect_3.free()
	print("Test 3 Passed: Aspect-Ratio Drawing Math verified.")

	# Test 4: Memory Leak Verification
	print("Test 4: Running setup/teardown in loop to check memory/object leaks...")
	for i in range(10):
		var temp_overlay = overlay_scene.instantiate()
		temp_overlay._process(0.016)
		temp_overlay.free()

	var obj_baseline = Performance.get_monitor(Performance.OBJECT_COUNT)
	print("  Baseline Object Count: ", obj_baseline)
	
	for i in range(100):
		var temp_overlay = overlay_scene.instantiate()
		temp_overlay._process(0.016)
		temp_overlay.free()

	var obj_end = Performance.get_monitor(Performance.OBJECT_COUNT)
	print("  End Object Count: ", obj_end)
	var diff = obj_end - obj_baseline
	print("  Object Count Difference: ", diff)
	
	if diff > 5:
		printerr("FAIL: Memory/Object leak detected! Object count increased by: ", diff)
		quit(1)
		return
		
	print("Test 4 Passed: No memory/object leaks detected.")

	# Test 5: Real DebugCamFeed Overlay Drawing Against Live GazeServer Output
	print("Test 5: Verification of real DebugCamFeed overlay drawing...")
	var vs = Engine.get_singleton("VisionServer")
	var cam_rid = vs.camera_create()
	vs.camera_set_device_id(cam_rid, -1)
	vs.camera_set_resolution(cam_rid, 1440, 960)
	vs.camera_start(cam_rid)
	var orig_cam_rid = gs.get_camera_vision_rid()
	gs.set_camera_vision_rid(cam_rid)

	var test_feed = MockDebugCamFeed.new()
	var panel = Panel.new()
	panel.name = "Panel"
	test_feed.add_child(panel)

	var mock_cam_rect = TextureRect.new()
	mock_cam_rect.name = "CameraFeedRect"
	panel.add_child(mock_cam_rect)

	var face_img = Image.new()
	var load_err = face_img.load("../tests/resources/self_center.jpg")
	if load_err != OK:
		load_err = face_img.load("res://test_resources/self_center.jpg")
	if load_err != OK:
		printerr("FAIL: Unable to load self_center.jpg for overlay test: ", load_err)
		quit(1)
		return
	var tex = ImageTexture.create_from_image(face_img)
	mock_cam_rect.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	mock_cam_rect.texture = tex
	mock_cam_rect.size = Vector2(720, 480)
	mock_cam_rect.stretch_mode = TextureRect.STRETCH_KEEP_ASPECT_CENTERED

	var overlay_ctrl = Control.new()
	test_feed.add_child(overlay_ctrl)
	test_feed.landmark_overlay = overlay_ctrl
	root.add_child(test_feed)
	if not gs.start_processing():
		printerr("FAIL: GazeServer.start_processing() failed in overlay test")
		quit(1)
		return

	var got_face = false
	for _step in range(100):
		vs.inject_texture(cam_rid, tex)
		gs.trigger_process()
		OS.delay_msec(10)
		var ev = gs.get_most_recent_event()
		if ev is InputEventGaze and ev.is_face_tracked() and gs.get_face_landmarks_2d().size() == 35:
			got_face = true
			break

	if not got_face:
		printerr("FAIL: Timeout waiting for tracked face event in overlay test")
		quit(1)
		return

	test_feed.clear_draw_calls()
	test_feed._on_overlay_draw()
	print("  Drawn landmark circles: ", test_feed.draw_circle_calls.size(), " | lines: ", test_feed.draw_line_calls.size())
	if test_feed.draw_circle_calls.size() < 35 or test_feed.draw_line_calls.is_empty():
		printerr("FAIL: DebugCamFeed._on_overlay_draw did not render expected landmarks/wireframe")
		quit(1)
		return

	for c in test_feed.draw_circle_calls:
		var pt: Vector2 = c["position"]
		if not pt.is_finite() or pt.x < 0.0 or pt.x > 720.0 or pt.y < 0.0 or pt.y > 480.0:
			printerr("FAIL: Drawn landmark out of bounds: ", pt)
			quit(1)
			return

	gs.stop_processing()
	gs.reset()
	test_feed.clear_draw_calls()
	test_feed._on_overlay_draw()
	if not test_feed.draw_circle_calls.is_empty():
		printerr("FAIL: DebugCamFeed rendered landmarks after GazeServer.reset()")
		quit(1)
		return

	root.remove_child(test_feed)
	test_feed.free()
	gs.set_camera_vision_rid(orig_cam_rid)
	vs.camera_free(cam_rid)
	print("Test 5 Passed: Real DebugCamFeed overlay projection and reset guard verified.")

	print("==================================================================")
	print("ALL overlay robustness tests PASSED!")
	print("==================================================================")
	quit(0)

extends "res://addons/godot-gaze/calibration/gaze_calibration_step.gd"

enum CameraMountEdge {
	TOP = 0,
	RIGHT = 1,
	BOTTOM = 2,
	LEFT = 3
}

@onready var top_btn: Button = $VBoxContainer/BezelContainer/TopButton
@onready var right_btn: Button = $VBoxContainer/BezelContainer/RightButton
@onready var bottom_btn: Button = $VBoxContainer/BezelContainer/BottomButton
@onready var left_btn: Button = $VBoxContainer/BezelContainer/LeftButton
@onready var status_label: Label = $VBoxContainer/StatusLabel
@onready var rot_0_btn: Button = $VBoxContainer/RotationContainer/Rot0Button
@onready var rot_90_btn: Button = $VBoxContainer/RotationContainer/Rot90Button
@onready var rot_180_btn: Button = $VBoxContainer/RotationContainer/Rot180Button
@onready var rot_270_btn: Button = $VBoxContainer/RotationContainer/Rot270Button
@onready var preview_rect: TextureRect = $VBoxContainer/PreviewTextureRect
@onready var confirm_btn: Button = $VBoxContainer/ButtonContainer/ConfirmButton
@onready var cancel_btn: Button = $VBoxContainer/ButtonContainer/CancelButton

var selected_edge: CameraMountEdge = CameraMountEdge.TOP
var selected_roll_deg: int = 0
var _preview_texture: ImageTexture = null
var _debug_outputs_claimed: bool = false

func _set_debug_outputs_claimed(claimed: bool) -> void:
	if claimed == _debug_outputs_claimed:
		return
	_debug_outputs_claimed = claimed
	var gs = Engine.get_singleton("GazeServer")
	if gs and gs.has_method("set_debug_outputs_requested"):
		gs.set_debug_outputs_requested(claimed)

func _exit_tree() -> void:
	_set_debug_outputs_claimed(false)


func _ready() -> void:
	if top_btn:
		top_btn.pressed.connect(func(): _select_edge(CameraMountEdge.TOP))
	if right_btn:
		right_btn.pressed.connect(func(): _select_edge(CameraMountEdge.RIGHT))
	if bottom_btn:
		bottom_btn.pressed.connect(func(): _select_edge(CameraMountEdge.BOTTOM))
	if left_btn:
		left_btn.pressed.connect(func(): _select_edge(CameraMountEdge.LEFT))
	if rot_0_btn:
		rot_0_btn.pressed.connect(func(): _select_roll(0))
	if rot_90_btn:
		rot_90_btn.pressed.connect(func(): _select_roll(90))
	if rot_180_btn:
		rot_180_btn.pressed.connect(func(): _select_roll(180))
	if rot_270_btn:
		rot_270_btn.pressed.connect(func(): _select_roll(270))
	if confirm_btn:
		confirm_btn.pressed.connect(_on_confirm_pressed)
	if cancel_btn:
		cancel_btn.pressed.connect(_on_cancel_pressed)
	_update_ui()

func _normalize_roll_quadrant(roll_deg: float) -> int:
	var q: int = int(round(roll_deg / 90.0)) % 4
	if q < 0:
		q += 4
	return q * 90

func _process(_delta: float) -> void:
	if not is_visible_in_tree() or preview_rect == null:
		return
	var gs = Engine.get_singleton("GazeServer")
	if not gs or not gs.has_method("get_camera_texture"):
		preview_rect.visible = false
		return
	var tex = gs.get_camera_texture()
	if tex == null:
		preview_rect.visible = false
		return
	var current_profile_roll: int = _normalize_roll_quadrant(profile.get_camera_roll_deg()) if profile else 0
	var delta_roll: int = (selected_roll_deg - current_profile_roll + 360) % 360
	if delta_roll == 0:
		preview_rect.texture = tex
		preview_rect.visible = true
		return
	var img: Image = tex.get_image()
	if img == null or img.is_empty():
		preview_rect.visible = false
		return
	var rotated: Image = img.duplicate()
	if delta_roll == 90:
		rotated.rotate_90(CLOCKWISE)
	elif delta_roll == 180:
		rotated.rotate_180()
	elif delta_roll == 270:
		rotated.rotate_90(COUNTERCLOCKWISE)
	if _preview_texture == null or _preview_texture.get_size() != Vector2(rotated.get_size()):
		_preview_texture = ImageTexture.create_from_image(rotated)
	else:
		_preview_texture.update(rotated)
	preview_rect.texture = _preview_texture
	preview_rect.visible = true

func start_step(p_profile: GazeDeviceProfile) -> void:
	super.start_step(p_profile)
	_set_debug_outputs_claimed(true)
	if profile:
		var off = profile.get_camera_offset_mm()
		if off.x > 10.0:
			selected_edge = CameraMountEdge.RIGHT
		elif off.x < -10.0:
			selected_edge = CameraMountEdge.LEFT
		elif off.y > 10.0:
			selected_edge = CameraMountEdge.BOTTOM
		else:
			selected_edge = CameraMountEdge.TOP
		selected_roll_deg = _normalize_roll_quadrant(profile.get_camera_roll_deg())
	_update_ui()

func _select_edge(edge: CameraMountEdge) -> void:
	selected_edge = edge
	_update_ui()

func _select_roll(roll_deg: int) -> void:
	selected_roll_deg = _normalize_roll_quadrant(float(roll_deg))
	_update_ui()

func _update_ui() -> void:
	if top_btn:
		top_btn.flat = (selected_edge != CameraMountEdge.TOP)
	if right_btn:
		right_btn.flat = (selected_edge != CameraMountEdge.RIGHT)
	if bottom_btn:
		bottom_btn.flat = (selected_edge != CameraMountEdge.BOTTOM)
	if left_btn:
		left_btn.flat = (selected_edge != CameraMountEdge.LEFT)
	if rot_0_btn:
		rot_0_btn.flat = (selected_roll_deg != 0)
	if rot_90_btn:
		rot_90_btn.flat = (selected_roll_deg != 90)
	if rot_180_btn:
		rot_180_btn.flat = (selected_roll_deg != 180)
	if rot_270_btn:
		rot_270_btn.flat = (selected_roll_deg != 270)
	if status_label:
		var mount_text = ""
		match selected_edge:
			CameraMountEdge.TOP:
				mount_text = "Top Bezel Center (Screen-Center Anchor)"
			CameraMountEdge.RIGHT:
				mount_text = "Right Bezel (Rotated Device)"
			CameraMountEdge.BOTTOM:
				mount_text = "Bottom Bezel"
			CameraMountEdge.LEFT:
				mount_text = "Left Bezel (Rotated Device)"
		status_label.text = "Selected Mount: %s | Rotation: %d°" % [mount_text, selected_roll_deg]

func _on_confirm_pressed() -> void:
	if profile:
		var screen_w_mm = profile.get_physical_size_mm().x
		var screen_h_mm = profile.get_physical_size_mm().y
		match selected_edge:
			CameraMountEdge.TOP:
				profile.set_camera_offset_mm(Vector3(0.0, 0.0, 0.0))
			CameraMountEdge.RIGHT:
				profile.set_camera_offset_mm(Vector3(screen_w_mm * 0.5, 0.0, 0.0))
			CameraMountEdge.BOTTOM:
				profile.set_camera_offset_mm(Vector3(0.0, screen_h_mm * 0.5, 0.0))
			CameraMountEdge.LEFT:
				profile.set_camera_offset_mm(Vector3(-screen_w_mm * 0.5, 0.0, 0.0))
		profile.set_camera_roll_deg(float(selected_roll_deg))
	_set_debug_outputs_claimed(false)
	complete_step()

func _on_cancel_pressed() -> void:
	_set_debug_outputs_claimed(false)
	cancel_step()

func complete_step() -> void:
	_set_debug_outputs_claimed(false)
	super.complete_step()

func cancel_step() -> void:
	_set_debug_outputs_claimed(false)
	super.cancel_step()

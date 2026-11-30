extends "res://addons/godot-gaze/calibration/gaze_calibration_step.gd"

@onready var card_rect: ColorRect = $CardContainer/CardRect
@onready var size_slider: HSlider = $VBoxContainer/SliderContainer/HSlider
@onready var value_label: Label = $VBoxContainer/SliderContainer/ValueLabel
@onready var info_label: Label = $VBoxContainer/InfoLabel
@onready var confirm_btn: Button = $VBoxContainer/ButtonContainer/ConfirmButton
@onready var cancel_btn: Button = $VBoxContainer/ButtonContainer/CancelButton

const CARD_WIDTH_MM: float = 85.603
const CARD_ASPECT: float = 53.98 / 85.603

func _ready() -> void:
	if size_slider:
		size_slider.value_changed.connect(_on_slider_value_changed)
	if confirm_btn:
		confirm_btn.pressed.connect(_on_confirm_pressed)
	if cancel_btn:
		cancel_btn.pressed.connect(_on_cancel_pressed)
	_update_card_display(350.0)

func _get_canvas_to_lpix_scale() -> float:
	var gds = Engine.get_singleton("GazeDisplayServer")
	var vp = get_viewport() if is_inside_tree() else null
	if gds and vp:
		var vp_w: float = vp.get_visible_rect().size.x
		var win_w: float = float(gds.get_window_rect_pixels().size.x)
		if vp_w > 0.0 and win_w > 0.0:
			return win_w / vp_w
	return 1.0

func start_step(p_profile: GazeDeviceProfile) -> void:
	super.start_step(p_profile)
	var scale: float = _get_canvas_to_lpix_scale()
	var initial_width_canvas: float = 350.0
	if profile and profile.get_pixel_pitch_mm().x > 0.0:
		var initial_width_lpix: float = CARD_WIDTH_MM / profile.get_pixel_pitch_mm().x
		initial_width_canvas = initial_width_lpix / max(scale, 1e-4)
	if size_slider:
		size_slider.value = initial_width_canvas
	_update_card_display(initial_width_canvas)

func _on_slider_value_changed(value: float) -> void:
	_update_card_display(value)

func _update_card_display(width_canvas: float) -> void:
	if card_rect:
		card_rect.custom_minimum_size = Vector2(width_canvas, width_canvas * CARD_ASPECT)
		card_rect.size = card_rect.custom_minimum_size
	var width_lpix: float = max(width_canvas * _get_canvas_to_lpix_scale(), 1.0)
	var pitch_mm: float = CARD_WIDTH_MM / width_lpix
	var dpi: float = 25.4 / pitch_mm
	if value_label:
		value_label.text = "Card Width: %d canvas (%d lpix) | Pitch: %.3f mm | DPI: %.1f" % [
			int(round(width_canvas)), int(round(width_lpix)), pitch_mm, dpi
		]

func _on_confirm_pressed() -> void:
	var width_canvas: float = size_slider.value if size_slider else 350.0
	var width_lpix: float = max(width_canvas * _get_canvas_to_lpix_scale(), 1.0)
	if profile:
		profile.calibrate_from_card_width(width_lpix, CARD_WIDTH_MM)
	complete_step()

func _on_cancel_pressed() -> void:
	cancel_step()

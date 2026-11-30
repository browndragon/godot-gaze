# Runs calibration, then immediately uses it for the testing toy.
extends Control

@export var calibration_scene_path: String = "res://addons/godot-gaze/calibration/gaze_calibration_wizard.tscn"
@export var test_scene_path: String = "res://addons/godot-gaze/tests/test.tscn"

@onready var calibration_scene = preload("res://addons/godot-gaze/calibration/gaze_calibration_wizard.tscn")
@onready var test_scene = preload("res://addons/godot-gaze/tests/test.tscn")

var current_scene_node: Node = null
var active_profile: GazeDeviceProfile = null

func _ready():
	load_calibration_scene()

func load_calibration_scene():
	if current_scene_node:
		current_scene_node.queue_free()
		current_scene_node = null

	var inst = calibration_scene.instantiate()
	current_scene_node = inst
	
	if inst.has_signal("wizard_completed"):
		inst.wizard_completed.connect(_on_wizard_completed)
	
	add_child(inst)
	if inst.has_method("start_wizard"):
		inst.start_wizard()

func _on_wizard_completed(p_profile: GazeDeviceProfile):
	active_profile = p_profile
	load_test_scene()

func load_test_scene():
	if current_scene_node:
		current_scene_node.queue_free()
		current_scene_node = null

	var inst = test_scene.instantiate()
	current_scene_node = inst
	
	var gs = Engine.get_singleton("GazeServer")
	if gs and active_profile != null:
		gs.set_device_profile(active_profile)
	
	add_child(inst)

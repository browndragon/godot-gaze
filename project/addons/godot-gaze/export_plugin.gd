# export_plugin.gd
@tool
extends EditorExportPlugin

const WEB_SRC_DIR := "res://addons/godot-gaze/bin/web"

func _get_name() -> String:
	return "GodotGazeExportPlugin"

func _copy_dir_recursive(src_dir_path: String, dst_dir_path: String) -> void:
	var src_dir := DirAccess.open(src_dir_path)
	if not src_dir:
		printerr("[GodotGaze] Failed to open web asset directory: ", src_dir_path)
		return
	var mk_err := DirAccess.make_dir_recursive_absolute(dst_dir_path)
	if mk_err != OK:
		printerr("[GodotGaze] Failed to create export web dir ", dst_dir_path, ": ", mk_err)
		return

	src_dir.list_dir_begin()
	while true:
		var entry := src_dir.get_next()
		if entry == "":
			break
		if entry.begins_with("."):
			continue
		var src_entry := src_dir_path.path_join(entry)
		var dst_entry := dst_dir_path.path_join(entry)
		if src_dir.current_is_dir():
			_copy_dir_recursive(src_entry, dst_entry)
		else:
			var cp_err := src_dir.copy(src_entry, dst_entry)
			if cp_err != OK:
				printerr("[GodotGaze] Failed to copy web runtime file ", src_entry, " -> ", dst_entry, ": ", cp_err)
			else:
				print("[GodotGaze] Copied web asset: ", dst_entry)
	src_dir.list_dir_end()

func _export_begin(features: PackedStringArray, is_debug: bool, path: String, flags: int):
	if features.has("web") or features.has("HTML5"):
		var export_dir := path.get_base_dir()
		if not DirAccess.dir_exists_absolute(ProjectSettings.globalize_path(WEB_SRC_DIR)):
			printerr("[GodotGaze] Missing compiled web worker bundle at: ", WEB_SRC_DIR)
			return
		_copy_dir_recursive(WEB_SRC_DIR, export_dir.path_join("web"))

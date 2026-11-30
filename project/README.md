# Godot Project Folder

This directory contains the Godot editor project, target resources, and the plugin addon itself.

## Directory Structure

- `addons/godot-gaze/`: The plugin addon directory that gets distributed to users.
  - `models/`: Pre-bundled ONNX Runtime `.ort` model weights.
  - `gaze.gdextension`: GDExtension configuration and library mapping metadata.
  - `calibration/`: Display Calibration Wizard (`gaze_calibration_wizard.tscn`).
  - `tests/`: Integration and GUT test scenes.
- `exports/`: Destination folder for exported builds (macOS, Android, Web).

#!/usr/bin/env bash
# scripts/export_android_test.sh
# Stages JPEG test fixtures into gitignored project/test_resources/ and exports the Android debug test APK.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

mkdir -p project/test_resources
find project/test_resources -mindepth 1 -delete
for f in "$REPO_ROOT"/tests/resources/*.jpg; do
    cp "$f" "$REPO_ROOT/project/test_resources/$(basename "$f")"
done

mkdir -p project/exports/android
rm -f project/exports/android/godot-gaze.apk

./scripts/godot.sh --headless --notest --timeout 180 --path "$REPO_ROOT/project" --export-debug "Android"

if [[ ! -f project/exports/android/godot-gaze.apk ]]; then
    echo "ERROR: Expected APK was not created at project/exports/android/godot-gaze.apk" >&2
    exit 1
fi
echo "Exported Android test APK: project/exports/android/godot-gaze.apk"

#!/usr/bin/env bash
# scripts/export_web_test.sh
# Stages JPEG test fixtures into gitignored project/test_resources/ and exports the WebTest preset.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

mkdir -p project/test_resources
find project/test_resources -mindepth 1 -delete
for f in "$REPO_ROOT"/tests/resources/*.jpg; do
    cp "$f" "$REPO_ROOT/project/test_resources/$(basename "$f")"
done

mkdir -p project/exports/web
rm -rf project/exports/web/*

./scripts/godot.sh --headless --notest --path "$REPO_ROOT/project" --export-debug WebTest exports/web/index.html

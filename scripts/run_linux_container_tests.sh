#!/usr/bin/env bash
# scripts/run_linux_container_tests.sh
# Builds and runs godot-gaze Linux native tests and Xvfb DisplayServerX11 E2E tests inside Colima Docker
# using the host's locally installed Godot 4.8.rc1 Linux export templates (no Godot download).

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

ARCH="${LINUX_TEST_ARCH:-arm64}"
IMAGE_TAG="godot-gaze-linux-test:${ARCH}"
LOG_DIR="build/tests/logs"
mkdir -p "$LOG_DIR"
XVFB_LOG="$LOG_DIR/linux_${ARCH}_xvfb.log"

DOCKERFILE_TMP="$(mktemp -t godot_gaze_linux_dockerfile.XXXXXX)"
trap 'rm -f "$DOCKERFILE_TMP"' EXIT

cat > "$DOCKERFILE_TMP" <<'EOF'
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    python3 \
    python3-pip \
    python3-flatbuffers \
    scons \
    patchelf \
    pkg-config \
    xvfb \
    x11-utils \
    libx11-dev \
    libxrandr-dev \
    libx11-6 \
    libxcursor1 \
    libxinerama1 \
    libxi6 \
    libxrandr2 \
    libxext6 \
    libxfixes3 \
    libgl1 \
    libglx-mesa0 \
    libegl1 \
    libfontconfig1 \
    libasound2t64 \
    git \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && git config --global --add safe.directory '*'
EOF

echo "Ensuring container image $IMAGE_TAG is built..."
docker build --platform "linux/${ARCH}" -t "$IMAGE_TAG" -f "$DOCKERFILE_TMP" "$REPO_ROOT"

BUILD_CMD=$(cat <<EOF
set -euo pipefail
cd /workspace
git config --global --add safe.directory '*' || true
export LD_LIBRARY_PATH="/workspace/project/addons/godot-gaze/bin/linux/${ARCH}:/workspace/project/addons/godot-gaze/bin:\${LD_LIBRARY_PATH:-}"

echo "=== 1. Building godot-gaze (platform=linux target=template_debug arch=${ARCH}) ==="
scons platform=linux target=template_debug arch=${ARCH}

echo "=== 2. Running C++ native tests inside Linux container ==="
scons tests/native platform=linux target=template_debug arch=${ARCH}
EOF
)

docker run --rm \
    --platform "linux/${ARCH}" \
    -v "$REPO_ROOT:/workspace" \
    "$IMAGE_TAG" \
    bash -lc "$BUILD_CMD"

echo "=== 3. Exporting LinuxTest debug package via local Godot ==="
mkdir -p project/test_resources
find project/test_resources -mindepth 1 -delete
for f in "$REPO_ROOT"/tests/resources/*.jpg; do
    cp "$f" "$REPO_ROOT/project/test_resources/$(basename "$f")"
done
mkdir -p project/exports/linux
rm -rf project/exports/linux/*
./scripts/godot.sh --headless --notest --timeout 180 --path "$REPO_ROOT/project" --export-debug "LinuxTest"

if [[ ! -f "project/exports/linux/godot-gaze.${ARCH}" ]]; then
    echo "Error: Exported Linux binary not found at project/exports/linux/godot-gaze.${ARCH}" >&2
    exit 1
fi

XVFB_CMD=$(cat <<EOF
set -euo pipefail
cd /workspace/project/exports/linux
chmod +x "./godot-gaze.${ARCH}"
export LD_LIBRARY_PATH="/workspace/project/exports/linux:/workspace/project/addons/godot-gaze/bin/linux/${ARCH}:/workspace/project/addons/godot-gaze/bin:\${LD_LIBRARY_PATH:-}"

echo "=== 4. Running exported LinuxTest binary under Xvfb (1920x1080 @ 96 DPI, OpenGL3) ==="
xvfb-run -a -s "-screen 0 1920x1080x24 -dpi 96" \
    "./godot-gaze.${ARCH}" \
    --rendering-driver opengl3 \
    --mock-camera | tee "/workspace/${XVFB_LOG}"

grep -F "[DisplayRuntime] driver=X11" "/workspace/${XVFB_LOG}"
grep -F "PASS: Non-headless GazeDisplayServer runtime metrics verified on driver X11." "/workspace/${XVFB_LOG}"
grep -F "ALL Headless Integration & E2E tests have passed successfully!" "/workspace/${XVFB_LOG}"
EOF
)

docker run --rm \
    --platform "linux/${ARCH}" \
    -v "$REPO_ROOT:/workspace" \
    "$IMAGE_TAG" \
    bash -lc "$XVFB_CMD"

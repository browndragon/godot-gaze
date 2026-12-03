#!/usr/bin/env bash
# scripts/setup_web_ort.sh
# Stages pinned self-hosted onnxruntime-web runtime assets for Web Worker inference.

set -euo pipefail

ORT_WEB_VERSION="1.31.1"
BASE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CACHE_DIR="${BASE_DIR}/build/web_ort_cache"
STAGE_DIR="${BASE_DIR}/project/addons/godot-gaze/bin/web/ort"
VERSION_FILE="${STAGE_DIR}/.ort_version"

REQUIRED_FILES=(
    "ort.wasm.min.mjs"
    "ort-wasm-simd-threaded.mjs"
    "ort-wasm-simd-threaded.wasm"
)

if [ -f "${VERSION_FILE}" ] && [ "$(cat "${VERSION_FILE}")" = "${ORT_WEB_VERSION}" ]; then
    all_present=true
    for fname in "${REQUIRED_FILES[@]}"; do
        if [ ! -s "${STAGE_DIR}/${fname}" ]; then
            all_present=false
            break
        fi
    done
    if [ "${all_present}" = true ]; then
        exit 0
    fi
fi

mkdir -p "${CACHE_DIR}" "${STAGE_DIR}"
TGZ_PATH="${CACHE_DIR}/onnxruntime-web-${ORT_WEB_VERSION}.tgz"

if [ ! -s "${TGZ_PATH}" ]; then
    echo "[setup_web_ort] Fetching onnxruntime-web@${ORT_WEB_VERSION} from npm..."
    npm pack "onnxruntime-web@${ORT_WEB_VERSION}" --pack-destination "${CACHE_DIR}" >/dev/null
fi

TMP_EXTRACT="$(mktemp -d)"
trap 'rm -rf "${TMP_EXTRACT}"' EXIT

tar -xzf "${TGZ_PATH}" -C "${TMP_EXTRACT}" \
    "package/dist/ort.wasm.min.mjs" \
    "package/dist/ort-wasm-simd-threaded.mjs" \
    "package/dist/ort-wasm-simd-threaded.wasm"

for fname in "${REQUIRED_FILES[@]}"; do
    cp -f "${TMP_EXTRACT}/package/dist/${fname}" "${STAGE_DIR}/${fname}"
done

printf '%s\n' "${ORT_WEB_VERSION}" > "${VERSION_FILE}"
echo "[setup_web_ort] Staged onnxruntime-web ${ORT_WEB_VERSION} into ${STAGE_DIR}."

#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/../.." && pwd)
ENGINE=${ENGINE:-${1:-${ROOT_DIR}/src/stockfish-large}}
VARIANTS=${VARIANTS:-${2:-${ROOT_DIR}/src/variants.ini}}

source "${ROOT_DIR}/tests/lib/harness-build.sh"
fsx_harness_init "${ENGINE}" "${ROOT_DIR}"
fsx_harness_prepare_objects_cached "${ROOT_DIR}/.local/build/move-buffer-overflow-objects" \
    "move-buffer-overflow objects" "${JOBS:-2}"
fsx_harness_collect_objects

BUILD_DIR="${ROOT_DIR}/.local/build/move-buffer-overflow"
mkdir -p "${BUILD_DIR}"
exec 9>"${BUILD_DIR}/move-buffer-overflow.lock"
flock 9
fsx_harness_build "${ROOT_DIR}/tests/native/move-buffer-overflow.cpp" \
    "${BUILD_DIR}/move-buffer-overflow" "move-buffer-overflow" \
    "${BUILD_DIR}/move-buffer-overflow.sig"
flock -s 9
"${BUILD_DIR}/move-buffer-overflow" "${VARIANTS}"

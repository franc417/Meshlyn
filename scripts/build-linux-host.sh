#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE="$ROOT/upstream/tailremote/linux"
BUILD_DIR="${MESHLYN_LINUX_BUILD_DIR:-$ROOT/build/linux-host}"
BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}"
JOBS="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"

command -v cmake >/dev/null || { echo "cmake is required" >&2; exit 1; }
command -v ninja >/dev/null || { echo "ninja is required" >&2; exit 1; }

cmake -S "$SOURCE" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DTAILREMOTE_VERSION="${MESHLYN_UPSTREAM_HOST_VERSION:-2.5.1-meshlyn-baseline}" \
  -DBUILD_TESTING=ON
cmake --build "$BUILD_DIR" --parallel "$JOBS"
ctest --test-dir "$BUILD_DIR" --output-on-failure
printf '\nBuilt upstream baseline executable: %s/tailremote\n' "$BUILD_DIR"

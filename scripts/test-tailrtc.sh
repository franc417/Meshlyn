#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE="$ROOT/upstream/tailremote/tailrtc"
BUILD_DIR="${MESHLYN_TAILRTC_BUILD_DIR:-$ROOT/build/tailrtc}"
BUILD_TYPE="${CMAKE_BUILD_TYPE:-Debug}"
JOBS="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"

command -v cmake >/dev/null || { echo "cmake is required" >&2; exit 1; }
command -v ctest >/dev/null || { echo "ctest is required" >&2; exit 1; }
command -v openssl >/dev/null || { echo "OpenSSL 3 development files are required" >&2; exit 1; }

cmake -S "$SOURCE" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DTAILRTC_CRYPTO_BACKEND=openssl \
  -DTAILRTC_BUILD_TESTS=ON \
  -DTAILRTC_ENABLE_SANITIZERS="${TAILRTC_ENABLE_SANITIZERS:-OFF}"
cmake --build "$BUILD_DIR" --parallel "$JOBS"
ctest --test-dir "$BUILD_DIR" --output-on-failure

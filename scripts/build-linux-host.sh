#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE="$ROOT/upstream/tailremote/linux"
BUILD_DIR="${MESHLYN_LINUX_BUILD_DIR:-$ROOT/build/linux-host}"
BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}"
JOBS="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"

command -v cmake >/dev/null || { echo "cmake is required" >&2; exit 1; }
command -v ninja >/dev/null || { echo "ninja is required" >&2; exit 1; }
command -v pkg-config >/dev/null || { echo "pkg-config/pkgconf is required" >&2; exit 1; }

# Arch installs wayland-protocols.pc in /usr/share/pkgconfig. Normally this
# directory is in pkgconf's default search path, but custom PKG_CONFIG_LIBDIR
# settings (including cross-build environments) can hide it. Add the known
# system location only when the metadata file exists and isn't discoverable.
if ! pkg-config --exists wayland-protocols; then
  for pc_dir in /usr/share/pkgconfig /usr/lib/pkgconfig /usr/local/lib/pkgconfig; do
    if [[ -r "$pc_dir/wayland-protocols.pc" ]]; then
      export PKG_CONFIG_PATH="$pc_dir${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
      break
    fi
  done
fi

if ! pkg-config --exists wayland-protocols; then
  echo "ERROR: pkg-config cannot find the required wayland-protocols package." >&2
  if command -v pacman >/dev/null 2>&1; then
    echo "Arch Linux checks:" >&2
    echo "  pacman -Q wayland-protocols" >&2
    echo "  pacman -Ql wayland-protocols | grep '/wayland-protocols\.pc$'" >&2
    echo "  ls -l /usr/share/pkgconfig/wayland-protocols.pc" >&2
    echo "Repair a missing/out-of-date package with a full upgrade:" >&2
    echo "  sudo pacman -Syu wayland-protocols" >&2
    echo "Do not use a partial upgrade or force-replace PipeWire packages." >&2
  else
    echo "Install the wayland-protocols development package for your distribution." >&2
  fi
  echo "pkg-config search path: $(pkg-config --variable=pc_path pkg-config 2>/dev/null || true)" >&2
  echo "PKG_CONFIG_PATH=${PKG_CONFIG_PATH-<unset>}" >&2
  echo "PKG_CONFIG_LIBDIR=${PKG_CONFIG_LIBDIR-<unset>}" >&2
  exit 1
fi

WAYLAND_PROTOCOLS_DATA_DIR="$(pkg-config --variable=pkgdatadir wayland-protocols)"
if [[ -z "$WAYLAND_PROTOCOLS_DATA_DIR" || ! -d "$WAYLAND_PROTOCOLS_DATA_DIR" ]]; then
  echo "ERROR: wayland-protocols was found, but its protocol data directory is missing." >&2
  echo "Reported pkgdatadir: ${WAYLAND_PROTOCOLS_DATA_DIR:-<empty>}" >&2
  echo "On Arch, reinstall after a full system upgrade: sudo pacman -Syu wayland-protocols" >&2
  exit 1
fi

echo "Found wayland-protocols $(pkg-config --modversion wayland-protocols) at $WAYLAND_PROTOCOLS_DATA_DIR"

# MESHLYN_SKIP_TESTS=1 builds only the program (setup.sh uses this).
TESTING=ON
[[ -n "${MESHLYN_SKIP_TESTS:-}" ]] && TESTING=OFF

cmake -S "$SOURCE" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DTAILREMOTE_VERSION="${MESHLYN_UPSTREAM_HOST_VERSION:-2.5.1-meshlyn-baseline}" \
  -DBUILD_TESTING="$TESTING"
cmake --build "$BUILD_DIR" --parallel "$JOBS"
if [[ "$TESTING" == ON ]]; then
  ctest --test-dir "$BUILD_DIR" --output-on-failure
fi
printf '\nBuilt Meshlyn: %s/meshlyn\nRun it with:   %s/meshlyn up\n' "$BUILD_DIR" "$BUILD_DIR"

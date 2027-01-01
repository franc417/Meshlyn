#!/usr/bin/env bash
# Sets Meshlyn up for the current user: packages, build, install, start at
# login and the private Tailscale link. Safe to run again.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${MESHLYN_LINUX_BUILD_DIR:-$ROOT/build/setup}"
USER="${USER:-$(id -un)}"

# The program finds its web files at ../share/meshlyn/web beside itself.
BIN="$HOME/.local/bin/meshlyn"
SHARE="$HOME/.local/share/meshlyn"
DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
CONFIG_HOME="${XDG_CONFIG_HOME:-$HOME/.config}"
UNIT="$CONFIG_HOME/systemd/user/meshlyn-host.service"
DESKTOP="$DATA_HOME/applications/meshlyn.desktop"
ICON="$DATA_HOME/icons/hicolor/scalable/apps/meshlyn.svg"
SERVICE=meshlyn-host.service
LOCAL_PORT=7462
HTTPS_PORT=7463

ARCH_PACKAGES=(base-devel cmake ninja pkgconf openssl wayland wayland-protocols libdrm
  libpipewire systemd-libs libei pam libxkbcommon x264 openh264 curl wl-clipboard
  cairo pango tailscale qrencode)
DEBIAN_PACKAGES=(build-essential cmake ninja-build pkg-config libssl-dev libwayland-dev
  libwayland-bin libdrm-dev wayland-protocols libpipewire-0.3-dev libsystemd-dev
  libei-dev libxkbcommon-dev libpam0g-dev libx264-dev libopenh264-dev curl
  wl-clipboard libwayland-cursor0 libxkbcommon0 libcairo2 libpango-1.0-0
  libpangocairo-1.0-0 tailscale qrencode)

MODE=install
ASSUME_YES=0
SKIP_DEPS=0
NO_BUILD=0

usage() {
  cat <<EOF
Set Meshlyn up on this computer.

  scripts/setup.sh              Install and start Meshlyn
  scripts/setup.sh --check      Show what is ready and what is missing; change nothing
  scripts/setup.sh --remove     Stop Meshlyn and remove it (settings are kept)

Options:
  -y, --yes        Do not ask before installing or removing
  --skip-deps      Do not install system packages
  --no-build       Install the program already in $BUILD_DIR
EOF
}

say() { printf '%s\n' "$*"; }
step() { printf '\n==> %s\n' "$*"; }
warn() { printf 'Note: %s\n' "$*" >&2; }
die() { printf 'Error: %s\n' "$*" >&2; exit 1; }
have() { command -v "$1" >/dev/null 2>&1; }

confirm() { # question, default (y or n)
  [[ $ASSUME_YES == 1 ]] && return 0
  [[ -t 0 ]] || die "Not running in a terminal. Add --yes to go ahead without questions."
  local reply hint='[Y/n]'
  [[ $2 == n ]] && hint='[y/N]'
  read -r -p "$1 $hint " reply
  [[ ${reply:-$2} == [Yy]* ]]
}

package_family() {
  if [[ -n ${MESHLYN_PACKAGE_FAMILY:-} ]]; then echo "$MESHLYN_PACKAGE_FAMILY"
  elif have pacman; then echo arch
  elif have apt-get; then echo debian
  else echo other
  fi
}

# Prints the packages that are not installed, one per line.
missing_packages() {
  local name
  case $(package_family) in
    arch)
      pacman -T "${ARCH_PACKAGES[@]}" 2>/dev/null || true ;;
    debian)
      for name in "${DEBIAN_PACKAGES[@]}"; do
        [[ $name == tailscale ]] && have tailscale && continue
        [[ $(dpkg-query -W -f='${Status}' "$name" 2>/dev/null || true) == *" installed" ]] || echo "$name"
      done ;;
  esac
}

install_packages() {
  local family missing=() wanted=() name yes=()
  family=$(package_family)
  if [[ $family == other ]]; then
    warn "Unknown Linux distribution. Install CMake, Ninja, a C compiler, the Wayland, DRM, OpenSSL, PipeWire, libei and PAM development files, and Tailscale, then run this again with --skip-deps if it fails."
    return
  fi
  mapfile -t missing < <(missing_packages)
  if [[ ${#missing[@]} == 0 ]]; then
    say "All packages are installed."
    return
  fi
  if [[ $family == arch ]]; then
    [[ $ASSUME_YES == 1 ]] && yes=(--noconfirm)
    say "Installing: ${missing[*]}"
    sudo pacman -S --needed "${yes[@]}" "${missing[@]}" ||
      die "pacman failed. Update the system first (sudo pacman -Syu), then run setup again."
  else
    [[ $ASSUME_YES == 1 ]] && yes=(-y)
    sudo apt-get update
    for name in "${missing[@]}"; do
      if apt-cache show "$name" >/dev/null 2>&1; then
        wanted+=("$name")
      elif [[ $name == tailscale ]]; then
        warn "Tailscale is not in this system's package list. Install it from https://tailscale.com/download/linux and run setup again."
      else
        warn "$name is not available on this system; the feature that needs it will be off."
      fi
    done
    say "Installing: ${wanted[*]}"
    sudo apt-get install "${yes[@]}" "${wanted[@]}"
  fi
}

# Is there a graphical session, and is it Wayland?
wayland_session() {
  local env
  [[ -n ${WAYLAND_DISPLAY:-} || ${XDG_SESSION_TYPE:-} == wayland ]] && return 0
  env=$(systemctl --user show-environment 2>/dev/null || true)
  [[ $env == *WAYLAND_DISPLAY=* ]]
}

graphical_session() {
  wayland_session || systemctl --user is-active --quiet graphical-session.target
}

tailscale_field() { # JSON key
  local json
  json=$(tailscale status --self=true --peers=false --json 2>/dev/null || true)
  printf '%s\n' "$json" | sed -n "s/.*\"$1\": *\"\([^\"]*\)\".*/\1/p" | head -n 1
}

tailscale_name() {
  local name
  name=$(tailscale_field DNSName)
  printf '%s' "${name%.}"
}

operator_ready() {
  local prefs
  prefs=$(tailscale debug prefs 2>/dev/null || true)
  [[ $prefs == *"\"OperatorUser\": \"$USER\""* ]]
}

serve_ready() {
  local serve
  serve=$(tailscale serve status --json 2>/dev/null || true)
  [[ $serve == *"127.0.0.1:$LOCAL_PORT\""* ]]
}

set_up_tailscale() {
  if ! have tailscale; then
    warn "Tailscale is not installed, so there is no private link yet. Install it (https://tailscale.com/download/linux) and run setup again."
    return 1
  fi
  if ! systemctl is-active --quiet tailscaled; then
    say "Starting the Tailscale service."
    sudo systemctl enable --now tailscaled || return 1
  fi
  if ! operator_ready; then
    say "Letting $USER manage Tailscale, so Meshlyn can publish its link."
    sudo tailscale set --operator="$USER" || return 1
  fi
  if [[ $(tailscale_field BackendState) != Running ]]; then
    say "Sign in to Tailscale: open the address it prints."
    tailscale up || return 1
  fi
  if ! serve_ready; then
    # Run here, in view, because Tailscale may ask to turn on HTTPS first.
    say "Publishing the private link. If Tailscale prints an address, open it and allow it."
    tailscale serve --bg --https="$HTTPS_PORT" "http://127.0.0.1:$LOCAL_PORT" || return 1
  fi
}

install_files() {
  [[ -x $BUILD_DIR/meshlyn ]] || die "No program at $BUILD_DIR/meshlyn. Run setup without --no-build."
  # A new file, then a rename, so a running copy is not in the way.
  install -Dm755 "$BUILD_DIR/meshlyn" "$BIN.new"
  mv -f "$BIN.new" "$BIN"
  rm -rf "$SHARE/web"
  mkdir -p "$SHARE/web"
  cp -R "$ROOT/upstream/tailremote/web/." "$SHARE/web/"
  install -Dm644 "$ROOT/upstream/tailremote/web/icon.svg" "$ICON"
  mkdir -p "$(dirname "$DESKTOP")"
  cat >"$DESKTOP" <<EOF
[Desktop Entry]
Type=Application
Name=Meshlyn
Comment=Your desktop and terminal from your phone
Exec="$BIN" panel
Icon=meshlyn
StartupWMClass=meshlyn
Terminal=false
Categories=Network;RemoteAccess;
EOF
  say "Installed $BIN and the Meshlyn app."
}

write_service() {
  local after='After=pipewire.service' part_of='' wanted_by='default.target'
  if graphical_session; then
    after='After=graphical-session.target pipewire.service wireplumber.service'
    part_of='PartOf=graphical-session.target'
    wanted_by='graphical-session.target hyprland-session.target'
  fi
  mkdir -p "$(dirname "$UNIT")"
  cat >"$UNIT" <<EOF
[Unit]
Description=Meshlyn host
$after
$part_of
StartLimitIntervalSec=60
StartLimitBurst=10

[Service]
Type=simple
ExecStart=%h/.local/bin/meshlyn up
Restart=on-failure
RestartSec=3
TimeoutStopSec=5

[Install]
WantedBy=$wanted_by
EOF
}

start_service() {
  local name names=() i
  write_service
  systemctl --user daemon-reload
  # The service needs to know where the screen is. Only a shell on the desktop
  # knows that; one reached over SSH would hand it the wrong values.
  if [[ -n ${WAYLAND_DISPLAY:-} ]]; then
    for name in WAYLAND_DISPLAY DISPLAY XAUTHORITY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE \
      XDG_SESSION_DESKTOP HYPRLAND_INSTANCE_SIGNATURE SWAYSOCK; do
      [[ -n ${!name:-} ]] && names+=("$name")
    done
    systemctl --user import-environment "${names[@]}"
  fi
  if ! systemctl --user is-active --quiet "$SERVICE" && "$BIN" status >/dev/null 2>&1; then
    warn "A Meshlyn started by hand is already running. Stop it (Ctrl+C), then run: systemctl --user restart $SERVICE"
    systemctl --user enable "$SERVICE"
    return 1
  fi
  systemctl --user enable "$SERVICE"
  systemctl --user restart "$SERVICE"
  for ((i = 0; i < ${MESHLYN_SETUP_WAIT:-15} * 2; i++)); do
    "$BIN" status >/dev/null 2>&1 && return 0
    sleep 0.5
  done
  warn "Meshlyn did not answer yet. See: journalctl --user -u $SERVICE -n 30"
  return 1
}

do_install() {
  local ready=1 name url
  [[ $(uname -s) == Linux ]] || die "This sets up the Linux computer you want to reach."
  [[ $(id -u) != 0 ]] || die "Run this as your normal user. It asks for sudo only where needed."
  have systemctl || die "This needs systemd. Without it, build with scripts/build-linux-host.sh and run 'meshlyn up'."

  say "This installs the needed packages (with sudo), builds Meshlyn, installs it for $USER,"
  say "starts it at login and publishes a private link over Tailscale."
  confirm "Continue?" y || exit 0

  if [[ $SKIP_DEPS == 0 ]]; then
    step "Packages"
    install_packages
  fi
  if [[ $NO_BUILD == 0 ]]; then
    step "Building Meshlyn"
    MESHLYN_SKIP_TESTS=1 MESHLYN_LINUX_BUILD_DIR="$BUILD_DIR" bash "$ROOT/scripts/build-linux-host.sh"
  fi
  step "Installing"
  install_files
  step "Tailscale"
  set_up_tailscale || ready=0
  step "Starting at login"
  start_service || ready=0

  if ! wayland_session; then
    warn "Streaming the screen needs a Wayland session (GNOME, KDE, Hyprland or Sway). Here only the terminal will work."
  elif [[ -n ${HYPRLAND_INSTANCE_SIGNATURE:-} ]] && ! systemctl --user is-active --quiet graphical-session.target; then
    warn "To start Meshlyn with Hyprland, add to hyprland.conf: exec-once = systemctl --user import-environment WAYLAND_DISPLAY HYPRLAND_INSTANCE_SIGNATURE && systemctl --user start $SERVICE"
  fi

  if [[ $ready == 0 ]]; then
    say ""
    say "Not finished. Follow the notes above, then run: scripts/setup.sh"
    return 1
  fi
  name=$(tailscale_name)
  url="https://$name:$HTTPS_PORT/"
  step "Ready"
  say "Open on your phone (signed in to the same Tailscale account):"
  say ""
  say "  Desktop   $url"
  say "  Terminal  ${url}terminal"
  say ""
  have qrencode && qrencode -t ANSIUTF8 "$url"
  say "Then use the browser's 'Add to Home screen' to keep it as an app."
  say "On this computer, open Meshlyn from the app menu for status and the QR code."
  [[ :$PATH: == *":$HOME/.local/bin:"* ]] || say "To type 'meshlyn' in a terminal, add ~/.local/bin to your PATH."
}

CHECK_FAILED=0
check() { # label, how to fix, command...
  local label=$1 fix=$2
  shift 2
  if "$@" >/dev/null 2>&1; then
    printf '  ok       %s\n' "$label"
  else
    printf '  missing  %s  ->  %s\n' "$label" "$fix"
    CHECK_FAILED=1
  fi
}

packages_ready() { [[ -z $(missing_packages) ]]; }
tailscale_signed_in() { [[ $(tailscale_field BackendState) == Running ]]; }

do_check() {
  local missing
  say "Meshlyn setup check"
  if [[ $(package_family) != other ]]; then
    missing=$(missing_packages | tr '\n' ' ')
    check "system packages" "scripts/setup.sh installs: $missing" packages_ready
  fi
  check "Wayland session (for the screen)" "log in to a Wayland session; the terminal works without it" wayland_session
  check "program installed" "scripts/setup.sh" test -x "$BIN"
  check "web files installed" "scripts/setup.sh" test -f "$SHARE/web/index.html"
  check "starts at login" "systemctl --user enable $SERVICE" systemctl --user is-enabled --quiet "$SERVICE"
  check "running" "systemctl --user start $SERVICE" systemctl --user is-active --quiet "$SERVICE"
  check "Tailscale installed" "https://tailscale.com/download/linux" have tailscale
  if have tailscale; then
    check "Tailscale running" "sudo systemctl enable --now tailscaled" systemctl is-active --quiet tailscaled
    check "signed in to Tailscale" "tailscale up" tailscale_signed_in
    check "private link published" "tailscale serve --bg --https=$HTTPS_PORT http://127.0.0.1:$LOCAL_PORT" serve_ready
    if [[ $CHECK_FAILED == 0 ]]; then
      say ""
      say "Link: https://$(tailscale_name):$HTTPS_PORT/"
    fi
  fi
  return $CHECK_FAILED
}

do_remove() {
  confirm "Stop Meshlyn and remove it for $USER?" n || exit 0
  systemctl --user disable --now "$SERVICE" 2>/dev/null || true
  rm -f "$UNIT" "$BIN" "$DESKTOP" "$ICON" "$CONFIG_HOME/autostart/meshlyn.desktop"
  rm -rf "$SHARE/web"
  rmdir "$SHARE" 2>/dev/null || true
  systemctl --user daemon-reload 2>/dev/null || true
  if have tailscale && serve_ready; then
    tailscale serve --https="$HTTPS_PORT" off || warn "Could not remove the link: tailscale serve --https=$HTTPS_PORT off"
  fi
  say "Removed. Your settings are still in $CONFIG_HOME/meshlyn."
}

while [[ $# -gt 0 ]]; do
  case $1 in
    --check) MODE=check ;;
    --remove) MODE=remove ;;
    -y | --yes) ASSUME_YES=1 ;;
    --skip-deps) SKIP_DEPS=1 ;;
    --no-build) NO_BUILD=1 ;;
    -h | --help) usage; exit 0 ;;
    *) usage >&2; die "Unknown option: $1" ;;
  esac
  shift
done

case $MODE in
  install) do_install ;;
  check) do_check ;;
  remove) do_remove ;;
esac

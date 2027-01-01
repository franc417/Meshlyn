#!/usr/bin/env bash
# Runs setup.sh against stand-ins for the package manager, systemd, Tailscale
# and the program itself, in a throwaway home folder. Changes nothing else.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[[ $(id -u) != 0 ]] || { echo "Run as a normal user." >&2; exit 1; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/stubs" "$T/build" "$T/state"

stub() { # name, body on stdin
  { echo '#!/usr/bin/env bash'; cat; } >"$T/stubs/$1"
  chmod +x "$T/stubs/$1"
}

stub sudo <<'S'
echo "sudo $*" >>"$STATE/log"
exec "$@"
S
stub systemctl <<'S'
echo "systemctl $*" >>"$STATE/log"
user=0
[[ $1 == --user ]] && { user=1; shift; }
case $1 in
  show-environment) echo WAYLAND_DISPLAY=wayland-1 ;;
  is-active) [[ -e $STATE/active-${3} ]] ;;
  is-enabled) [[ -e $STATE/enabled-${3} ]] ;;
  enable) if [[ $user == 0 ]]; then touch "$STATE/active-${3}"; else touch "$STATE/enabled-${2}"; fi ;;
  restart) touch "$STATE/active-${2}" ;;
  disable) rm -f "$STATE/enabled-${3}" "$STATE/active-${3}" ;;
esac
S
stub tailscale <<'S'
echo "tailscale $*" >>"$STATE/log"
case "$1 ${2:-}" in
  "status "*) printf '{\n  "BackendState": "%s",\n  "Self": {\n    "DNSName": "testbox.tail1234.ts.net."\n  }\n}\n' \
    "$(cat "$STATE/backend" 2>/dev/null || echo NeedsLogin)" ;;
  "up ") echo Running >"$STATE/backend" ;;
  "set "*) printf '%s' "${2#--operator=}" >"$STATE/operator" ;;
  "debug prefs") printf '{\n\t"OperatorUser": "%s",\n}\n' "$(cat "$STATE/operator" 2>/dev/null)" ;;
  "serve status") [[ -e $STATE/serve ]] && echo '{"Web":{"x:7463":{"Handlers":{"/":{"Proxy":"http://127.0.0.1:7462"}}}}}' || echo '{}' ;;
  "serve --bg") touch "$STATE/serve" ;;
  "serve "*) [[ ${3:-} == off ]] && rm -f "$STATE/serve" ;;
esac
S
stub qrencode <<'S'
echo "[QR code for ${*: -1}]"
S
stub pacman <<'S'
if [[ $1 == -T ]]; then
  shift
  missing=0
  for p in "$@"; do grep -qx "$p" "$STATE/installed" 2>/dev/null || { echo "$p"; missing=127; }; done
  exit $missing
fi
for p in "$@"; do [[ $p == -* ]] || echo "$p" >>"$STATE/installed"; done
S
stub apt-get <<'S'
echo "apt-get $*" >>"$STATE/log"
[[ $1 != install ]] || for p in "${@:2}"; do [[ $p == -* ]] || echo "$p" >>"$STATE/installed"; done
S
stub apt-cache <<'S'
[[ ${2:-} != libei-dev ]]
S
stub dpkg-query <<'S'
grep -qx "${*: -1}" "$STATE/installed" 2>/dev/null && printf 'install ok installed' || exit 1
S

# The program: "status" answers when the service (or a hand-started copy) runs.
cat >"$T/build/meshlyn" <<'S'
#!/usr/bin/env bash
[[ $1 != status ]] || [[ -e $STATE/active-meshlyn-host.service || -e $STATE/manual ]]
S
chmod +x "$T/build/meshlyn"

export STATE="$T/state" HOME="$T/home" XDG_CONFIG_HOME="$T/home/.config" XDG_DATA_HOME="$T/home/.local/share"
export PATH="$T/stubs:$PATH" MESHLYN_LINUX_BUILD_DIR="$T/build" MESHLYN_PACKAGE_FAMILY=arch MESHLYN_SETUP_WAIT=1
export USER="${USER:-$(id -un)}"
unset WAYLAND_DISPLAY XDG_SESSION_TYPE HYPRLAND_INSTANCE_SIGNATURE
mkdir -p "$HOME"

failures=0
expect() { # label, command...
  local label=$1
  shift
  if "$@" >/dev/null 2>&1; then
    echo "ok    $label"
  else
    echo "FAIL  $label"
    failures=$((failures + 1))
  fi
}
not() { ! "$@"; }
logged() { grep -qF -- "$1" "$STATE/log"; }
said() { grep -qF -- "$1" "$T/out"; }
setup() { : >"$STATE/log"; bash "$ROOT/scripts/setup.sh" "$@" >"$T/out" 2>&1; }
fresh() { rm -rf "$STATE" "$HOME"; mkdir -p "$STATE" "$HOME"; }

# A first install on Arch.
expect "first install succeeds" setup --yes --no-build
expect "packages are installed with sudo" logged "sudo pacman -S --needed --noconfirm"
expect "Tailscale is started, owned and signed in" logged "sudo tailscale set --operator=$USER"
expect "signs in" logged "tailscale up"
expect "publishes the private link" logged "tailscale serve --bg --https=7463 http://127.0.0.1:7462"
expect "enables and starts the service" logged "systemctl --user restart meshlyn-host.service"
expect "installs the program" test -x "$HOME/.local/bin/meshlyn"
expect "installs the web files" test -f "$HOME/.local/share/meshlyn/web/terminal.html"
expect "installs the terminal library" test -f "$HOME/.local/share/meshlyn/web/vendor/xterm/xterm.mjs"
expect "starts with the graphical session" grep -qx "WantedBy=graphical-session.target hyprland-session.target" "$XDG_CONFIG_HOME/systemd/user/meshlyn-host.service"
expect "adds the app to the menu" grep -q 'meshlyn" panel' "$XDG_DATA_HOME/applications/meshlyn.desktop"
expect "prints the terminal link" said "https://testbox.tail1234.ts.net:7463/terminal"
expect "prints a QR code" said "[QR code for https://testbox.tail1234.ts.net:7463/]"

# Running it again changes nothing that needs sudo.
expect "second run succeeds" setup --yes --no-build
expect "second run needs no sudo" not logged "sudo "
expect "second run keeps the link" not logged "serve --bg"
XDG_SESSION_TYPE="tty" expect "runs over SSH too" setup --yes --no-build
expect "does not hand the service an SSH environment" not logged "import-environment"
WAYLAND_DISPLAY=wayland-1 expect "runs on the desktop" setup --yes --no-build
expect "tells the service where the screen is" logged "systemctl --user import-environment WAYLAND_DISPLAY"

expect "check passes when all is ready" setup --check
rm "$STATE/active-meshlyn-host.service"
expect "check fails when stopped" not setup --check
expect "check names what is missing" said "missing  running"

mkdir -p "$XDG_CONFIG_HOME/meshlyn"
echo someone@example.com >"$XDG_CONFIG_HOME/meshlyn/allowed-users"
expect "remove succeeds" setup --remove --yes
expect "removes the program and web files" not test -e "$HOME/.local/bin/meshlyn" -o -e "$HOME/.local/share/meshlyn/web"
expect "removes the service and app entry" not test -e "$XDG_CONFIG_HOME/systemd/user/meshlyn-host.service" -o -e "$XDG_DATA_HOME/applications/meshlyn.desktop"
expect "removes the private link" test ! -e "$STATE/serve"
expect "keeps the settings" test -f "$XDG_CONFIG_HOME/meshlyn/allowed-users"

# A copy started by hand is left alone.
fresh
touch "$STATE/manual"
expect "stops when a hand-started copy runs" not setup --yes --no-build
expect "says how to carry on" said "started by hand"
expect "does not start a second copy" not logged "restart meshlyn-host.service"

# Debian and Mint use apt, and skip what the system does not have.
fresh
export MESHLYN_PACKAGE_FAMILY=debian
expect "install on Debian succeeds" setup --yes --no-build
expect "refreshes the package list" logged "sudo apt-get update"
expect "installs with apt" logged "apt-get install -y build-essential"
expect "warns about a missing package" said "libei-dev is not available"

if [[ $failures != 0 ]]; then
  echo "$failures failed. Last output:"
  cat "$T/out"
  exit 1
fi
echo "All setup checks passed."

# Meshlyn

**Meshlyn V2** is a native-first, Tailscale-oriented device access and remote desktop platform. It is being developed as a clean successor to the original Tailscale-SSH project.

This repository begins with an explicitly attributed upstream Linux host, browser viewer, shared media components, and TailRTC transport snapshot from [TailRemote](https://github.com/LewisOrton/tailremote). The first engineering milestone is to reproduce and test that known-working native baseline before adapting it into Meshlyn's own product architecture.

> **Development status:** early. The host, viewer and desktop app run under Meshlyn's own name, with the original Android keyboard and gestures, a terminal screen and a one-command setup. The Tailscale-SSH device registry and SSH workflows are not integrated yet.

## Product direction

- Native host processes for capture, encoding, audio, input, and session lifecycle.
- Browser viewer served by the host; a native phone app remains optional rather than mandatory.
- WebRTC media and data transport, with TailRTC evaluated as the initial host-side engine.
- Tailscale as the primary network and device-identity provider.
- SSH remains a separate first-class capability; Sunshine/Moonlight are not part of the intended V2 desktop-streaming architecture.
- A shared device, session, capability, and input model across browser, Android, desktop Hub, and CLI clients.

## Repository map

```text
upstream/tailremote/
  linux/       Native C11 Wayland host and native Linux Hub
  tailrtc/     C11 WebRTC host engine and its unit tests
  shared/      Shared media/utility sources used by the Linux host
  web/         Host-served browser viewer
  scripts/     Upstream packaging and web-asset build helpers
  tests/mesh-keyboard.test.mjs  Meshlyn on-screen keyboard tests
  tests/terminal-ui.test.mjs    Meshlyn terminal page tests
  tests/linux/ Linux HTTP, packaging, and native-panel contract/smoke tests
  tests/media/ Media clock contract test required by the Linux CMake project
  *.upstream   Preserved upstream documentation and changelog

docs/
  remodel-plan.md  The remodel plan and its phases
  decisions/   Architecture decision records
  audit/       Findings from the original Tailscale-SSH source archive
scripts/       Setup, and reproducible local build/test entry points
.github/       CI workflows
```

The import is deliberately isolated under `upstream/tailremote/`. Meshlyn-specific adapters and services will be implemented outside that tree. The upstream Linux CMake project also consumes the root-level `tests/media/media_clock_contract.c` contract test; this sibling `tests/media/` directory is included in the import because it is a build input, not optional documentation. Any modifications to imported upstream files must be identified in commits and reflected in `upstream/tailremote/UPSTREAM.md`.

## Set up (Linux)

On the computer you want to reach, in a clone of this repository:

```bash
./scripts/setup.sh
```

It installs the missing packages (with `pacman` on Arch, or `apt` on Debian, Ubuntu and Mint), builds Meshlyn, installs it under `~/.local`, adds **Meshlyn** to the app menu, starts it at login (`meshlyn-host.service`) and publishes your private link with Tailscale Serve. Then it prints the link and a QR code for your phone. It uses `sudo` only for packages and Tailscale. The first time, Tailscale may print an address to sign in or to turn on HTTPS: open it. Where Tailscale is not in the package list, install it from https://tailscale.com/download/linux first.

Running it again is safe, and is also how you update after `git pull`.

- `./scripts/setup.sh --check` shows what is ready and what is missing, with the fix for each. It changes nothing.
- `./scripts/setup.sh --remove` stops Meshlyn and removes it. Your settings in `~/.config/meshlyn` are kept.
- `--yes` skips the questions, and `--skip-deps` leaves system packages alone.

In a session without Wayland (Linux Mint's default Cinnamon, for example) the screen cannot be shown, but the [terminal](#terminal-only-access) works.

`./scripts/test-setup.sh` tests the script against stand-ins for the package manager, systemd and Tailscale, in a throwaway folder.

## Linux development target

The first target is the developer's Arch Linux machine running GNOME on Wayland, with PipeWire and Tailscale available. TailRemote's Linux documentation lists GNOME Wayland with XDG Desktop Portal and PipeWire capture as a supported configuration. See [`upstream/tailremote/linux/README.md`](upstream/tailremote/linux/README.md).

### Dependencies

For Arch Linux, the likely build toolchain and development packages are:

```bash
sudo pacman -Syu --needed \
  base-devel cmake ninja pkgconf openssl wayland wayland-protocols \
  libdrm pipewire libei libxkbcommon systemd pam x264 openh264
```

The host also needs the PAM headers (`security/pam_appl.h`): the `pam` package on Arch, `libpam0g-dev` on Debian and Ubuntu.

The software H.264 encoders are loaded at run time, and `test_encoder_sw` needs both of them: `x264` and `openh264` on Arch, `libx264-dev` and `libopenh264-dev` on Debian and Ubuntu.

Arch Linux is a rolling-release distribution. Use a full system upgrade (`-Syu`) when installing or updating these packages so PipeWire components and their version-pinned plugins remain in sync. Review the proposed transaction before accepting it; do not force package replacement or use `--nodeps` to bypass a version conflict. Some platform features are discovered optionally by CMake. Consult the upstream Linux build documentation if configure reports an additional missing development package.

Before building the native host, verify that pkg-config can find the Wayland protocol metadata and XML directory:

```bash
pkg-config --modversion wayland-protocols
pkg-config --variable=pkgdatadir wayland-protocols
```

On Arch Linux, the package supplies `/usr/share/pkgconfig/wayland-protocols.pc` and the XML files under `/usr/share/wayland-protocols/`. If the first command fails, inspect the installation with `pacman -Q wayland-protocols` and `pacman -Ql wayland-protocols | grep '/wayland-protocols\.pc$'`. If the metadata file is absent or the installed package is inconsistent, repair it with `sudo pacman -Syu wayland-protocols` (a full system upgrade, not a partial `pacman -S` upgrade). The host build script also checks the standard Arch pkg-config locations and reports the active pkg-config search-path environment when the dependency cannot be found.

### Build and test TailRTC

```bash
./scripts/test-tailrtc.sh
```

The script builds the imported TailRTC engine against system OpenSSL 3 and runs its CTest suite. It does not require a Tailscale connection, display session, GPU, or audio device. The supplied source snapshot was independently built with GCC 14.2.0 and OpenSSL 3.5.7; all 8 TailRTC CTest cases passed with AddressSanitizer and UndefinedBehaviorSanitizer enabled. The session audio test retains its functional delivery, startup-priority, frame-completion and elapsed-time checks. Its maximum observed video-packet run is diagnostic rather than a fixed pass/fail threshold because the test injects synthetic audio from the same thread that drains the peer socket; scheduler delays can change the packet count without indicating a transport failure. See [`docs/audit/initial-validation.md`](docs/audit/initial-validation.md) and [`patches/tailremote/README.md`](patches/tailremote/README.md) plus [`upstream/tailremote/UPSTREAM.md`](upstream/tailremote/UPSTREAM.md) for the downstream patch record.

### Build the Linux host

```bash
./scripts/build-linux-host.sh
```

This builds the upstream Linux host from the imported source and runs its registered CTest suite. The result is `build/linux-host/meshlyn`. Start it with:

```bash
./build/linux-host/meshlyn up
```

### Meshlyn and an installed TailRemote

Meshlyn has its own identity, so it can run on a computer that also has TailRemote installed without either one showing the other's screen:

| | Meshlyn | Stock TailRemote |
| --- | --- | --- |
| Program | `build/linux-host/meshlyn` | `tailremote` |
| Local / Tailscale HTTPS / Direct port | 7462 / 7463 / 7464 | 7442 / 7443 / 7444 |
| Settings folder | `~/.config/meshlyn` | `~/.config/tailremote` |
| User service | `meshlyn-host.service` | `tailremote-host.service` |
| Web files | the clone's `upstream/tailremote/web` | `/usr/share/tailremote/web` |

Meshlyn's logo is a black-and-white pixel `M_` (`upstream/tailremote/web/icon.svg`; `icon-maskable.svg` is the Android home-screen version).

`meshlyn up` prints the web folder it serves, and the viewer's title says **Meshlyn**. If it says TailRemote, you have opened the other program's link. Upstream update checks are off, because installing a TailRemote release would replace Meshlyn with TailRemote.

The imported Linux CMake project registers Python contract tests from `upstream/tailremote/tests/linux/`. The complete upstream `tests/linux/` directory is retained, including the HTTP/security contract test, Debian packaging contract test, native-panel lifecycle/fuzz test, and theme-watch test. The two upstream web-minification helpers used by Debian packaging are retained under `upstream/tailremote/scripts/`. Python's standard library is sufficient for these scripts; the HTTP contract test is passed the CMake-built `tailhttp_test_host` executable by CTest.

To rerun the registered host tests without rebuilding:

```bash
ctest --test-dir build/linux-host --output-on-failure
```

The first local Arch build compiled and linked all 310 build steps. Its initial CTest run passed 26 of 28 tests; the two failures were Python scripts missing from the initial source import, not native compilation or runtime assertion failures. Those exact upstream test sources have since been restored. With Meshlyn's terminal contract test added, `./scripts/build-linux-host.sh` runs 29 tests.

The Linux host requires a Wayland session and the system dependencies described in [`upstream/tailremote/linux/README.md`](upstream/tailremote/linux/README.md). Runtime screen-capture and input permissions are controlled by the compositor / desktop portal.

## On-screen keyboard and gestures (browser viewer)

On a phone or tablet the keyboard button now opens the Meshlyn keyboard, ported from the original Android app.

- Three pages (letters and two symbol pages), sticky Shift, Ctrl and Alt, an `fn` key for F1-F12, Home, End and page keys, and a right-click key.
- Backspace and the arrow keys repeat while held.
- **Layout** resizes a key (drag its right edge), moves it (drag the key), changes row height, sets vibration strength and resets the layout. **Text** shows the layout as text, in the same format as the Android app, so a layout can be copied between the two. The layout is stored in the browser, per device.
- **Phone keyboard** switches to the device's own keyboard (for other languages, autocorrect or voice typing). The keyboard symbol on its key bar switches back. The viewer remembers which one you used last.
- **Phone held sideways:** the keyboard floats over the desktop, so the picture keeps the whole screen. It is sized like the Android app's floating keyboard: the whole keyboard is scaled as one piece, it starts small at the bottom centre, and **Bigger** takes it up to half the screen height. Drag **Move** to place it; the place and size are remembered. Upright, it docks at the bottom as before. The full-screen button in the toolbar is also available sideways (upstream hid it on touch screens). It is not shown in browsers that do not let a web page go full screen.

In trackpad mode the viewer also has the app's two missing gestures: tap, then touch again and drag, to hold the left button; and swipe with three fingers (left or right switches workspace with Ctrl+Alt+arrow, up is Super, which opens the desktop overview, down is Escape). When the picture is zoomed in, three fingers pan it instead. Two-finger scroll, pinch zoom, two-finger right click and long-press drag already existed.

The floating on-screen mouse buttons and wheel are gone; the toolbar button switches the pointer between trackpad and direct touch. In trackpad mode, a finger that keeps going after the pointer reaches the edge of the picture is sent as real mouse movement, so hot corners and hidden docks respond.

The sound button chooses where the computer's sound plays, with icons: on the computer, on the phone (the computer is muted while the phone is playing and put back afterwards), or both. Muting uses `wpctl`, or `pactl` if that is missing.

Not ported: the app's Auto pointer mode.

Run the keyboard tests with Node 22 or newer:

```bash
node --test upstream/tailremote/tests/mesh-keyboard.test.mjs
```

## Who can connect

Over Tailscale, Meshlyn only lets in the account that owns this computer. Tailscale Serve tells the computer which account is connecting, so there is no extra password.

- To let someone else in, put their Tailscale login (usually an email address) in `~/.config/meshlyn/allowed-users`, one per line. The file must belong to you and not be writable by anyone else, or it is ignored.
- `meshlyn up --any-user` lets in every Tailscale user who can reach the computer, as before.
- Tagged devices have no user login, so they are refused without `--any-user`. A tagged computer has no owner: list the logins in `allowed-users`.
- The Direct Network link and the page on the computer itself are unchanged, with their own token and local key.

## Terminal-only access

Meshlyn can give you a shell without streaming the desktop. Open it with the `>_` button in the viewer's toolbar, with **Open terminal** on the connection screen (which also works when the desktop cannot be shown), or by adding `/terminal` to your Meshlyn link. An installed web app has a **Terminal** shortcut on its icon.

The screen is built on [xterm.js](https://github.com/xtermjs/xterm.js), with touch gestures as in Termux:

- **Tabs** for up to 8 shells, each named after the program it is running. Closing a tab that is busy asks first.
- **Extra keys:** Esc, Tab, Ctrl, Alt, `/`, `-`, Home, End, page keys and arrows. Tap Ctrl or Alt for the next key only; hold it to lock. Swipe up on `/` for `\`, and on `-` for `|`.
- **Touch:** tap to type, drag to scroll, pinch to change the text size.
- **Copy and paste:** hold to select a word, drag the handles to widen it, then **Copy**. With nothing selected, the top bar's copy button copies the visible screen. Paste reads the clipboard, or shows a box to paste into if the browser will not share it. With a physical keyboard, Ctrl+Shift+C copies.
- A shell keeps running when the screen goes away. The page reconnects by itself and replays what it missed. A shell that is open on another screen can be moved to this one with **Use it here**.

Rules on the computer side:

- Up to 8 shells. The replay holds the last 256 KB, and a shell nobody looks at for 24 hours is ended.
- A flood of output does not get in the way of typing. On a slow link, older output is skipped so that Ctrl+C takes effect at once.
- The shell runs as your user. It is refused when Meshlyn runs as root, on the Direct Network link (not encrypted), from any other web page, and with `meshlyn up --no-terminal`.
- The computer's log records who opened, returned to and closed each shell.
- For scripts and other screens: `GET /api/terminal` (WebSocket), `GET /api/terminal/sessions`, `DELETE /api/terminal/sessions/<id>`.

Run the terminal page's tests with Node 22 or newer:

```bash
node --test upstream/tailremote/tests/terminal-ui.test.mjs
```

## Laptop link (in progress)

A browser without Tailscale will be able to open the terminal at `https://<computer>.<tailnet>.ts.net:8443/`, using a one-time code from your phone. The computer's side is built and tested: one-time codes, 12-hour sign-ins kept in memory, Tailscale Funnel on a listener of its own, and nothing but the sign-in page for anyone without a code. The sign-in page and the buttons to turn it on come next, so there is nothing to use yet.

## Legacy functionality to preserve

The original Tailscale-SSH source was audited separately. Important candidates include:

- Adaptive quality and encoder-selection logic from `meshstream.py`.
- Existing browser controls and media diagnostics from `meshguestui.py`.
- The authenticated input protocol and stateful input-release behaviour from `mesh_input.py`.
- The editable Android keyboard, trackpad, and gesture implementation in `android/input-ui/` (keyboard and missing gestures ported to the browser viewer, see above).
- Shared device/host models in `android/mesh-core/`.
- SSH discovery, account selection, and command workflows from the original project.

Except for the keyboard and gestures above, these are migration inputs that have not been copied into this repository. Their exact ownership, dependency, protocol, and license provenance will be checked before each import. The `meshphone.py` Termux/proot desktop workflow is a separate capability and is not the remote viewer.

See [`docs/audit/legacy-feature-map.md`](docs/audit/legacy-feature-map.md).

## Licensing and attribution

Meshlyn is licensed under **GNU Affero General Public License v3.0 (AGPL-3.0)**; see [`LICENSE`](LICENSE).

The imported TailRemote source retains its upstream attribution and license notices. Third-party components and additional notices are documented in [`upstream/tailremote/THIRD_PARTY_LICENSES.md`](upstream/tailremote/THIRD_PARTY_LICENSES.md) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

The upstream archive did not include Git metadata. Its files match upstream commit `aeb64bb4d9c464598ba08d858b5579ca5a609117` (v2.5.1). See [`upstream/tailremote/UPSTREAM.md`](upstream/tailremote/UPSTREAM.md).

## Documentation update policy

Every change that affects code, dependencies, build instructions, supported platforms, configuration, security, or CI **must update this README.md in the same change set**. More detailed subsystem documentation should also be updated where relevant. The CI workflow checks the native transport and Linux build paths; README synchronization is a required review item for every pull request.

## Development workflow

1. Work on a feature branch; do not develop directly on `main`.
2. Keep upstream imports isolated and retain their notices.
3. Prefer small adapters over editing upstream transport internals.
4. Add or update tests with each behavioural change.
5. Update this README in the same change set.
6. Run the relevant local scripts before pushing.
7. Review CI results before merging.

See [`CONTRIBUTING.md`](CONTRIBUTING.md), [`SECURITY.md`](SECURITY.md), and the architecture decisions in [`docs/decisions/`](docs/decisions/).

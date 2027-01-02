# TailRemote upstream source record

- Project: TailRemote
- Upstream repository: https://github.com/LewisOrton/tailremote
- License: AGPL-3.0 (see repository-root `LICENSE`)
- Imported source components: `linux/`, `tailrtc/`, `shared/`, `web/`, and the Linux build's required sibling `tests/media/media_clock_contract.c`
- Upstream docs: `README.upstream.md`, `CHANGELOG.upstream.md`, and `THIRD_PARTY_LICENSES.md`
- Supplied archive root: `tailremote-main/`
- Changelog in supplied archive: includes release section `v2.5.1 (2026-12-27)`
- Exact Git commit SHA: `aeb64bb4d9c464598ba08d858b5579ca5a609117` (v2.5.1). The ZIP has no `.git` directory; this was established afterwards by comparing the ZIP with a clone of upstream, file for file, with no differences.

## Import policy

The source is retained as an upstream baseline. Do not remove copyright headers or license notices. Record every local patch or modification in commit messages and update this file with the relevant file paths and rationale. Before a release, identify the exact upstream Git commit corresponding to the imported snapshot or record that exact matching cannot be established and pin a verified upstream commit for future updates.

## Included components

- `linux/`: C11 native Linux host, Wayland capture/input, PipeWire audio, encoders, HTTP/control services, transfer functions, native Hub, CLI and tests.
- `tailrtc/`: pure C11 WebRTC host engine and C tests.
- `shared/`: shared TailOpus, clock and utility sources required by the Linux build.
- `web/`: browser viewer assets.
- `scripts/minify-web.py` and `scripts/minify_web_assets.py`: upstream web asset minifiers required by the Debian packaging contract test.
- `tests/linux/`: upstream HTTP/security, Debian packaging, native panel smoke/fuzz, and theme-watch test scripts. The two CTest-registered scripts are required at paths referenced by `linux/CMakeLists.txt`.
- `tests/media/`: media clock contract source referenced by `linux/CMakeLists.txt`.

## Local downstream patches

1. `tailrtc/tests/session/audio.c`: keep the observed video-packet run length as diagnostic output, but remove its fixed `peak_burst <= 30` assertion. The test's synthetic audio producer is the same thread that drains the peer UDP socket. When that thread is descheduled, the native I/O thread can emit additional paced video batches before the next audio packet is enqueued. The packet-count assertion therefore measured test-thread scheduling, not a deterministic transport contract. The test still checks that audio is delivered promptly at startup, subsequent audio packets are delivered, the complete IDR frame is received, and the scenario completes within the existing 35 ms bound.

The exact source delta is visible in the Meshlyn V2 version-control change for this file and is summarized in `patches/tailremote/README.md`. No runtime pacer code was changed by this downstream test adjustment.

2. Browser viewer: the Meshlyn on-screen keyboard and two trackpad gestures, ported from the original Android app.
   - Added: `web/mesh-keyboard.js`, `web/mesh-keyboard-layout.js`, `web/mesh-keyboard.LICENSE` (MIT, remote-hid), `tests/mesh-keyboard.test.mjs`.
   - `web/mobile-ui.js`: the keyboard button opens the Meshlyn keyboard; switching to and from the device keyboard; keyboard inset.
   - `web/input.js`: `keyChord()` and `typeText()` on the input controller.
   - `web/input-touch.js`: tap-then-drag and three-finger swipe.
   - `web/index.html`, `web/style.css`: the keyboard container and its styles.
   - Phone landscape: the keyboard floats over the picture, scaled as one piece like the Android app's floating keyboard, and the toolbar's full-screen button is no longer hidden in landscape touch mode (`web/style.css`, `web/mobile-ui.js`).

3. Meshlyn's own identity, so a stock TailRemote on the same computer cannot be shown or driven by mistake.
   - `linux/CMakeLists.txt`: output name `meshlyn`; compile-time path of the source web folder.
   - `linux/src/main.c`: web files are looked up next to the program, in the clone, then in `share/meshlyn`; never in TailRemote's folders or the current folder.
   - Ports 7462 / 7463 / 7464, settings folder `meshlyn`, service `meshlyn-host.service`, window id and visible name (`linux/src/{tr_settings,tr_tailscale}.[ch]`, `cli/`, `panel/`, `wol/`, `host/`).
   - `linux/src/host/tr_update.h`: no default update address.
   - Visible name in the viewer and its translations (`web/`).
   - `linux/tests/` expectations updated for the new names and ports.

4. Phone controls and sound.
   - `web/{index.html,mobile-ui.js,input-touch.js,style.css}`: on-screen mouse removed; pointer-mode button; edge push.
   - `web/{input-sender.js,app.js}` and `linux/src/{tr_input_wayland.c,input/,host/tr_host_media.c}`: new data-channel message `0x0a` (relative movement) and `audio-out:` choice.
   - `linux/src/host/tr_audio_output.[ch]` (new): mute and restore the computer's sound.
5. Meshlyn's pixel `M_` logo replaces the upstream icon (`web/icon.svg`, `web/icon-180.png`, new `web/icon-maskable.svg`, `web/viewer.webmanifest`, theme colour in `web/index.html`).

6. Owner-only access and terminal-only access.
   - `linux/src/{tr_tailscale.[ch],tr_settings.[ch],main.c}` and `linux/src/host/{tr_host.[ch],tr_host_internal.h,tr_host_http.c,tr_host_status.c}`: requests over Tailscale Serve must come from the computer's owner or a login in `allowed-users` (`--any-user` turns this off); `/api/terminal*` routes; `--no-terminal`.
   - `linux/src/host/tr_host_term.[ch]` (new): shells over WebSocket.
   - `linux/src/tailhttp/{tailhttp.[ch],tailhttp_response.c}`: hand over a connection after an upgrade, the `101` reason phrase, and `X-Frame-Options: DENY` on pages.
   - `linux/CMakeLists.txt`, `linux/tests/{test_peers_auth.c,contracts/test_cli_subcommands.c}`, `tests/linux/test_terminal_contract.py` (new): tests.

7. Terminal screen in the browser viewer.
   - Added: `web/terminal.html`, `web/terminal/` (page scripts and style), `web/vendor/xterm/` (xterm.js 6.0.0 and addon-fit 0.11.0, MIT), `tests/terminal-ui.test.mjs`.
   - `web/{index.html,app.js,style.css,viewer.webmanifest,i18n.js,i18n/*.json}`: Terminal button in the toolbar and on the connection screen, and a home-screen shortcut.

8. Laptop link: sign-in for browsers without Tailscale, through Funnel.
   - `linux/src/host/tr_host_public.[ch]` (new): one-time codes, sign-ins and publishing.
   - `linux/src/host/{tr_host.c,tr_host_internal.h,tr_host_http.c}`: a separate public listener with its own route list, `/api/public*` controls for the owner, and stop/start with the host.
   - `linux/src/host/tr_host_term.[ch]`: a screen is cut off when its sign-in ends.
   - `linux/src/{tr_tailscale.[ch],tr_settings.[ch]}`: `tailscale funnel` on port 8443, and the `publicAccess` setting.
   - `linux/CMakeLists.txt`, `linux/tests/{test_peers_auth.c,contracts/test_direct_token_persistence.c}`: tests.

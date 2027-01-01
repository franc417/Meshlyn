# Third-Party Notices

## TailRemote

The `upstream/tailremote/` directory contains source derived from the TailRemote project by Lewis Orton:

- Upstream: https://github.com/LewisOrton/tailremote
- Upstream license: GNU Affero General Public License v3.0 (AGPL-3.0)
- Imported components: Linux native host, TailRTC, shared sources, and browser viewer.
- Import details: `upstream/tailremote/UPSTREAM.md`
- Upstream license text: `LICENSE`
- Additional third-party notices: `upstream/tailremote/THIRD_PARTY_LICENSES.md`

The imported source retains its upstream copyright headers and notices. Meshlyn-specific changes must be identified in the relevant commit history and should not remove upstream attribution.

## Legacy Tailscale-SSH project

The original Tailscale-SSH archive is used as a reference for feature migration. Apart from the keyboard port below, its source has not been copied into this repository. Before copying a legacy file, review its authorship, embedded notices, dependencies, and any third-party components. An AGPL license at the Meshlyn repository root does not erase or override third-party license terms that apply to individual files.

## remote-hid (on-screen keyboard)

`upstream/tailremote/web/mesh-keyboard.js` and `mesh-keyboard-layout.js` are a JavaScript port of the keyboard in the Tailscale-SSH `android/input-ui/` module, which was copied from https://github.com/franc417/remote-hid at commit `1d8377c`.

- License: MIT, Copyright (c) 2026 remote-hid contributors
- License text: `upstream/tailremote/web/mesh-keyboard.LICENSE`

## xterm.js (browser terminal)

`upstream/tailremote/web/vendor/xterm/` holds unmodified build files from the npm packages `@xterm/xterm` 6.0.0 and `@xterm/addon-fit` 0.11.0.

- Upstream: https://github.com/xtermjs/xterm.js
- License: MIT
- License texts: `upstream/tailremote/web/vendor/xterm/LICENSE` and `LICENSE.addon-fit`

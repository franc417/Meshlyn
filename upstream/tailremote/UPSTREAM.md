# TailRemote upstream source record

- Project: TailRemote
- Upstream repository: https://github.com/LewisOrton/tailremote
- License: AGPL-3.0 (see repository-root `LICENSE`)
- Imported source components: `linux/`, `tailrtc/`, `shared/`, and `web/`
- Upstream docs: `README.upstream.md`, `CHANGELOG.upstream.md`, and `THIRD_PARTY_LICENSES.md`
- Supplied archive root: `tailremote-main/`
- Changelog in supplied archive: includes release section `v2.5.1 (2026-12-27)`
- Exact Git commit SHA: **not available**; source ZIP contains no `.git` directory or commit metadata.

## Import policy

The source is retained as an upstream baseline. Do not remove copyright headers or license notices. Record every local patch or modification in commit messages and update this file with the relevant file paths and rationale. Before a release, identify the exact upstream Git commit corresponding to the imported snapshot or record that exact matching cannot be established and pin a verified upstream commit for future updates.

## Included components

- `linux/`: C11 native Linux host, Wayland capture/input, PipeWire audio, encoders, HTTP/control services, transfer functions, native Hub, CLI and tests.
- `tailrtc/`: pure C11 WebRTC host engine and C tests.
- `shared/`: shared TailOpus, clock and utility sources required by the Linux build.
- `web/`: browser viewer assets.

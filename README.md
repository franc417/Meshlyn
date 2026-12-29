# Meshlyn

**Meshlyn V2** is a native-first, Tailscale-oriented device access and remote desktop platform. It is being developed as a clean successor to the original Tailscale-SSH project.

This repository begins with an explicitly attributed upstream Linux host, browser viewer, shared media components, and TailRTC transport snapshot from [TailRemote](https://github.com/LewisOrton/tailremote). The first engineering milestone is to reproduce and test that known-working native baseline before adapting it into Meshlyn's own product architecture.

> **Development status:** bootstrap / upstream integration baseline. The imported Linux executable and UI still contain upstream TailRemote names and behaviour. They have not yet been rebranded or integrated with the original Tailscale-SSH device registry, SSH workflows, or custom Android input experience.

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
  tests/linux/ Linux HTTP, packaging, and native-panel contract/smoke tests
  tests/media/ Media clock contract test required by the Linux CMake project
  *.upstream   Preserved upstream documentation and changelog

docs/
  decisions/   Architecture decision records
  audit/       Findings from the original Tailscale-SSH source archive
scripts/       Reproducible local build/test entry points
.github/       CI workflows
```

The import is deliberately isolated under `upstream/tailremote/`. Meshlyn-specific adapters and services will be implemented outside that tree. The upstream Linux CMake project also consumes the root-level `tests/media/media_clock_contract.c` contract test; this sibling `tests/media/` directory is included in the import because it is a build input, not optional documentation. Any modifications to imported upstream files must be identified in commits and reflected in `upstream/tailremote/UPSTREAM.md`.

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

This builds the upstream Linux host from the imported source and runs its registered CTest suite. The executable is currently named `tailremote`; renaming and adapting it is a later, explicitly tracked task.

The imported Linux CMake project registers Python contract tests from `upstream/tailremote/tests/linux/`. The complete upstream `tests/linux/` directory is retained, including the HTTP/security contract test, Debian packaging contract test, native-panel lifecycle/fuzz test, and theme-watch test. The two upstream web-minification helpers used by Debian packaging are retained under `upstream/tailremote/scripts/`. Python's standard library is sufficient for these scripts; the HTTP contract test is passed the CMake-built `tailhttp_test_host` executable by CTest.

To rerun the registered host tests without rebuilding:

```bash
ctest --test-dir build/linux-host --output-on-failure
```

The first local Arch build compiled and linked all 310 build steps. Its initial CTest run passed 26 of 28 tests; the two failures were Python scripts missing from the initial source import, not native compilation or runtime assertion failures. This change restores those exact upstream test sources. Rerun `./scripts/build-linux-host.sh` to confirm the complete 28-test suite.

The Linux host requires a Wayland session and the system dependencies described in [`upstream/tailremote/linux/README.md`](upstream/tailremote/linux/README.md). Runtime screen-capture and input permissions are controlled by the compositor / desktop portal.

## Legacy functionality to preserve

The original Tailscale-SSH source was audited separately. Important candidates include:

- Adaptive quality and encoder-selection logic from `meshstream.py`.
- Existing browser controls and media diagnostics from `meshguestui.py`.
- The authenticated input protocol and stateful input-release behaviour from `mesh_input.py`.
- The editable Android keyboard, trackpad, and gesture implementation in `android/input-ui/`.
- Shared device/host models in `android/mesh-core/`.
- SSH discovery, account selection, and command workflows from the original project.

These are migration inputs, not yet copied into this repository. Their exact ownership, dependency, protocol, and license provenance will be checked before each import. The `meshphone.py` Termux/proot desktop workflow is a separate capability and is not the remote viewer.

See [`docs/audit/legacy-feature-map.md`](docs/audit/legacy-feature-map.md).

## Licensing and attribution

Meshlyn is licensed under **GNU Affero General Public License v3.0 (AGPL-3.0)**; see [`LICENSE`](LICENSE).

The imported TailRemote source retains its upstream attribution and license notices. Third-party components and additional notices are documented in [`upstream/tailremote/THIRD_PARTY_LICENSES.md`](upstream/tailremote/THIRD_PARTY_LICENSES.md) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

The upstream archive did not include Git metadata, so its exact commit SHA is not yet known. See [`upstream/tailremote/UPSTREAM.md`](upstream/tailremote/UPSTREAM.md). Do not treat the archive's branch name as a reproducible revision; pin the commit before the first release.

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

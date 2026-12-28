# Initial source and build validation

Date: 2026-12-28

## TailRTC

The imported TailRTC C11 engine was configured and built in a Linux x86_64 build environment with:

- GCC 14.2.0
- CMake 3.31.6
- OpenSSL 3.5.7
- Ninja
- `TAILRTC_CRYPTO_BACKEND=openssl`
- `TAILRTC_ENABLE_SANITIZERS=ON`
- `TAILRTC_BUILD_TESTS=ON`

Command:

```bash
./scripts/test-tailrtc.sh
```

Result: build succeeded and all 8 CTest cases passed:

- `test_sdp`
- `test_stun`
- `test_rtp_packetizer`
- `test_dtls_srtp`
- `test_bwe`
- `test_sctp`
- `test_session`
- `test_session_dualstack`

This validates the imported TailRTC unit/contract test suite in the build environment. After the CI-reported flake was investigated, the `test_session` audio case was run 30 consecutive times with ASan/UBSan enabled; all 30 runs passed. The fixed packet-count ceiling was removed from that test because its audio producer and UDP receiver share a thread, making packet-gap counts sensitive to OS scheduling. Functional audio delivery, startup-priority, frame-completion, and total-duration assertions remain. The observed packet run length is still printed for diagnosis.

This does not establish runtime performance, interoperability with every browser, capture support on the user's Arch machine, or end-to-end host/viewer operation.

## Full native Linux host

The full Linux host has not yet been built in this environment because the required Wayland/DRM development dependencies are not installed here. The CI-reported CMake failure was traced to the first import omitting `tests/media/media_clock_contract.c`, a sibling source file explicitly referenced by `linux/CMakeLists.txt`. That file has now been restored from the supplied TailRemote archive. A configure attempt proceeds past the missing-source check and stops at the unavailable `wayland-client` development package in this environment. The CI job and local build script remain the full-build validation path on a provisioned environment.

## Legacy source review

The original Tailscale-SSH archive was inspected for the existing Python streaming, input, browser UI, Termux desktop workflow, Android modules, and CI setup. Detailed source mapping is in `legacy-feature-map.md`.


## Developer Arch Linux host build (2026-12-28)

The developer's Arch Linux machine successfully configured and compiled the native host, linking the `tailremote` executable after installing `wayland-protocols` 1.50 and upgrading PipeWire components together. The build completed all 310 Ninja steps. The first host CTest run passed 26 of 28 tests; `test_tailhttp_contract` and `test_deb_packaging_contract` could not start because the initial Meshlyn import omitted their source scripts under the sibling `tests/linux/` directory. The exact upstream test directory has now been restored. The 28-test host suite must be rerun before treating the native-host test gate as green. The separate TailRTC sanitizer suite passed all 8 tests in 4.13 seconds on the developer's machine.

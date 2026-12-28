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

This validates the imported TailRTC unit/contract test suite in the build environment. It does not establish runtime performance, interoperability with every browser, capture support on the user's Arch machine, or end-to-end host/viewer operation.

## Full native Linux host

The full Linux host has not yet been built in this environment because the required Wayland/DRM development dependencies are not installed here. The CI job and local build script are included to validate it on a fully provisioned environment.

## Legacy source review

The original Tailscale-SSH archive was inspected for the existing Python streaming, input, browser UI, Termux desktop workflow, Android modules, and CI setup. Detailed source mapping is in `legacy-feature-map.md`.

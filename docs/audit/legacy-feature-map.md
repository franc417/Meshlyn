# Legacy Tailscale-SSH feature map

Source reviewed: user-provided `Tailscale-SSH-main.zip` archive. The source archive did not contain Git metadata; this document records file-level observations from that snapshot.

| Legacy source | Observed responsibilities | V2 treatment |
|---|---|---|
| `meshstream.py` | GStreamer source probing, video/audio pipeline candidates, H.264 access-unit parsing, RTP parsing, encoder process supervision, capture lifecycle, subscribers, stream hub, quality governor, diagnostics | Preserve algorithms and tests selectively; replace its transport/pipeline coupling with native host capture, encoding, and WebRTC interfaces. |
| `meshguestui.py` | Embedded browser guest/viewer page, H.264 WebCodecs decoding, canvas presentation, pointer/touch controls and status/diagnostic UI | Compare its useful UI and interaction behaviour with the imported browser viewer; port distinctive improvements rather than retaining its old WebSocket media framing. |
| `mesh_input.py` | Binary framed input protocol, hello/token pairing, pointer movement, scroll, button/key/text events, ping/pong, release-all, absolute mapping, stateful injector, uinput backend, host identity and service logic; also contains Sunshine-specific pairing/configuration/diagnostics | Preserve authentication lessons and input semantics; design a new versioned DataChannel/control protocol and native platform adapters. Remove Sunshine coupling from V2. |
| `meshphone.py` | Termux and proot distro provisioning, desktop startup/stop/status, TigerVNC/RFB sharing, Android/Termux diagnostics | Treat as a separate optional phone-host feature, not as the V2 phone viewer. Reassess after core launch. |
| `android/input-ui/` | Custom keyboard layouts and editing, key rendering, haptics, pointer policies, trackpad, touch/video-area gestures, unit tests | Keyboard and two gestures ported to the browser viewer (MIT notice kept). Floating keyboard and Auto pointer mode not ported. Still a source for an optional native client. |
| `android/mesh-core/` | Shared app models, host address, input bridge and core preferences/models | Selectively port stable data model concepts behind the new shared protocol. |
| `android/app/` and `android/stream/` | Android app, control/viewer activities and Moonlight Android integration | Keep app shell and independent controls where useful; remove Moonlight dependency from the new desktop streaming path. |
| `.github/workflows/ci.yml` | Python tests, Kotlin tests, Android build, Moonlight native core fetch and APK checks | Use as a checklist for existing feature regression coverage; replace Moonlight-specific pipeline gates. |

## Important security and maintenance findings

- The old repository archive contains `android/app/mesh-debug.keystore`. Do not treat a debug keystore as a production signing key; do not copy it into Meshlyn.
- The old `mesh_input.py` mixes reusable protocol/input components with many Sunshine-specific functions. Avoid moving the entire file as one unit.
- The old CI workflow assumes Moonlight native-core fetching and signing details. Those steps must not be copied into the new workflow unchanged.
- The old root archive has no project-level `LICENSE` file. Review authorship and all embedded third-party notices before porting code. The Meshlyn AGPL decision does not supersede any third-party license.

## Evidence and tests

The original archive includes Python tests for the streaming and input modules, Android `input-ui` unit tests, `mesh-core` tests, and a CI workflow covering Python/Kotlin/Android. Those tests should be mapped to V2 behaviour before removing the old implementation from the comparison baseline.

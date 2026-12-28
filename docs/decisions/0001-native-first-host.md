# ADR 0001: Native-first host

- Status: Accepted
- Date: 2026-12-28

## Context

Meshlyn V2 is intended to provide remote desktop, device management, SSH, and optional native clients. Media capture, encoding, audio, input, and session lifecycle need stable operating-system integration and predictable resource management.

## Decision

Use a native host as the privileged boundary for platform integration. Keep browser and mobile clients as viewers/controllers that consume stable protocols and APIs. Avoid making the browser or a desktop webview responsible for host process management.

The first target is Linux Wayland on Arch/GNOME. Cross-platform adapters will be added only after the Linux interfaces and contracts are stable.

## Consequences

- Native code owns capture, encoding, audio, OS input, and host resource lifecycle.
- The browser remains an essential client but is not the host runtime.
- Platform-specific code must live behind explicit interfaces.
- Additional native helpers must run with the least privilege required.

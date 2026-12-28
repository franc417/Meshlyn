# ADR 0003: Preserve legacy Tailscale-SSH capabilities

- Status: Accepted
- Date: 2026-12-28

## Decision

Treat the original Tailscale-SSH archive as a source of tested features and algorithms, not as a codebase to copy wholesale. Preserve device discovery, multi-account workflows, SSH operations, adaptive stream quality ideas, input protocol semantics, and the custom Android keyboard/trackpad experience where they remain useful.

Before importing any individual file, inspect its ownership, dependency, embedded license notices, tests, and platform assumptions. Prefer small, explicit adapters into Meshlyn's new session and transport contracts.

## Consequences

- Sunshine/Moonlight-specific pairing and process management are not part of the target desktop-streaming architecture.
- The Termux/proot VNC feature remains distinct from the remote viewer and can be evaluated separately.
- Existing protocol behaviour must be documented and tested before replacement.

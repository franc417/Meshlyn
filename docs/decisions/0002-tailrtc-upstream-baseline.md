# ADR 0002: TailRTC and native Linux upstream baseline

- Status: Accepted for evaluation
- Date: 2026-12-28

## Context

The supplied TailRemote source snapshot contains a C11 WebRTC host engine (TailRTC), a native Linux Wayland host, shared media components, and a browser viewer. The Meshlyn owner explicitly approved AGPL-3.0 licensing for Meshlyn and agreed to consider direct reuse of TailRemote source.

## Decision

Import the upstream Linux host, TailRTC, shared sources, and web viewer under `upstream/tailremote/` without rebranding or behavioural modifications in the first integration step. Build and test this baseline before making Meshlyn-specific changes. TailRTC is the primary transport candidate, not a blanket guarantee that it meets every future relay, multi-viewer, or multi-tailnet requirement.

## Constraints

- Preserve upstream copyright and license notices.
- Preserve third-party notices.
- Record the upstream commit SHA before a release; the provided ZIP lacks Git metadata, so the precise commit is currently unknown.
- Audit protocol and lifecycle limitations before extending the engine.
- Do not silently rename upstream product identifiers in the imported baseline.

## Consequences

The first native binary may still be named `tailremote`. Meshlyn product branding and adapters are a later milestone. The source snapshot is a vendor baseline and must be compared with a pinned upstream revision before release.

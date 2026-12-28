# Contributing to Meshlyn

## Branches and commits

- Use focused branches such as `feature/device-registry` or `fix/session-cleanup`.
- Do not push directly to `main`.
- Keep upstream-derived code under `upstream/tailremote/` unless an ADR approves a move.
- Do not remove copyright headers, license files, or third-party notices.

## Required checks

For TailRTC changes:

```bash
./scripts/test-tailrtc.sh
```

For Linux host changes:

```bash
./scripts/build-linux-host.sh
```

Run the relevant test suite and include test output in the pull request description.

## Documentation rule

Every change to code, build configuration, dependencies, supported behaviour, security posture, or CI must update the root `README.md` in the same pull request. Update the relevant detailed documentation as well.

## Upstream-derived code

The TailRemote snapshot is licensed under AGPL-3.0. Keep its notices intact. Record any modifications to upstream files in commit messages and in `upstream/tailremote/UPSTREAM.md`. Do not copy additional third-party code without checking its license first.

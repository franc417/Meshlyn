# Security Policy

## Reporting vulnerabilities

Please do not publish credentials, access tokens, private keys, pairing secrets, or sensitive session data in public issues. Report security concerns privately to the repository maintainers.

## Development requirements

- Never commit personal access tokens, API keys, pairing tokens, private keys, or real certificates.
- Keep host services bound to the intended interfaces and document any listener exposure.
- Require authenticated, authorized sessions before enabling remote input or file transfer.
- Preserve SSH host-key verification in SSH workflows.
- Treat tailnet membership as a network identity signal, not as automatic application authorization.
- Validate browser origins, session permissions, input bounds, and file-transfer paths.
- Avoid logging credentials or sensitive clipboard/file contents.

Security-sensitive changes must include tests and a README/security documentation update.

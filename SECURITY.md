# Security Policy

## Supported Versions

| Version / Branch | Supported |
| --- | --- |
| `Development` (default branch) | Yes |
| Latest automated alpha pre-release | Yes |
| Older alpha tags / forks | No |

## Threat Model

Tibia ImGui Map Editor parses untrusted local and user-supplied files, including `.otbm`, `.sec`, `.otb`, `.srv`, `.dat`, `.spr`, Protobuf `appearances.dat`, `.xml`, `.toml`, and `.json` files. Memory-safety issues, path traversal, integer overflows, or denial-of-service bugs in parsers or asset loaders are treated as security-relevant.

## Reporting a Vulnerability

Please **do not** open a public GitHub issue for security vulnerabilities.

Instead, submit a private report via GitHub Security Advisories:

- <https://github.com/Open-Tibia-Tools/tibia-imgui-map-editor/security/advisories/new>

Include:

1. Affected commit SHA or alpha release tag, and OS/architecture.
2. Minimal reproduction steps (and a sanitized sample file if safe to share).
3. Impact assessment (crash/OOB/code execution/path traversal/data corruption).

We aim to acknowledge reports within 7 days and coordinate a fix before public disclosure.

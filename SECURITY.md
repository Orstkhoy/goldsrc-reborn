# Security Policy

## Supported Versions

GoldSrc Reborn is currently in **active Early Alpha**. Security fixes ship on the rolling `main` branch and in the latest `v0.11.x` alpha release series:

| Version | Supported |
| :--- | :--- |
| `v0.11.x` (`v0.11.4.1` & `main`) | Yes |
| `<= v0.11.4` | No — please upgrade to `v0.11.4.1` or latest `main` |

## Security Scope

We treat issues in the following areas as security-relevant:

- **Multiplayer UDP Networking & Map Downloads (`engine/net/`):** Remote memory corruption, out-of-bounds reads/writes, remote code execution, session/disconnect spoofing, amplification/DoS vectors, path traversal in FastDL / chunked UDP `.bsp` downloads (`sanitize_download_map_basename` + IEEE `CRC32`), or authentication bypasses in `NetChannel`, snapshot decoding, `A2S_INFO`, stateless Room Code tokens (`invite_code.hpp`), or RCON (`rcon_password`).
- **Master, STUN & NAT Tunnel Relay (`tools/gsr_relay.cpp`):** Packet amplification, open-relay forwarding bypasses (`RelayForward` registered-host gating), memory exhaustion, spoofing, or crash bugs in the self-hostable `gsr_relay` UDP server.
- **Binary Asset & Config Parsers (`engine/formats/`, `engine/audio/`, `engine/core/`):** Out-of-bounds memory access, integer overflows, zip-slip / decompression bombs, uncontrolled allocation amplification, or command injection when loading untrusted `.bsp`, `.wad`, `.mdl`, `.spr`, `.tga`, `.wav`, `.mp3`, `.pak`, `.zip`/`.pk3`, `.res`, `mapcycle.txt`, or `.cfg` files.
- **Virtual File System & Host Launchers (`engine/core/src/vfs.cpp`, `platform/`):** Path traversal / directory escape (`..`, symlinks), arbitrary shell/URL command injection in CLI arguments or `goldsrc-reborn://join/` room links, and runtime upscaler DLL search-path hijacking (`engine/rhi/src/upscalers/`).

*(Note: Classic 32-bit/64-bit native mod shared libraries loaded intentionally by the user via `engine/compat` run unsandboxed with full user privileges by design; a sandboxed WebAssembly mod runtime is planned for `v1.0.0`.)*

## Reporting a Vulnerability

Please **do not open a public GitHub Issue** for undisclosed security vulnerabilities.

Instead, report vulnerabilities privately through [**GitHub Security Advisories**](https://github.com/Orstkhoy/goldsrc-reborn/security/advisories/new). Include:

1. Affected engine version / commit hash, platform, and subsystem.
2. Minimal reproduction steps, proof-of-concept packet/asset fixture (clean-room synthetic data only — never attach proprietary game files), or stack trace (`ASan`/`UBSan` output welcome).
3. Impact assessment (crash/DoS, OOB read/write, auth bypass, path escape, etc.).

We aim to acknowledge reports within **72 hours** and ship a tested hotfix across all 4 platforms (**Windows x64**, **Linux x64**, **macOS arm64**, and **Android arm64-v8a**) promptly.

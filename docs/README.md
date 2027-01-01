# GoldSrc Reborn — Documentation Hub

Welcome to the **`goldsrc-reborn`** technical documentation hub. GoldSrc Reborn follows a **One Fact, One File** rule so every specification, status table, and release checklist has a single authoritative home.

## 1. Core Overview, Compatibility & Roadmap

| Document | Purpose |
| :--- | :--- |
| [**`../README.md`**](../README.md) | Storefront overview, quick-start downloads, latest release summary, controls, and desktop/Android build quickstart |
| [**`COMPATIBILITY.md`**](COMPATIBILITY.md) | Honest Early Alpha playability matrix across Half-Life 1, Counter-Strike 1.6, Multiplayer, custom mods, platforms, renderers, and launchers |
| [**`ROADMAP.md`**](ROADMAP.md) | Engineering invariants, active & upcoming milestones (campaign updates → `v0.12.0` → `v1.0.0`), and newest-first shipped milestone index |
| [**`ARCHITECTURE.md`**](ARCHITECTURE.md) | High-level C++20 engine design, multi-backend `gsr::rhi` + Hardware RT, mobile TBDR strategy, `gsr_engine_ffi` launchers, `engine/compat`, and `<= 1,350`-line modular `.cpp` layout |
| [**`../CHANGELOG.md`**](../CHANGELOG.md) | Complete release-by-release changelog from `v0.1.0` through `v0.11.7` |

## 2. Contributor, Agent & Release Operations

| Document | Purpose |
| :--- | :--- |
| [**`../AGENTS.md`**](../AGENTS.md) | Architecture invariants, acyclic module DAG, `<= 1,350`-line file cap, One-Fact-One-File map, coordinate conventions, and AI agent / contributor rules |
| [**`../CONTRIBUTING.md`**](../CONTRIBUTING.md) | Local build & CTest domain suite commands, `preflight.py --clippy`, `check_ffi_abi.py`, Cargo/Gradle notes, PR expectations, and `F10` bug reporting |
| [**`../SECURITY.md`**](../SECURITY.md) | Supported alpha versions (`v0.11.x` & `main`), security scope (`engine/net`, `gsr_relay`, FastDL, parsers, VFS), and private GitHub Security Advisory disclosure |
| [**`operations/PLAYTEST_CHECKLIST.md`**](operations/PLAYTEST_CHECKLIST.md) | 6-part pre-release smoke checklist covering Windows Rust Launcher, HL1 DM, CS 1.6, HL1 Campaign intro, Multiplayer/Room Codes/`F10`, and Android Compose/SAF/TBDR RT |
| [**`operations/RELEASE_PLAYBOOK.md`**](operations/RELEASE_PLAYBOOK.md) | End-to-end 3-platform release runbook (`preflight.py --clippy`, Release + `ASan/UBSan` CTest, `bump_version.py`, full 19-MD doc sync, 4-job CI gate, tag & `SHA256SUMS.txt` verification) |

## 3. Subsystem Design Specifications

| Document | Purpose |
| :--- | :--- |
| [**`specs/BOT_AI_DESIGN.md`**](specs/BOT_AI_DESIGN.md) | Shared C++20 AI Core (`gsr_ai`), `64u` indoor/walkable-glass BSP `NavGraph`, 1:1 `PlayerMove` locomotion, posed StudioMDL OBB hitboxes & shot-time 3D ballistics, Live PiP Bot Camera & Puppeteer, Condition-Zero difficulty curves, Fear/`PlayerMove` Hostage AI, and DM Bounty Coalition |
| [**`specs/SHADERS_AND_RHI.md`**](specs/SHADERS_AND_RHI.md) | Cross-backend SPIR-V / HLSL / MSL shader & pipeline parity specification (`<= 128 B` push constants, Early-Z opaque vs. `{` alpha-cutout split, mip-0 lightmaps, TBDR depth `StoreOp::DontCare`, 2D hardware scissor clipping, sRGB `SPR_ADDITIVE` HUD, `128x128` 4x4 decal atlas) |
| [**`specs/RAY_TRACING.md`**](specs/RAY_TRACING.md) | Shipped Hybrid Raster + Compute Inline `RayQuery` architecture across DirectX 12 (DXR 1.1), Vulkan 1.2+ (Desktop + Android 2x `<= 4`-MRT Mobile TBDR G-buffer), and Apple Metal (`MTLAccelerationStructure`), plus built-in SVGF and runtime Streamline DLSS / FidelityFX FSR 4 & 2.4 adapters |
| [**`specs/MULTIPLAYER_AND_RELAY.md`**](specs/MULTIPLAYER_AND_RELAY.md) | Authoritative HL1 & CS 1.6 UDP multiplayer (`NetChannel`, unified 44-weapon `NetWeaponId`, CS round/economy director, lerped multi-hitgroup lag comp, stateless `GSR-` Room Codes, Desktop + Android IMA-ADPCM voice, `mapcycle.txt`/`rtv`, FastDL/UDP `.bsp` transfer, and `gsr_relay` STUN/`RelayForward` NAT tunneling) |

## 4. Historical Archive

| Document | Purpose |
| :--- | :--- |
| [**`archive/PRE_V090_PLAN.md`**](archive/PRE_V090_PLAN.md) | Completed pre-`v0.9.0` Vulkan hardening, campaign entity, and RHI isolation gate (archived for historical context) |
| [**`archive/FRIENDS_AND_INVITES.md`**](archive/FRIENDS_AND_INVITES.md) | Historical `v0.8.14`–`v0.11.3` Friends, Presence & Invite specification (archived in `v0.11.4`; stateless Room Codes retained in `invite_code.hpp` — see [`specs/MULTIPLAYER_AND_RELAY.md`](specs/MULTIPLAYER_AND_RELAY.md)) |

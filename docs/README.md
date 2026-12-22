# GoldSrc Reborn — Documentation Hub

Welcome to the **`goldsrc-reborn`** technical documentation hub. GoldSrc Reborn follows a **One Fact, One File** rule so every specification, status table, and release checklist has a single authoritative home.

## 1. Core Overview, Compatibility & Roadmap

| Document | Purpose |
| :--- | :--- |
| [**`../README.md`**](../README.md) | Storefront overview, quick-start downloads, latest release summary, controls, and desktop/Android build quickstart |
| [**`COMPATIBILITY.md`**](COMPATIBILITY.md) | Honest Early Alpha playability matrix across Half-Life 1, Counter-Strike 1.6, custom mods, platforms, renderers, and launchers |
| [**`ROADMAP.md`**](ROADMAP.md) | Engineering invariants, active & upcoming milestones (`v0.10.3` → `v0.11.0` → `v0.12.0` → `v1.0.0`), and newest-first shipped milestone index |
| [**`ARCHITECTURE.md`**](ARCHITECTURE.md) | High-level C++20 engine design, multi-backend `gsr::rhi`, mobile TBDR strategy, `gsr_engine_ffi` launchers, `engine/compat`, and modular `.cpp` layout |
| [**`../CHANGELOG.md`**](../CHANGELOG.md) | Complete release-by-release changelog from `v0.1.0` through the latest shipped tag |

## 2. Contributor, Agent & Release Operations

| Document | Purpose |
| :--- | :--- |
| [**`../AGENTS.md`**](../AGENTS.md) | Architecture invariants, acyclic module DAG, One-Fact-One-File map, coordinate conventions, and AI agent / contributor rules |
| [**`../CONTRIBUTING.md`**](../CONTRIBUTING.md) | Local build & CTest domain suite commands, `check_ffi_abi.py`, Cargo/Gradle notes, PR expectations, and `F10` bug reporting |
| [**`../SECURITY.md`**](../SECURITY.md) | Supported alpha versions, security scope (`engine/net`, `gsr_relay`, parsers, VFS), and private GitHub Security Advisory disclosure |
| [**`operations/PLAYTEST_CHECKLIST.md`**](operations/PLAYTEST_CHECKLIST.md) | 6-part pre-release smoke checklist covering Windows Rust Launcher, HL1 DM, CS 1.6, HL1 Campaign intro, Multiplayer/`F10`, and Android Compose/SAF |
| [**`operations/RELEASE_PLAYBOOK.md`**](operations/RELEASE_PLAYBOOK.md) | End-to-end 4-platform release runbook (`check_ffi_abi.py`, Release + `ASan/UBSan` CTest, `bump_version.py`, 5-job CI gate, tag & `SHA256SUMS.txt` verification) |

## 3. Subsystem Design Specifications

| Document | Purpose |
| :--- | :--- |
| [**`specs/BOT_AI_DESIGN.md`**](specs/BOT_AI_DESIGN.md) | Shared C++20 AI Core (`gsr_ai`), `64u` indoor/walkable-glass BSP `NavGraph`, 10 Hz perception, spring aim, IAUS Utility AI, `SquadBlackboard` death memory & `Trade` peeks, DM Bounty Coalition, and `bot_debug 0..3` |
| [**`specs/SHADERS_AND_RHI.md`**](specs/SHADERS_AND_RHI.md) | Cross-backend SPIR-V / HLSL / MSL shader & pipeline parity specification (`<= 128 B` push constants, Early-Z opaque vs. `{` alpha-cutout split, mip-0 lightmaps, TBDR depth `StoreOp::DontCare`, `_SRGB` output handling) |
| [**`specs/RAY_TRACING.md`**](specs/RAY_TRACING.md) | Hybrid Raster + Compute Inline `RayQuery` architecture (DX12 → Vulkan 1.2+ → Metal), DLSS-RR / FSR 4 G-buffer & motion-vector contract, runtime upscaler/denoiser plugin boundary (SVGF, Streamline, FidelityFX 2.4), and 5-PR rollout plan |

## 4. Historical Archive

| Document | Purpose |
| :--- | :--- |
| [**`archive/PRE_V090_PLAN.md`**](archive/PRE_V090_PLAN.md) | Completed pre-`v0.9.0` Vulkan hardening, campaign entity, and RHI isolation gate (archived for historical context) |
| [**`archive/FRIENDS_AND_INVITES.md`**](archive/FRIENDS_AND_INVITES.md) | Historical `v0.8.14`–`v0.11.3` Friends, Presence & Invite specification (archived in `v0.11.4`; stateless Room Codes retained in `invite_code.hpp`) |

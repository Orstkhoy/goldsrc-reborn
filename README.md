<div align="center">

# GoldSrc Reborn (`goldsrc-reborn`)

**A modern, clean-room C++20 GoldSrc-compatible engine for Half-Life 1, Counter-Strike 1.6 & classic mods — powered by native Vulkan, DirectX 12 & Apple Metal.**

[![Latest Release](https://img.shields.io/github/v/release/Orstkhoy/goldsrc-reborn?include_prereleases&style=for-the-badge&color=f59c1e&label=Release)](https://github.com/Orstkhoy/goldsrc-reborn/releases)
[![CI Status](https://img.shields.io/github/actions/workflow/status/Orstkhoy/goldsrc-reborn/ci.yml?branch=main&style=for-the-badge&label=CI)](https://github.com/Orstkhoy/goldsrc-reborn/actions/workflows/ci.yml)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![Vulkan](https://img.shields.io/badge/Vulkan-1.1%2B-AC162C?style=for-the-badge&logo=vulkan&logoColor=white)](engine/rhi/src/vulkan/)
[![DirectX 12](https://img.shields.io/badge/DirectX-12-107C10?style=for-the-badge&logo=windows&logoColor=white)](engine/rhi/src/dx12/)
[![Metal](https://img.shields.io/badge/Apple-Metal-555555?style=for-the-badge&logo=apple&logoColor=white)](engine/rhi/src/metal/)
[![Platforms](https://img.shields.io/badge/Platforms-Windows%20%7C%20macOS%20%7C%20Linux%20%7C%20Android-2ea44f?style=for-the-badge)](https://github.com/Orstkhoy/goldsrc-reborn/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue?style=for-the-badge)](LICENSE)

[Playability Status](#current-playability-status-early-alpha) · [Downloads](#downloads) · [Latest Update (v0.10.2.2)](#latest-update--v01022-multiplayer-bot-navgraph-audio--launcher-hotfix) · [Features](#feature-highlights) · [Controls](#controls) · [Architecture](#architecture) · [Building](#building) · [Docs](docs/README.md) · [Compatibility](docs/COMPATIBILITY.md) · [Changelog](CHANGELOG.md) · [Roadmap](docs/ROADMAP.md)

</div>

> **Goal:** Run classic GoldSrc games and mods (Half-Life 1, Counter-Strike 1.6, community mods) at locked **120+ FPS** across **Windows**, **macOS (Apple Silicon)**, **Linux**, and **Android** — powered by a clean, backend-agnostic C++20 RHI with native **Vulkan**, **DirectX 12**, and **Apple Metal** backends.

---

## Current Playability Status (Early Alpha)

> **Public Alpha Notice:** GoldSrc Reborn is in active early development. Many core engine systems work, **but it is not yet a complete replacement for playing through the full Half-Life 1 campaign.** Testers are welcome — press **`F10`** in-game or open the **Bug Report** tab in the Launcher to submit bugs with automatic map/coordinate diagnostics.

| Mode / Game | Status | Reality Check |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Early intro maps (`c0a0`–`c1a0e`) load and are actively being fixed, but scripted sequences, triggers, and later chapters are incomplete — you cannot play through the campaign yet (`v0.10.2.2`). |
| **Half-Life 1 Deathmatch (`crossfire`, `rapidcore`, etc.)** | 🟢 **Mostly Playable** | Maps, retail `pak0.pak` & loose `/valve/` installs, vanilla Crowbar + 9mm Handgun spawn loadout, 5-bucket weapon HUD & Satchel Charges, Smart Bots with indoor/walkable-glass `NavGraph`, ALT-fire & clean Tau/Gluon audio, Anti-Snowball Bounty Coalition, `TAB` scoreboard, `d_*` kill log, unbreakable glass (`matUnbreakableGlass`), rotating spawns, and `crossfire` nuke trigger work (`v0.10.2.2`). |
| **Counter-Strike 1.6 (Offline Bots / Surf)** | 🟢 **Mostly Playable (Alpha)** | Buy menu, C4/hostages, Smart Bots (`gsr_ai` economy, utility lineups, death memory, nav & `bot_debug 0..3`), live bot-kill scoreboard & authentic `d_*` kill log, 100 Hz surf physics, spectator mode, and authentic HUD (`cl_hitmarker 0`) work (`v0.10.2.2`). |
| **Multiplayer (LAN / Online / Friends)** | 🟡 **Partially Playable (Experimental)** | Create Server, Server Browser, Friends, `GSR-` invite codes, and UDP networking are implemented, but still need broader playtesting and bugfixes (`v0.10.2.2`). |
| **Half-Life: Hazard Course (`t0a0`)** | 🟡 **Partially Playable** | Movement, long-jump, ladders, water, hologram voice queue, and shooting range work; some scripted prompts are still WIP (`v0.10.2.2`). |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by the Launcher; BSP/WAD/MDL/PAK assets load, mod-specific DLL logic varies (`v0.10.2.2`). |

See the full breakdown in [**`docs/COMPATIBILITY.md`**](docs/COMPATIBILITY.md) or check open issues on [**GitHub Issues**](https://github.com/Orstkhoy/goldsrc-reborn/issues).

---

## Downloads

Prebuilt binaries for every release are published automatically on [**GitHub Releases**](https://github.com/Orstkhoy/goldsrc-reborn/releases):

| Platform | Package | Quick Start |
| --- | --- | --- |
| **Android (`arm64-v8a`)** | `goldsrc-reborn-v0.10.2.2-android-arm64-v8a.apk` | Install on Android 8.0+ (Vulkan) and pick your Half-Life `/valve/` folder via Storage Access Framework |
| **Windows x64** | `goldsrc-reborn-v0.10.2.2-windows-x64.zip` | Unzip and run `goldsrc_launcher.exe` (Rust + Direct FFI) or `goldsrc_reborn.exe` — switch **DirectX 12 / Vulkan** in **Graphics & Config** |
| **Linux x64** | `goldsrc-reborn-v0.10.2.2-linux-x64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` |
| **macOS (`arm64` Metal)** | `goldsrc-reborn-v0.10.2.2-macos-arm64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` (Metal default; switchable in Graphics Settings) |

*(Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not bundled. Bring your own `/valve/` folder.)*

---

## Latest Update — `v0.10.2.2` (Multiplayer, Bot NavGraph, Audio & Launcher Hotfix)
- **Windows Launcher Relaunch, HL1 Direct Launch & UI Contrast (`#36`):** Fixed Win32 window-class, Raw Input, timer, and cursor re-entry cleanup in `platform/desktop/` so `goldsrc_launcher.exe` can launch, exit, and relaunch games cleanly without exit code `1`; fixed `--game=valve` dropping Half-Life into the old in-engine launcher UI instead of Half-Life's title screen; improved inactive tab text contrast in `goldsrc_launcher.exe`.
- **Indoor & Walkable-Glass Bot `NavGraph` Overhaul (`#40`):** Added ceiling-aware multi-height floor probing and sweeps for low-ceiling indoor corridors/doorways and walkable glass (`NavSolidFlags::kStatic`/`kDoor`/`kBreakable`), explicit `ladder_volumes()` seeding/top-dismount linking, indoor entity seeding (`info_node`, teleporters, pickups, `func_plat`, `64u` grid / `4096` node budget), and nearest-first `collect_debug_edges()` sorting (fixing `datacore.bsp` and reaching 100% target coverage on 11/12 official HL1 DM maps).
- **Tau Cannon ALT & Gluon Gun Looping Audio Fix (`#41`):** Prevented one-shot playback of GoldSrc `'cue '`-marked WAVs from looping indefinitely in `AudioEngine::play()`, and added tracked `gauss_charge_voice_` and `egon_beam_voice_` loop handles that stop immediately on fire release, ammo depletion, weapon switch, death, menu/console open, or world unload.

> **Up Next:** **`v0.10.3`** (controllable map vehicles like `subtransit.bsp` & mounted map guns/cannons like `crossfire.bsp`) and **`v0.11.0 — Playable Half-Life 1 Campaign`** (`c0a0`–`c5a1`), including HECU Marines, Scientists, Barneys, and Xen monsters on the Shared AI Core! See [**`docs/ROADMAP.md`**](docs/ROADMAP.md).

<details>
<summary><strong>Previous Releases (v0.9.0 – v0.10.2.1)</strong> — click to expand</summary>

| Version | Highlights |
| :--- | :--- |
| **`v0.10.2.1`** | Windows launcher Direct FFI ABI crash fix & `--self-test` + `check_ffi_abi.py`, CS coalition isolation & bot teardown (`#32`), DX12/BSP30 lightmap sliver fix (`#33`), authentic `sprites/hud.txt` `d_*` kill log (`#34`), and live bot-kill & HL1 DM `TAB` scoreboards (`#35`) |
| **`v0.10.2`** | Smart Bots tactical upgrades & detailed `NavGraph` map learning (`bot_debug 1/2/3`, Sector Callouts, AI Brain Inspector, anti-pattern death memory, CS utility lineups, HL1 DM item timing/bunker rush/satchel traps), static MSVC CRT & Bots tab in Windows/Android launchers |
| **`v0.10.1`** | Kotlin + Jetpack Compose Android Launcher, Rust `eframe`/`egui` Windows Launcher (`goldsrc_launcher.exe`), and `gsr_engine_ffi` C-ABI Direct FFI |
| **`v0.10.0.2`** | Full-Engine Hardening, RHI, Physics & Netcode Hotfix: security/RCON/relay hardening, DX12/Metal/Vulkan RHI fixes, real-time audio safety, Hull 2 & `base_velocity_` carry, `NavGraph` & world lifecycle parity |
| **`v0.10.0.1`** | Smart Bots, Coalition, Weapon Buckets & Satchel Hotfix: 5-bucket HL1 HUD & Satchel Charges (`#26`, `#28`), HL1 bot sounds & ALT-fire (`#27`), strict DM Coalition truce/search (`#30`), game-switch bot cleanup & `bot_debug` (`#31`) |
| **`v0.10.0`** | **Next-Gen Smart Bots Overhaul:** Shared C++20 AI Core (`gsr_ai`, BSP `NavGraph`, 3-point LOS/FOV/hearing, spring aim, IAUS Utility AI, `SquadBlackboard`), CS 1.6 economy & fire-discipline adapter, HL1 DM pickup routing + **Anti-Snowball Bounty Coalition**, and live `bot_debug` overlay ([`docs/specs/BOT_AI_DESIGN.md`](docs/specs/BOT_AI_DESIGN.md)) |
| **`v0.9.7.1`** | Multiplayer, Deathmatch & Spectator Hotfix: HL1 DM vanilla loadout & HL1 bot weapons (`#21`), `matUnbreakableGlass` (`#22`), CS command isolation (`#23`), spectator 3rd-person PVS (`#24`), MP `host` team spawns & combat (`#25`) |
| **`v0.9.7`** | Multiplayer, Friends & CS 1.6 Overhaul: CS MP physics & T/CT teams (`#8`), Launcher Edit Name & real Friend Invite codes, CS grenade models + CT Tactical Shield (`#18`), hide `[E] USE` in CS (`#17`), bot C4 plant/defuse (`#19`), walkable slope adhesion (`#20`) |
| **`v0.9.6.3`** | Physics & Map Hotfix: high-res Win32 frame limiter (`#14`), surf boosters (`#11`, `#16`), `sv_stepsize` (`#12`), drop-gate collision (`#13`), `crossfire` nuke (`#7`), `cs_italy` chickens (`#9`), spawn overlap (`#10`), bot jail teleports (`#15`) |
| **`v0.9.6.2`** | Multiplayer Hotfix: 100 Hz high-FPS multiplayer `UserCmd` physics parity & authentic CS 1.6/HL1 remote player models (`#6`) |
| **`v0.9.6.1`** | Gameplay Hotfix: HL1 DM bot hitscan/audio (`#1`), spawn rotation (`#2`), DM monster filtering (`#3`), MP5 grenades (`#4`), vanilla CS HUD `cl_hitmarker 0` (`#5`) |
| **`v0.9.6`** | Modern 4-tab dark-slate Launcher (`Library`, `Friends`, `Graphics`, `Bug Report`), crisp stroke font atlas, Steam auto-detect, `F10` bug capture |
| **`v0.9.5`** | Neutral multi-game launcher, split engine/mod configs, fullscreen mouse coordinate scaling fix, 100 Hz fixed-step physics, 16 HL1/CS 1.6 fixes |
| **`v0.9.4`** | Major QA pass: CS 1.6 surf teleporters, MDL chrome UVs, `c0a0` tram doors, clean `Disconnect`, fullscreen resolution switching |
| **`v0.9.3`** | Classic CS 1.6 Create Server, 5-tab Server Browser, Friends & `gsr_relay` UDP presence server (DLSS 5 temporarily removed) |
| **`v0.9.0`–`v0.9.2`** | Native DirectX 12 & Apple Metal backends, in-settings renderer switcher, `cl_showfps`, `net_graph 0..3`, 4-platform automated CI/Release |

See **[CHANGELOG.md](CHANGELOG.md)** for the complete version history from `v0.1.0` onward.

</details>

## Feature Highlights

| Subsystem | Capabilities |
| --- | --- |
| **Multi-API RHI Renderer** | Native **Vulkan 1.1+**, **DirectX 12**, and **Apple Metal** backends switchable in-game (`r_backend`); BSP v30 geometry, overbright lightmaps, animated lightstyles, 6-sided TGA skyboxes, PVS + frustum culling, GPU mipmaps, `DEVICE_LOCAL` VRAM & unified-memory fast paths, live resolution & fullscreen switching, `cl_showfps`, `net_graph 0..3`, and `r_speeds 1` |
| **Models & Animation** | Native MDL v10 loader with RLE bone animation, SLERP interpolation, external `*t.mdl` texture models, and `*01.mdl`–`*08.mdl` sequence groups for first-person viewmodels (`v_*.mdl`), 3D world pickups (`w_*.mdl`), player models, and NPCs |
| **World & Physics** | GoldSrc `pm_shared`-style player movement (18u step-up, crouch Hull 3, water, ladders, Long Jump, tram base-velocity inheritance), exact BSP world & submodel clip hulls, `func_tracktrain` with HLSDK `wheels` lookahead, `func_train`, `func_plat`, `func_door`/`func_door_rotating`, `momentary_*`, `func_pushable`, `func_conveyor`, triggers, and `GSR_SAVE_V1` Save/Load |
| **Arsenal & Combat** | Full 11-weapon HL1 arsenal (Crowbar, 9mm, .357, SPAS-12, MP5, Hand Grenade, Satchel Charge, Crossbow, RPG, Tau Cannon/Gauss, Gluon Gun/Egon) with authentic 5-bucket HUD & alt-fire, CS 1.6 28-weapon arsenal + Tactical Shield, and toggleable HEV flashlight cone |
| **Smart Bots (`gsr_ai`)** | Zero-allocation C++20 AI core with spatial-hashed BSP `NavGraph` (danger heatmaps, Sector Callouts, CSR A*), 3-point LOS/FOV/hearing, spring-damper aim, IAUS Utility AI, `SquadBlackboard` death memory & `Trade` peeks, CS 1.6 economy & utility lineups, HL1 DM item timing + Anti-Snowball Bounty Coalition, bot ALT-fire, and live `bot_debug 0..3` Brain Inspector |
| **Audio & UI** | 3D spatial WAV audio mixer (AAudio / WinMM / ALSA / Null), `sentences.txt` voice queue, authentic VGUI2 & GoldSrc UI loader (`BackgroundLayout.txt` TGA backgrounds, `GameMenu.res`, `ClientScheme.res`, `sprites/hud.txt` + `640hud*.spr` additive HUD digits & `d_*` kill icons, CS 1.6 Radar, Buy Menu `B`, Team Select `M`, CT/T & HL1 DM Scoreboard `TAB`, and beveled Console `~`) |
| **Multiplayer & Compat** | Authoritative UDP client/server with delta snapshots, IMA-ADPCM voice chat, reliable chat, `A2S_INFO` LAN discovery, `gsr_relay` Friends/Invites, and an isolated C-ABI compatibility bridge (`engine/compat`) |

---

## Controls

<details>
<summary><strong>Desktop (Windows, macOS & Linux) & Console Commands</strong></summary>

| Input | Action |
| --- | --- |
| `W` `A` `S` `D` + Mouse | Move & locked-cursor FPS look |
| `Space` / `Ctrl` / `Shift` | Jump (Long Jump when crouching + moving with module) / Crouch / Sprint (Silent Walk in CS 1.6) |
| `LMB` / `RMB` / `R` | Primary Fire / Alt-Fire / Reload |
| `1`–`5` / Mouse Wheel | Select / Cycle Weapons (authentic 5-bucket slots in HL1) |
| `E` | Use (buttons, cranks, chargers, doors, hostages, friendly NPCs) |
| `F` | Toggle HEV Flashlight |
| `F6` / `F9` | Quick Save / Quick Load |
| `B` / `M` / `Q` / `G` | CS 1.6 Buy Menu (`1`–`8`, `0` back, or click) / Team Select / Quick-Switch (`lastinv`) / Drop Weapon |
| `K` | Push-To-Talk Multiplayer Voice Chat (`+voicerecord`) |
| `F11` / `Alt+Enter` | Toggle Borderless Fullscreen (Windows & Linux) |
| `TAB` / `ESC` / `~` / `F10` | Scoreboard (CT/T split in CS 1.6; BOT/Bounty in HL1 DM) / Main Menu / Developer Console / Bug Report Capture |

**Useful Console Commands:** `map <name>`, `maps`, `r_backend auto|dx12|vulkan|metal`, `r_width <px>`, `r_height <px>`, `r_fullscreen 0|1`, `cl_showfps 0|1`, `net_graph 0..3`, `r_speeds 0|1`, `bot_quota <n>`, `bot_difficulty 0..3`, `bot_add`, `bot_kick`, `bot_freeze 0|1`, `bot_stop 0|1`, `bot_debug 0..3`, `sv_restart 1`, `sv_alltalk 0|1`, `voice_scale <f>`, `sv_cheats 0|1`, `noclip`, `god`, `impulse 101`, `gl_vsync 0|1`, `fps_max <n>`, `fov <deg>`, `save <slot>`, `load <slot>`, `connect <ip:port>`

</details>

<details>
<summary><strong>Android Touch & Controller Controls</strong></summary>

- Left visual thumbstick for movement, right-side swipe (and drag-to-aim directly on `FIRE`) for camera look, plus customizable Touch Layout Editor and hardware Gamepad support.
- Dedicated `FIRE`, `ALT`, `JMP`, `CRCH`, `USE`, `RLD`, `MIC` (Push-to-Talk), `FLSH`, `WEP`, and `MENU` buttons, plus auto-toggled CS 1.6 controls (`BUY` + `1`–`8`, `TEAM`, `DROP`, `Q`, `BOTS`) with automatic SAF mod detection.

</details>

---

## Architecture

```mermaid
flowchart TB
    subgraph Platform["Platform Launchers"]
        WinRust["Windows Rust Launcher (goldsrc_launcher.exe · egui · Direct FFI)"]
        Desktop["Desktop Hosts (Win32 · macOS Cocoa · Linux X11)"]
        Android["Android (Kotlin Jetpack Compose + NDK arm64-v8a + SAF)"]
    end

    subgraph Runtime["Engine Runtime & Core (C++20)"]
        Engine["Engine Orchestrator & gsr_engine_ffi (gsr_runtime)"]
        Core["Job System · Layered VFS (Dir/PAK/WAD3/SAF) · CVar & Log"]
    end

    subgraph Subsystems["Game & Asset Subsystems"]
        World["World Simulation, CS 1.6 & HL1 Weapons (gsr_world)"]
        AI["Shared Smart Bots & NPC AI Core (gsr_ai)"]
        Physics["BSP Clip-Hull Collision & 100 Hz PlayerMove (gsr_physics)"]
        Formats["Parsers: BSP30 · WAD3 · MDL10 · SPR2 · TGA · WAV"]
        AudioUI["3D Audio · 2D HUD/Menu · UDP Net & Relay · C-ABI Compat"]
    end

    subgraph RHI["Thin Modern RHI (gsr_rhi)"]
        Vulkan["Vulkan 1.1+ (SPIR-V · volk)"]
        DX12["DirectX 12 (HLSL · DXGI 1.6)"]
        Metal["Apple Metal (MSL · CAMetalLayer)"]
        Null["Null Backend (Headless CI & Dedicated)"]
    end

    WinRust & Desktop & Android --> Engine
    Engine --> Core
    Engine --> World & AI & Physics & Formats & AudioUI
    Engine --> RHI
    RHI --> Vulkan & DX12 & Metal & Null
```

See the [**Documentation Hub (`docs/README.md`)**](docs/README.md), [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/ROADMAP.md](docs/ROADMAP.md), and [AGENTS.md](AGENTS.md) for the full technical design, subsystem specs, and release workflow.

## Repository Structure

| Path | Description |
| --- | --- |
| `engine/core/` | Multithreaded job system, logging (stdout + Android logcat), CVar/console, and layered Virtual File System (loose dirs, `.pak`, SAF) |
| `engine/rhi/` | Backend-agnostic RHI plus native **Vulkan**, **DirectX 12**, **Apple Metal**, and **Null** backends |
| `engine/formats/` | Clean C++20 binary loaders for GoldSrc formats (`BSP v30`, `WAD3`, `MDL v10`, `SPR v2`, `TGA`, `liblist.gam`) |
| `engine/physics/` | BSP v30 clip-hull collision (world + rotated submodel hulls) and 100 Hz GoldSrc `PlayerMove` |
| `engine/ai/` | Shared C++20 AI core (`gsr_ai`): BSP `NavGraph`, 10 Hz perception, spring aim, IAUS Utility AI, `SquadBlackboard`, and CS/DM adapters |
| `engine/world/` | Modular brush entities, triggers, HL1/CS 1.6 weapons, pickups, NPCs, bots, FX, `env_global`, and Save/Load |
| `engine/audio/` | Real-time 3D spatial WAV audio mixer (AAudio / WinMM / ALSA / Null) and `sentences.txt` playback |
| `engine/ui/` | Modular 2D orthographic GoldSrc HUD, VGUI2 menus, multiplayer dialogs, scoreboard, and console overlay |
| `engine/net/` | Authoritative UDP client/server multiplayer, delta snapshots, IMA-ADPCM voice, Friends, and `A2S_INFO` scanner |
| `engine/compat/` | Isolated C-ABI compatibility bridge for classic GoldSrc game shared libraries |
| `engine/runtime/` | Modular `Engine` orchestrator + `gsr_engine_ffi` C-ABI library wiring all subsystems |
| `shaders/` | GLSL 450 shaders compiled to SPIR-V for Vulkan (paired with DX12 HLSL and Metal MSL; see [`docs/specs/SHADERS_AND_RHI.md`](docs/specs/SHADERS_AND_RHI.md)) |
| `platform/desktop/` | Modular Windows (Win32), macOS (Cocoa/Metal), & Linux (X11) desktop hosts |
| `platform/windows/launcher/` | Standalone Rust `eframe`/`egui` Windows launcher (`goldsrc_launcher.exe`) using `gsr_engine_ffi` |
| `platform/android/` | Android Gradle + Kotlin Jetpack Compose + NDK project targeting `arm64-v8a` with Vulkan and SAF |
| `tools/` | Self-hostable `gsr_relay` UDP server, `export_testmap`, `check_ffi_abi.py` ABI gate, and `bump_version.py` |
| `docs/` | Central [Documentation Hub](docs/README.md), compatibility matrix, roadmap, subsystem specs, and release playbooks |
| `tests/` | Parallel CTest domain suites (`core_formats`, `world_physics`, `multiplayer_ui`, `ai_bots` + `gsr_test_game`) verified under Release & `ASan/UBSan` |

---

## Building

### Prerequisites
- **CMake 3.22+** and **Ninja** (or Visual Studio 2022 on Windows)
- **C++20 compiler** (MSVC 19.36+, Clang 16+, or GCC 12+)
- **glslangValidator / glslang** for SPIR-V shader compilation
- **Rust stable toolchain (`cargo`)** *(optional — for `platform/windows/launcher` on Windows)*
- **Vulkan SDK** *(optional — Vulkan headers + `volk` are fetched automatically via CMake)*
- **Android NDK r26+ & JDK 17** *(for `platform/android`)*

### Quick Start (Desktop)

```bash
# Verify C++/Rust FFI ABI & configure Release build
python3 tools/check_ffi_abi.py
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGSR_ENABLE_VULKAN=ON

# Build engine, FFI library, relay & unit tests
cmake --build build --parallel

# Run all 4 parallel CTest domain suites
ctest --test-dir build --output-on-failure --parallel

# Run desktop launcher (point to your Half-Life /valve/ folder via Main Menu or --base)
./build/goldsrc_reborn --base=/path/to/Half-Life/valve
```

### Android Build

Open `platform/android` in Android Studio (with NDK r26+ and CMake installed) or run:

```bash
cd platform/android
./gradlew assembleDebug
```

See [**`CONTRIBUTING.md`**](CONTRIBUTING.md) for `ASan/UBSan` sanitizer builds, Windows Rust Launcher builds, and PR guidelines, and [**`SECURITY.md`**](SECURITY.md) for vulnerability reporting.

---

## License

MIT License — see [LICENSE](LICENSE).
*(Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not included in this repository.)*

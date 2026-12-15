<div align="center">

# GoldSrc Reborn (`goldsrc-reborn`)

**A modern, clean-room C++20 GoldSrc-compatible engine for Half-Life 1, Counter-Strike 1.6 & classic mods — powered by native Vulkan, DirectX 12 & Apple Metal.**

[![Latest Release](https://img.shields.io/github/v/release/Orstkhoy/goldsrc-reborn?include_prereleases&style=for-the-badge&color=f59c1e&label=Release)](https://github.com/Orstkhoy/goldsrc-reborn/releases/latest)
[![CI Status](https://img.shields.io/github/actions/workflow/status/Orstkhoy/goldsrc-reborn/ci.yml?branch=main&style=for-the-badge&label=CI)](https://github.com/Orstkhoy/goldsrc-reborn/actions/workflows/ci.yml)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![Vulkan](https://img.shields.io/badge/Vulkan-1.1%2B-AC162C?style=for-the-badge&logo=vulkan&logoColor=white)](engine/rhi/src/vulkan/)
[![DirectX 12](https://img.shields.io/badge/DirectX-12-107C10?style=for-the-badge&logo=windows&logoColor=white)](engine/rhi/src/dx12/)
[![Metal](https://img.shields.io/badge/Apple-Metal-555555?style=for-the-badge&logo=apple&logoColor=white)](engine/rhi/src/metal/)
[![Platforms](https://img.shields.io/badge/Platforms-Windows%20%7C%20macOS%20%7C%20Linux%20%7C%20Android-2ea44f?style=for-the-badge)](https://github.com/Orstkhoy/goldsrc-reborn/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue?style=for-the-badge)](LICENSE)

[Playability Status](#current-playability-status-early-alpha) · [Downloads](#downloads) · [Latest Update (v0.10.2.2)](#latest-update--v01022-multiplayer-bot-navgraph-audio--launcher-hotfix) · [Features](#feature-highlights) · [Controls](#controls) · [Architecture](#architecture) · [Building](#building) · [Compatibility](docs/COMPATIBILITY.md) · [Changelog](CHANGELOG.md) · [Roadmap](docs/ROADMAP.md)

</div>

> **Goal:** Run classic GoldSrc games and mods (Half-Life 1, Counter-Strike 1.6, community mods) at locked **120+ FPS** across **Windows**, **macOS (Apple Silicon)**, **Linux**, and **Android** — powered by a clean, backend-agnostic C++20 RHI with native **Vulkan**, **DirectX 12**, and **Apple Metal** backends.

---

## Current Playability Status (Early Alpha)

> **Public Alpha Notice:** GoldSrc Reborn is in active early development. Many core engine systems work, **but it is not yet a complete replacement for playing through the full Half-Life 1 campaign.** Testers are welcome — press **`F10`** in-game or open the **Bug Report** tab in the Launcher to submit bugs with automatic map/coordinate diagnostics.

| Mode / Game | Status | Reality Check |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Early intro maps (`c0a0`–`c1a0e`) load and are actively being fixed, but scripted sequences, triggers, and later chapters are incomplete — you cannot play through the campaign yet. |
| **Half-Life 1 Deathmatch (`crossfire`, `rapidcore`, etc.)** | 🟢 **Mostly Playable** | Maps, vanilla Crowbar + 9mm Handgun spawn loadout, 5-bucket weapon HUD & Satchel Charges, Smart Bots with ALT-fire & HL1 weapon audio, Anti-Snowball Bounty Coalition, unbreakable glass (`matUnbreakableGlass`), rotating spawns, and `crossfire` nuke trigger work (`v0.10.0.1`). |
| **Counter-Strike 1.6 (Offline Bots / Surf)** | 🟢 **Mostly Playable (Alpha)** | Buy menu, C4/hostages, Smart Bots (`gsr_ai` economy, tactics, nav & `bot_debug`), 100 Hz surf physics, spectator mode, and authentic HUD (`cl_hitmarker 0`) work (`v0.10.0.1`). |
| **Multiplayer (LAN / Online / Friends)** | 🟡 **Partially Playable (Experimental)** | Create Server, Server Browser, Friends, and UDP networking are implemented, but still need broader playtesting and bugfixes. |
| **Half-Life: Hazard Course (`t0a0`)** | 🟡 **Partially Playable** | Movement, long-jump, ladders, and water work; some scripted prompts are still WIP. |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by the Launcher; BSP/WAD/MDL assets load, mod-specific DLL logic varies. |

See the full breakdown in [**`docs/COMPATIBILITY.md`**](docs/COMPATIBILITY.md) or check open issues on [**GitHub Issues**](https://github.com/Orstkhoy/goldsrc-reborn/issues).

---

## Downloads

Prebuilt binaries for every release are published automatically on [**GitHub Releases**](https://github.com/Orstkhoy/goldsrc-reborn/releases):

| Platform | Package | Quick Start |
| --- | --- | --- |
| **Android (`arm64-v8a`)** | `goldsrc-reborn-v0.10.2.2-android-arm64-v8a.apk` | Install on Android 8.0+ (Vulkan 1.1+) and pick your Half-Life `/valve/` folder via Storage Access Framework |
| **Windows x64** | `goldsrc-reborn-v0.10.2.2-windows-x64.zip` | Unzip and run `goldsrc_launcher.exe` (Rust + Direct FFI) or `goldsrc_reborn.exe` — switch **DirectX 12 / Vulkan** in **Graphics & Config** |
| **Linux x64** | `goldsrc-reborn-v0.10.2.2-linux-x64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` |
| **macOS (`arm64` Metal)** | `goldsrc-reborn-v0.10.2.2-macos-arm64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` (Metal default; switchable in Graphics Settings) |

*(Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not bundled. Bring your own `/valve/` folder.)*

---

## Latest Update — `v0.10.2.2` (Multiplayer, Bot NavGraph, Audio & Launcher Hotfix)
- **Windows Launcher Relaunch, HL1 Direct Launch & UI Contrast (`#36`):** Fixed Win32 window-class, Raw Input, timer, and cursor re-entry cleanup in `platform/desktop/main.cpp` so `goldsrc_launcher.exe` can launch, exit, and relaunch games cleanly without exit code `1`; fixed `--game=valve` dropping Half-Life into the old in-engine launcher UI instead of Half-Life's title screen; improved inactive tab text contrast in `goldsrc_launcher.exe`.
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
| **`v0.10.0`** | **Next-Gen Smart Bots Overhaul:** Shared C++20 AI Core (`gsr_ai`, BSP `NavGraph`, 3-point LOS/FOV/hearing, spring aim, IAUS Utility AI, `SquadBlackboard`), CS 1.6 economy & fire-discipline adapter, HL1 DM pickup routing + **Anti-Snowball Bounty Coalition**, and live `bot_debug 1`/`2` overlay ([`docs/BOT_AI_DESIGN.md`](docs/BOT_AI_DESIGN.md)) |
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

See **[CHANGELOG.md](CHANGELOG.md)** for the full version history from `v0.8.10` onward.

</details>

## Feature Highlights

| Subsystem | Capabilities |
| --- | --- |
| **Multi-API RHI Renderer** | Native **Vulkan 1.1+**, **DirectX 12**, and **Apple Metal** backends switchable in-game (`r_backend`); BSP v30 geometry, overbright lightmaps, animated lightstyles, 6-sided TGA skyboxes, PVS + frustum culling, GPU mipmaps, `DEVICE_LOCAL` VRAM & unified-memory fast paths, live resolution & fullscreen switching, `cl_showfps`, `net_graph 0..3`, and `r_speeds 1` |
| **Models & Animation** | Native MDL v10 loader with RLE bone animation, SLERP interpolation, external `*t.mdl` texture models, and `*01.mdl`–`*08.mdl` sequence groups for first-person viewmodels (`v_*.mdl`), 3D world pickups (`w_*.mdl`), player models, and NPCs |
| **World & Physics** | GoldSrc `pm_shared`-style player movement (18u step-up, crouch Hull 3, water, ladders, Long Jump, tram base-velocity inheritance), exact BSP world & submodel clip hulls, `func_tracktrain` with HLSDK `wheels` lookahead, `func_train`, `func_plat`, `func_door`/`func_door_rotating`, `momentary_*`, `func_pushable`, `func_conveyor`, triggers, and `GSR_SAVE_V1` Save/Load |
| **Arsenal & Combat** | Full 11-weapon HL1 arsenal (Crowbar, 9mm, .357, SPAS-12, MP5, Hand Grenade, Satchel Charge, Crossbow, RPG, Tau Cannon/Gauss, Gluon Gun/Egon) with authentic 5-bucket HUD & alt-fire, CS 1.6 28-weapon arsenal + Tactical Shield, and toggleable HEV flashlight cone |
| **Smart Bots (`gsr_ai`)** | Zero-allocation C++20 AI core with spatial-hashed BSP `NavGraph` (danger heatmaps, CSR A*), 3-point LOS/FOV/hearing, spring-damper aim, IAUS Utility AI, CS 1.6 economy & fire discipline, HL1 DM pickup routing + Anti-Snowball Bounty Coalition, bot ALT-fire, and live `bot_debug 1`/`2` overlays |
| **Audio & UI** | 3D spatial WAV audio mixer (AAudio / WinMM / ALSA / Null), `sentences.txt` voice queue, authentic VGUI2 & GoldSrc UI loader (`BackgroundLayout.txt` TGA backgrounds, `GameMenu.res`, `ClientScheme.res`, `sprites/hud.txt` + `640hud*.spr` additive HUD digits, CS 1.6 Radar, Buy Menu `B`, Team Select `M`, CT/T Scoreboard `TAB`, and beveled Console `~`) |
| **Multiplayer & Compat** | Authoritative UDP client/server with delta snapshots, reliable chat, `A2S_INFO` LAN discovery, and an isolated C-ABI compatibility bridge (`engine/compat`) for classic GoldSrc `dlls`/`cl_dlls` |

---

## Controls

<details>
<summary><strong>Desktop (Windows & Linux) & Console Commands</strong></summary>

| Input | Action |
| --- | --- |
| `W` `A` `S` `D` + Mouse | Move & locked-cursor FPS look |
| `Space` / `Ctrl` / `Shift` | Jump (Long Jump when crouching + moving with module) / Crouch / Sprint |
| `LMB` / `RMB` / `R` | Primary Fire / Alt-Fire / Reload |
| `1`–`5` / Mouse Wheel | Select / Cycle Weapons (authentic 5-bucket slots in HL1) |
| `E` | Use (buttons, cranks, chargers, friendly NPCs) |
| `F` | Toggle HEV Flashlight |
| `F6` / `F9` | Quick Save / Quick Load |
| `B` / `M` / `Q` / `G` | CS 1.6 Buy Menu (`1`–`8`, `0` back) / Team Select / Quick-Switch (`lastinv`) / Drop Weapon |
| `K` | Push-To-Talk Multiplayer Voice Chat (`+voicerecord`) |
| `F11` / `Alt+Enter` | Toggle Borderless Fullscreen (Windows & Linux) |
| `TAB` / `ESC` / `~` / `F10` | Scoreboard (CT/T split in CS 1.6) / Main Menu / Developer Console / Bug Report Capture |

**Useful Console Commands:** `map <name>`, `maps`, `r_backend auto|dx12|vulkan|metal`, `r_width <px>`, `r_height <px>`, `r_fullscreen 0|1`, `cl_showfps 0|1`, `net_graph 0..3`, `r_speeds 0|1`, `bot_quota <n>`, `bot_difficulty 0..3`, `bot_add`, `bot_kick`, `bot_freeze 0|1`, `bot_stop 0|1`, `bot_debug 0..2`, `sv_restart 1`, `sv_alltalk 0|1`, `voice_scale <f>`, `sv_cheats 0|1`, `noclip`, `god`, `impulse 101`, `gl_vsync 0|1`, `fps_max <n>`, `fov <deg>`, `save <slot>`, `load <slot>`, `connect <ip:port>`

</details>

<details>
<summary><strong>Android Touch Controls</strong></summary>

- Left visual thumbstick for movement, right-side swipe (and drag-to-aim directly on `FIRE`) for camera look.
- Dedicated `FIRE`, `ALT`, `JMP`, `CRCH`, `USE`, `RLD`, `MIC` (Push-to-Talk), `FLSH`, `WEP`, and `MENU` buttons, plus auto-toggled CS 1.6 controls (`BUY` + `1`–`8`, `TEAM`, `DROP`, `Q`, `BOTS`) with automatic SAF mod detection.

</details>

---

## Architecture

```mermaid
flowchart TB
    subgraph Platform["Platform Launchers"]
        Desktop["Desktop (Windows Win32 · macOS Cocoa · Linux X11)"]
        Android["Android (Kotlin + NDK arm64-v8a + SAF)"]
    end

    subgraph Runtime["Engine Runtime & Core (C++20)"]
        Engine["Engine Orchestrator (gsr_runtime)"]
        Core["Job System · Async VFS (Dir/WAD3/PAK/SAF) · CVar & Log"]
    end

    subgraph Subsystems["Game & Asset Subsystems"]
        World["World Simulation & Weapons (gsr_world)"]
        AI["Shared Smart Bots & NPC AI Core (gsr_ai)"]
        Physics["BSP Clip-Hull Collision & PlayerMove (gsr_physics)"]
        Formats["Parsers: BSP30 · WAD3 · MDL10 · SPR2 · TGA · WAV"]
        AudioUI["3D Audio · 2D HUD/Menu · UDP Net · C-ABI Compat"]
    end

    subgraph RHI["Thin Modern RHI (gsr_rhi)"]
        Vulkan["Vulkan 1.1+ (SPIR-V · volk)"]
        DX12["DirectX 12 (HLSL · DXGI 1.6)"]
        Metal["Apple Metal (MSL · CAMetalLayer)"]
        Null["Null Backend (Headless CI & Dedicated)"]
    end

    Platform --> Engine
    Engine --> Core
    Engine --> World & AI & Physics & Formats & AudioUI
    Engine --> RHI
    RHI --> Vulkan & DX12 & Metal & Null
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/ROADMAP.md](docs/ROADMAP.md), and [AGENTS.md](AGENTS.md) for the full technical design, release-by-release roadmap, and contributor guide.

## Repository Structure

| Path | Description |
| --- | --- |
| `engine/core/` | Multithreaded job system, logging (stdout + Android logcat), CVar/console, and Virtual File System (VFS) |
| `engine/rhi/` | Backend-agnostic RHI plus native **Vulkan**, **DirectX 12**, **Apple Metal**, and **Null** backends |
| `engine/formats/` | Clean C++20 binary loaders for GoldSrc formats (`BSP v30`, `WAD3`, `MDL v10`, `SPR v2`, `TGA`, `WAV`) |
| `engine/physics/` | BSP v30 clip-hull collision (world + rotated submodel hulls) and GoldSrc player movement |
| `engine/ai/` | Shared C++20 AI core (`gsr_ai`): BSP `NavGraph`, perception, spring aim, IAUS Utility AI, `SquadBlackboard`, and CS/DM adapters |
| `engine/world/` | Interactive brush entities, triggers, weapons, pickups, NPCs, bots, FX, `env_global`, and Save/Load |
| `engine/audio/` | 3D spatial WAV audio mixer (AAudio / WinMM / ALSA / Null) and `sentences.txt` playback |
| `engine/ui/` | 2D orthographic GoldSrc HUD, main menu, scoreboard, and console overlay |
| `engine/net/` | Authoritative UDP client/server multiplayer, delta snapshots, and `A2S_INFO` LAN scanner |
| `engine/compat/` | Isolated C-ABI compatibility bridge for classic GoldSrc game DLLs/SOs |
| `engine/runtime/` | High-level `Engine` orchestrator wiring core, VFS, world, physics, audio, UI, net, and RHI |
| `shaders/` | GLSL shaders compiled to SPIR-V for Vulkan (world, translucent/additive, skybox, sprites, HUD) |
| `platform/desktop/` | Windows (Win32), macOS (Cocoa/Metal), & Linux (X11) launchers |
| `platform/android/` | Android Gradle + Kotlin + NDK project targeting `arm64-v8a` with Vulkan and SAF |
| `tests/` | Automated CTest suite (Debug + ASan/UBSan) covering VFS, formats, physics, world, NPCs, Save/Load, net, and RHI |

---

## Building

### Prerequisites
- **CMake 3.22+** and **Ninja** (or Visual Studio 2022 on Windows)
- **C++20 compiler** (MSVC 19.36+, Clang 16+, or GCC 12+)
- **glslangValidator / glslang** for SPIR-V shader compilation
- **Vulkan SDK** *(optional — Vulkan headers + `volk` are fetched automatically via CMake)*
- **Android NDK r26+** *(for `platform/android`)*

### Quick Start (Desktop)

```bash
# Configure
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGSR_ENABLE_VULKAN=ON

# Build
cmake --build build --parallel

# Run unit tests
ctest --test-dir build --output-on-failure

# Run desktop launcher (point to your Half-Life /valve/ folder via Main Menu or --base)
./build/goldsrc_reborn --base=/path/to/Half-Life/valve
```

### Android Build

Open `platform/android` in Android Studio (with NDK r26+ and CMake installed) or run:

```bash
cd platform/android
./gradlew assembleDebug
```

---

## License

MIT License — see [LICENSE](LICENSE).
*(Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not included in this repository.)*

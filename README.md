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

[Playability Status](#current-playability-status-early-alpha) · [Downloads](#downloads) · [Latest Update (v0.11.3)](#latest-update--v0113-android-mobile-tbdr-vulkan-ray-tracing-desktop-enginevfsmp3-parity--comfortable-11151b-touch-ui) · [Features](#feature-highlights) · [Controls](#controls) · [Architecture](#architecture) · [Building](#building) · [Docs](docs/README.md) · [Compatibility](docs/COMPATIBILITY.md) · [Changelog](CHANGELOG.md) · [Roadmap](docs/ROADMAP.md)

</div>

> **Goal:** Run classic GoldSrc games and mods (Half-Life 1, Counter-Strike 1.6, community mods) at locked **120+ FPS** across **Windows**, **macOS (Apple Silicon)**, **Linux**, and **Android** — powered by a clean, backend-agnostic C++20 RHI with native **Vulkan**, **DirectX 12**, and **Apple Metal** backends.

---

## Current Playability Status (Early Alpha)

> **Public Alpha Notice:** GoldSrc Reborn is in active early development. Many core engine systems work, **but it is not yet a complete replacement for playing through the full Half-Life 1 campaign.** Testers are welcome — press **`F10`** in-game or open the **Bug Report** tab in the Launcher to submit bugs with automatic map/coordinate diagnostics.

| Mode / Game | Status | Reality Check |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable (Planned for `v0.12.0`)** | Early intro maps (`c0a0`–`c1a0e`) start authentically empty-handed (`#39`) with controllable trams/turrets, optional Hardware RT lighting, and rich `sentences.txt` VOX audio, while full monster schedules, `.nod` graphs, bosses, and multi-map `.sav` progression target **`v0.12.0`** (`v0.11.3`). |
| **Half-Life 1 Deathmatch (`crossfire`, `subtransit`, `rapidcore`, etc.)** | 🟢 **Mostly Playable** | Retail `pak0.pak` & loose `/valve/` installs, optional **Hardware Ray Tracing + DLSS-RR / FSR + `.zip` HD Texture Packs**, controllable `func_tracktrain` trams & `func_tank*` turrets/mortars, dynamic `dlight_t` & 64-lightstyles, `room_type` DSP reverb & MP3/CD music, 7-hitgroup Studio OBB hitboxes, `hud_fastswitch 0/1`, bot scavenging, **Rust AI Debug Studio** (`F4`) + Live PiP Bot Camera, and `crossfire` nuke work (`v0.11.3`). |
| **Counter-Strike 1.6 (Offline Bots / Surf)** | 🟢 **Mostly Playable (Alpha)** | Optional **Hardware Ray Tracing + DLSS / FSR + `.zip` HD Texture Packs**, `FireBullets3` wallbangs, 2D `KickBack` recoil, `3.0x` knife backstabs, Team → Class selector, `Z`/`X`/`C` Radio menus + bot responses, MOTD briefings, modern 6-tab Options (including Controls & Ray Tracing) (including Ray Tracing), `cl_crosshair_*`, `cl_righthand 0`, Nightvision (`N`), Smart Bots, and 100 Hz surf physics work (`v0.11.3`). |
| **Multiplayer (LAN / Online / Friends)** | 🟡 **Partially Playable (Experimental)** | Create Server, Server Browser, Friends, `GSR-` invite codes, UDP networking, and server bot snapshot replication are implemented, but still need broader playtesting and bugfixes (`v0.11.3`). |
| **Half-Life: Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), obstacle progress wall lights (`#45`), spinning bridge wheel (`#46`), breakable pushable crates (`#47`), firing range targets & gates (`#48`), elevator `trigger_changelevel` (`#49`), `env_sound` room reverb, and rich VOX hologram sentences work (`v0.11.3`). |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Full GoldSrc VFS search chain (`_downloads`/`_addon`/`_hd`/mod/`fallback_dir`) + native `.zip` HD texture packs, BSP/WAD/MDL/SPR/PAK/ADPCM/MP3 assets load; native mod DLL logic varies (`v0.11.3`). |

See the full breakdown in [**`docs/COMPATIBILITY.md`**](docs/COMPATIBILITY.md) or check open issues on [**GitHub Issues**](https://github.com/Orstkhoy/goldsrc-reborn/issues).

---

## Downloads

Prebuilt binaries for every release are published automatically on [**GitHub Releases**](https://github.com/Orstkhoy/goldsrc-reborn/releases):

| Platform | Package | Quick Start |
| --- | --- | --- |
| **Android (`arm64-v8a`)** | `goldsrc-reborn-v0.11.3-android-arm64-v8a.apk` | Install on Android 8.0+ (Vulkan) and pick your Half-Life `/valve/` folder via Storage Access Framework |
| **Windows x64** | `goldsrc-reborn-v0.11.3-windows-x64.zip` | Unzip and run `goldsrc_launcher.exe` (Rust + Direct FFI) or `goldsrc_reborn.exe` — switch **DirectX 12 / Vulkan**, **Ray Tracing**, and **DLSS / FSR** in **Graphics & Config** |
| **Linux x64** | `goldsrc-reborn-v0.11.3-linux-x64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` |
| **macOS (`arm64` Metal)** | `goldsrc-reborn-v0.11.3-macos-arm64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` (Metal default; switchable in Graphics Settings) |

*(Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not bundled. Bring your own `/valve/` folder.)*

---

## Latest Update — `v0.11.3` (Android Mobile TBDR Vulkan Ray Tracing, Desktop Engine/VFS/MP3 Parity & Comfortable `#11151B` Touch UI)
- **End-to-End Mobile TBDR & Linux Vulkan Ray Tracing (`#101`):** Populated G-buffer & guide targets via two Table-50-compliant `<= 4`-attachment RenderPasses (`4x RGBA16F` + `rt_gbuffer_finalize`), composited pre-rotated sRGB `hudless_color` inside the swapchain RenderPass *before* crisp native-res 3D viewmodels & 2D HUD, hardened Adreno/Mali `pow` NaNs & `R32_SFLOAT` point/linear samplers, and added built-in spatial RT scaling (`Native` / `Quality` / `Balanced` / `Performance`) + `O(1)` 8-tap HDR bloom.
- **Android Hardware MP3, SAF `.pak` / `.zip` HD Packs & Config Persistence (`#101`):** Added NDK `AMediaExtractor`/`AMediaCodec` `.mp3` decoding (`mediandk`), SAF streaming & VFS mounting for `pak0.pak` (`gsrpak://` O(1) BSP loading) and `.zip`/`.pk3` HD texture packs, CS 1.6 `hostage_entity` preloading, `16 MB` asset limits, and `gsr_engine.cfg` / per-mod `gsr_config.cfg` persistence.
- **Comfortable `#11151B` Dark-Glass UI, Direct VGUI2 Touch & Gyro Aiming (`#101`):** Aligned Compose 1:1 with Desktop `#11151B` dark-glass theme + `shortEdges` cutout fullscreen, routed touch taps/drags/two-finger wheel directly into the in-engine 6-tab VGUI2 Options and CS 1.6 VGUI2 Buy/Team/Class/Radio menus, cleared all 4 corners for the `v0.11.1` 1:1 HL1/CS HUD, pinned multi-touch `PointerId`s, added `dp` thumbstick auto-sprint + 1–5 weapon strip + hardware `Sensor.TYPE_GYROSCOPE` aiming, and exposed full RT/Graphics/HUD/Audio/Save settings.
> **Up Next:** **`v0.11.4 — Multiplayer Overhaul & Friends System Removal`**, followed by **`v0.12.0 — Playable Half-Life 1 Campaign`** (`c0a0`–`c5a1`)! See [**`docs/ROADMAP.md`**](docs/ROADMAP.md).

<details>
<summary><strong>Previous Releases (v0.9.0 – v0.11.2)</strong> — click to expand</summary>

| Version | Highlights |
| :--- | :--- |
| **`v0.11.2`** | CS 1.6 blood splatter decals, `TraceBleed` projection, bullet tagging slowdown & kevlar/headshot hit audio (`#96`), round-end `PlayerMove` respawn reset (`#92`), strict T/CT team spawns (`#89`), Condition-Zero bot difficulty curves (`#94`), fear/`PlayerMove` hostage AI (`#95`), mouse-driven CS 1.6 VGUI2 Buy Menu (`#93`), and HL1 `c0a0d`/`c0a0e`/`c1a0d` tram & HEV pedestal fixes (`#37`, `#38`, `#65`, `#78`) |
| **`v0.11.1`** | Exact 1:1 Original HL1 & CS 1.6 Player HUD (sRGB `SPR_ADDITIVE`, `640x480` quantized `hud_scale`, transient 28-weapon `640hud` buckets with green/amber inline ammo bars, flashlight & pickup history), `1024x512` proportional font + Vulkan/DX12/Metal 2D scissor clipping, and modern 6-tab dark-glass Options (`#90`) |
| **`v0.11.0.1`** | 1:1 Bot `physics::PlayerMove` migration (`#77`), in-game VGUI2 Graphics API switcher (`#79`), original Half-Life `crosshairs.spr` reticles & `640hud1..7.spr` weapon bar + pre-suit HEV gate (`#80`, `#81`, `#62`), vanilla HL1 Always-Run & `cl_hl1_shift_mode` / `sv_allow_sprint` (`#82`), `func_pushable` `+use` pulling (`#63`), and `t0a0d` elevator button fix (`#64`) |
| **`v0.11.0`** | **Hardware Ray Tracing (`r_rt_mode 0/1/2`)** across DirectX 12 (DXR 1.1), Vulkan 1.2+ (`RayQuery`), and Apple Metal; physical BSP relighting, shadowed GI, GGX/glass Fresnel reflections, volumetrics, built-in **SVGF**, runtime **NVIDIA DLSS-RR/SR/G + Reflex** & **AMD FSR 4.1.2 / 2.4 SDK** adapters, and native `.zip` HD texture packs (`#83`) |
| **`v0.10.5`** | Smart Bot AI, Posed StudioMDL OBB Hitboxes, Live PiP Bot Camera (`bot_pip 0/1/2`), 1st-person self-culling + local player 3D model, Bot Puppeteer (`bot_tp`/`bot_cmd` + Rust AI Studio), shot-time 3D raycast ballistics + wallbangs, bot physics/water/hazards/platforms, CS 1.6 tactical fixes, HL1 DM projectiles/beams/chargers/`crossfire` siren, and Net Bot Snapshot replication (`#72`–`#75`) |
| **`v0.10.4`** | GoldSrc Engine Parity Overhaul (`#61`, `#66`–`#70`): GoldSrc VFS chain + flagged CVars/keybinds, StudioMDL OBB hitboxes + BSP30 64-lightstyles/`R_LightPoint`, 23-file modular split, CS 1.6 `FireBullets3` + controllable vehicles/turrets, 16 GPU dynamic lights + decals/fog, `room_type` DSP reverb + MP3 audio, and VGUI2 Options/MOTD/Class/Radio menus |
| **`v0.10.3`** | Authentic HL1 DM bot scavenging & Dynamic Confidence (`#50`), Two-Layer MDL skeletal blending & `STUDIO_MERGE` hand weapons, native Rust `eframe`/`egui` AI Debug Studio (`F4`), and Hazard Course fixes (`#39`, `#44`–`#49`) |
| **`v0.10.2.3`** | Full-engine architecture hardening across Core/Formats/Physics/Audio/UI, 5-stage RHI/shader pass parity, Smart Bot perception & customization (`#42`), netcode/runtime stability, and Windows/Desktop/Android host fixes |
| **`v0.10.2.2`** | Windows launcher in-process relaunch & `--game=valve` direct launch (`#36`), ceiling-aware indoor & walkable-glass `NavGraph` (`#40`), and tracked Tau Cannon / Gluon Gun loop teardown (`#41`) |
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

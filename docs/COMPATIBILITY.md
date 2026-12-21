# GoldSrc Reborn — Compatibility & Playability Matrix

Current honest playability status for **Half-Life 1**, **Counter-Strike 1.6**, and classic GoldSrc mods on **`v0.11.0.1` (Early Alpha)**.
Found something broken? Press **`F10`** in-game or use the Launcher's **Bug Report** tab to submit a pre-filled report!

## Overall Playability Summary

| Mode / Game | Status | Verified Baseline & Notes |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Intro maps (`c0a0`–`c1a0e`) start authentically empty-handed (`#39`) with optional Hardware RT lighting and are actively being repaired (tracking [`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37), [`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38) for `v0.12.0`), but full campaign progression is not playable yet (`v0.11.0.1`). |
| **Half-Life 1 Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Retail `pak0.pak` & loose `/valve/` installs, optional **Hardware Ray Tracing (`r_rt_mode 1/2`) + DLSS-RR / FSR + `.zip` HD Texture Packs**, authentic Crowbar + 9mm spawn for players & bots (`#50`), physical projectiles/beams, wall chargers, **AI Debug Studio (`F4`)** + Live PiP Bot Camera, 5-bucket weapon HUD & Satchel Charges, Anti-Snowball Bounty Coalition, `TAB` scoreboard, `hud.txt` kill log icons, and `crossfire` nuke work (`v0.11.0.1`). |
| **Counter-Strike 1.6 (Bots / Surf / Local)** | 🟢 **Mostly Playable (Alpha)** | Optional **Hardware Ray Tracing + DLSS / FSR + `.zip` HD Texture Packs**, buy menu, C4/hostages, `FireBullets3` wallbangs, Smart Bots (`gsr_ai` economy, utility lineups, posed OBB hitboxes, **AI Debug Studio `F4`** & Live PiP Bot Camera), live bot-kill scoreboard & authentic `d_*` kill log icons, 100 Hz surf physics, spectator mode, and authentic HUD (`cl_hitmarker 0`) work (`v0.11.0.1`). |
| **Multiplayer (LAN / UDP / `gsr_relay`)** | 🟡 **Partially Playable (Experimental)** | Create Server, 5-tab Server Browser, Friends, `GSR-` invite codes, server bot snapshot replication, and IMA-ADPCM voice chat work; undergoing continuous netcode & prediction hardening (`v0.11.0.1`). |
| **Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), `+0`/`+a` obstacle progress wall lights (`#45`), spinning bridge wheel (`#46`), breakable & `+use`-pullable `func_pushable` crates (`#47`, `#63`), pre-suit HEV HUD gate (`#62`), `t0a0d` elevator button (`#64`), firing range targets & gates (`#48`), elevator transitions (`#49`), long-jump, ladders, water, and hologram voice queue work (`v0.11.0.1`). |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by Windows/Desktop/Android Launchers; layered GoldSrc VFS + native `.zip` HD texture packs, BSP/WAD/MDL/PAK assets, and data-driven `v_*.mdl` weapons load; custom native mod DLL logic varies (`v0.11.0.1`). |

## Platforms, Launchers & Renderers

| Platform | Launcher / Host | Default Backend | Optional Backend | Status |
| --- | --- | --- | --- | --- |
| **Windows x64** | `goldsrc_launcher.exe` (Rust `egui` + `gsr_engine_ffi.dll`) & `goldsrc_reborn.exe` (Win32) | DirectX 12 (DXR 1.1 RT + DLSS/FSR) | Vulkan 1.2+ (RayQuery) | Supported (CI + Release) |
| **macOS (`arm64`)** | `goldsrc_reborn` (Cocoa + Built-in 4-Tab Launcher) | Apple Metal (Metal RT) | Vulkan (MoltenVK) | Supported (CI + Release) |
| **Linux x64** | `goldsrc_reborn` (X11 + Built-in 4-Tab Launcher) | Vulkan 1.2+ (RayQuery) | Headless Null (`--headless`) | Supported (CI + Release + `ASan/UBSan`) |
| **Android (`arm64-v8a`)** | Jetpack Compose Material 3 Launcher + NDK `SurfaceView` + SAF | Vulkan (`minSdk 26`) | — | Supported (CI + APK Release) |

## Half-Life 1 (`valve`) Detailed Breakdown

| Area / Chapter | Status | Notes (`v0.11.0.1`) |
| --- | --- | --- |
| **Black Mesa Inbound (`c0a0`–`c0a0e`)** | 🟡 **WIP / Partial** | Empty-handed spawn fixed (`#39`), tram `wheels` orientation and blast doors work; remaining fixes tracked for `c0a0d` tram carry ([`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37)) and `c0a0e` Barney/tram door ([`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38)). |
| **Anomalous Materials (`c1a0`–`c1a0e`)** | 🟡 **WIP / Partial** | HEV suit pedestal, Barney `multisource` suit gate, 4 scientist heads, solid NPC hulls/walking, eye scanners, elevator, button, and crystal cart actively being tested (`v0.11.0.1`). |
| **Later Campaign Chapters (`c1a1`–`c5a1`)** | 🔴 **Not Playable** | Scheduled for **`v0.12.0 — Playable Half-Life 1 Campaign`** (end-to-end scripted sequences, transitions, HECU Marines, and Xen monsters). |
| **Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), `+0`/`+a` obstacle wall lights (`#45`), spinning bridge wheel (`#46`), breakable crates with debris (`#47`), firing range targets & exit gates (`#48`), elevator changelevel (`#49`), Long Jump, ladders, water, and hologram voice queue work (`v0.11.0.1`). |
| **Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Authentic Crowbar + 9mm spawn for player & bots (`#50`), optional Hardware RT + DLSS/FSR + `.zip` HD packs, physical projectiles/beams, wall chargers, AI Debug Studio (`F4`) + Live PiP Bot Camera, 5-bucket HUD + Satchel Charges, Bounty Coalition, `TAB` scoreboard, `d_*` kill feed, and `crossfire` nuke (`v0.11.0.1`). |

## Counter-Strike 1.6 (`cstrike`) Detailed Breakdown

| Mode / Feature | Status | Notes (`v0.11.0.1`) |
| --- | --- | --- |
| **Bomb Defusal (`de_dust2`, `de_inferno`, etc.)** | 🟢 **Mostly Playable** | Optional Hardware RT + DLSS/FSR + `.zip` HD packs, buy menu, C4 plant/defuse, round economy, Smart Bots (`gsr_ai` NavGraph, utility pop-flash/smoke/HE, posed OBB hitboxes, **AI Debug Studio `F4`** & Live PiP Bot Camera) (`v0.11.0.1`). |
| **Hostage Rescue (`cs_office`, `cs_assault`, etc.)** | 🟢 **Mostly Playable** | Hostage follow & rescue zones, killable `cs_italy` chickens, and authentic HUD without crosshair hitmarker (`cl_hitmarker 0`) (`v0.11.0.1`). |
| **Surf / KZ (`surf_ski_2`, etc.)** | 🟢 **Mostly Playable** | 100 Hz fixed-step air-accel (`sv_accelerate 5.0`), `sv_stepsize`, surf boosters, and swept `trigger_teleport` (`v0.11.0.1`). |
| **Spectator Mode** | 🟢 **Playable** | First-Person, wall-clamped Third-Person Chase Cam, Free Look, and camera-accurate BSP PVS (`v0.11.0.1`). |
| **Multiplayer (Create Server / Browser / Friends)** | 🟡 **Partially Playable** | Classic VGUI2 dialogs, Windows Rust & Built-in Launcher Friends/Browser tabs, LAN + `gsr_relay` master & invite codes, CS team spawns & server bot snapshot sync (`v0.11.0.1`). |

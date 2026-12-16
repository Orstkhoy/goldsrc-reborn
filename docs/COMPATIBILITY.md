# GoldSrc Reborn — Compatibility & Playability Matrix

Current honest playability status for **Half-Life 1**, **Counter-Strike 1.6**, and classic GoldSrc mods on **`v0.10.3` (Early Alpha)**.
Found something broken? Press **`F10`** in-game or use the Launcher's **Bug Report** tab to submit a pre-filled report!

## Overall Playability Summary

| Mode / Game | Status | Verified Baseline & Notes |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Intro maps (`c0a0`–`c1a0e`) now start authentically empty-handed (`#39` fixed) and are actively being repaired (tracking [`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37), [`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38) for `v0.11.0`), but full campaign progression is not playable yet (`v0.10.3`). |
| **Half-Life 1 Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Retail `pak0.pak` & loose `/valve/` installs, authentic Crowbar + 9mm spawn for players & bots (`#50`), ground weapon/ammo/health scavenging, Dynamic Confidence (`0–100%`), vent crouching, **AI Debug Studio (`F4`)**, 5-bucket weapon HUD & Satchel Charges, Anti-Snowball Bounty Coalition, `TAB` scoreboard, `hud.txt` kill log icons, and `crossfire` nuke work (`v0.10.3`). |
| **Counter-Strike 1.6 (Bots / Surf / Local)** | 🟢 **Mostly Playable (Alpha)** | Buy menu, C4/hostages, Smart Bots (`gsr_ai` economy, utility lineups, Dynamic Confidence, vent crouching, death memory, `Trade` peeks & **AI Debug Studio `F4`**), live bot-kill scoreboard & authentic `d_*` kill log icons, 100 Hz surf physics, spectator mode, and authentic HUD (`cl_hitmarker 0`) work (`v0.10.3`). |
| **Multiplayer (LAN / UDP / `gsr_relay`)** | 🟡 **Partially Playable (Experimental)** | Create Server, 5-tab Server Browser, Friends, `GSR-` invite codes, and IMA-ADPCM voice chat work; undergoing continuous netcode & prediction hardening (`v0.10.3`). |
| **Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), `+0`/`+a` obstacle progress wall lights (`#45`), spinning bridge wheel (`#46`), breakable pushable crates with wood debris (`#47`), firing range targets & gates (`#48`), elevator transitions (`#49`), long-jump, ladders, water, and hologram voice queue work (`v0.10.3`). |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by Windows/Desktop/Android Launchers; layered BSP/WAD/MDL/PAK assets and data-driven `v_*.mdl` weapons load; custom native mod DLL logic varies (`v0.10.3`). |

## Platforms, Launchers & Renderers

| Platform | Launcher / Host | Default Backend | Optional Backend | Status |
| --- | --- | --- | --- | --- |
| **Windows x64** | `goldsrc_launcher.exe` (Rust `egui` + `gsr_engine_ffi.dll`) & `goldsrc_reborn.exe` (Win32) | DirectX 12 | Vulkan 1.1+ | Supported (CI + Release) |
| **macOS (`arm64`)** | `goldsrc_reborn` (Cocoa + Built-in 4-Tab Launcher) | Apple Metal | Vulkan (MoltenVK) | Supported (CI + Release) |
| **Linux x64** | `goldsrc_reborn` (X11 + Built-in 4-Tab Launcher) | Vulkan 1.1+ | Headless Null (`--headless`) | Supported (CI + Release + `ASan/UBSan`) |
| **Android (`arm64-v8a`)** | Jetpack Compose Material 3 Launcher + NDK `SurfaceView` + SAF | Vulkan (`minSdk 26`) | — | Supported (CI + APK Release) |

## Half-Life 1 (`valve`) Detailed Breakdown

| Area / Chapter | Status | Notes (`v0.10.3`) |
| --- | --- | --- |
| **Black Mesa Inbound (`c0a0`–`c0a0e`)** | 🟡 **WIP / Partial** | Empty-handed spawn fixed (`#39`), tram `wheels` orientation and blast doors work; remaining fixes tracked for `c0a0d` tram carry ([`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37)) and `c0a0e` Barney/tram door ([`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38)). |
| **Anomalous Materials (`c1a0`–`c1a0e`)** | 🟡 **WIP / Partial** | HEV suit pedestal, Barney `multisource` suit gate, 4 scientist heads, solid NPC hulls/walking, eye scanners, elevator, button, and crystal cart actively being tested (`v0.10.3`). |
| **Later Campaign Chapters (`c1a1`–`c5a1`)** | 🔴 **Not Playable** | Scheduled for **`v0.11.0 — Playable Half-Life 1 Campaign`** (end-to-end scripted sequences, transitions, HECU Marines, and Xen monsters). |
| **Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), `+0`/`+a` obstacle wall lights (`#45`), spinning bridge wheel (`#46`), breakable crates with debris (`#47`), firing range targets & exit gates (`#48`), elevator changelevel (`#49`), Long Jump, ladders, water, and hologram voice queue work (`v0.10.3`). |
| **Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Authentic Crowbar + 9mm spawn for player & bots (`#50`), ground weapon/ammo scavenging, Dynamic Confidence, vent crouching, AI Debug Studio (`F4`), 5-bucket HUD + Satchel Charges, Bounty Coalition, `TAB` scoreboard, `d_*` kill feed, and `crossfire` nuke (`v0.10.3`). |

## Counter-Strike 1.6 (`cstrike`) Detailed Breakdown

| Mode / Feature | Status | Notes (`v0.10.3`) |
| --- | --- | --- |
| **Bomb Defusal (`de_dust2`, `de_inferno`, etc.)** | 🟢 **Mostly Playable** | Buy menu, C4 plant/defuse, round economy, Smart Bots (`gsr_ai` NavGraph, utility pop-flash/smoke/HE, Dynamic Confidence, vent crouching, death memory, `Trade` peeks & **AI Debug Studio `F4`**) (`v0.10.3`). |
| **Hostage Rescue (`cs_office`, `cs_assault`, etc.)** | 🟢 **Mostly Playable** | Hostage follow & rescue zones, killable `cs_italy` chickens, and authentic HUD without crosshair hitmarker (`cl_hitmarker 0`) (`v0.10.3`). |
| **Surf / KZ (`surf_ski_2`, etc.)** | 🟢 **Mostly Playable** | 100 Hz fixed-step air-accel (`sv_accelerate 5.0`), `sv_stepsize`, surf boosters, and swept `trigger_teleport` (`v0.10.3`). |
| **Spectator Mode** | 🟢 **Playable** | First-Person, wall-clamped Third-Person Chase Cam, Free Look, and camera-accurate BSP PVS (`v0.10.3`). |
| **Multiplayer (Create Server / Browser / Friends)** | 🟡 **Partially Playable** | Classic VGUI2 dialogs, Windows Rust & Built-in Launcher Friends/Browser tabs, LAN + `gsr_relay` master & invite codes, CS team spawns & weapon/damage sync (`v0.10.3`). |

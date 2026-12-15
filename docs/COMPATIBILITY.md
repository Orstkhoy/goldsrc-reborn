# GoldSrc Reborn — Compatibility & Playability Matrix

Current honest playability status for **Half-Life 1**, **Counter-Strike 1.6**, and classic GoldSrc mods on **`v0.10.2.2` (Early Alpha)**.
Found something broken? Press **`F10`** in-game or use the Launcher's **Bug Report** tab to submit a pre-filled report!

## Overall Playability Summary

| Mode / Game | Status | Verified Baseline & Notes |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Intro maps (`c0a0`–`c1a0e`) load and are actively being repaired (tracking [`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37), [`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38), [`#39`](https://github.com/Orstkhoy/goldsrc-reborn/issues/39) for `v0.11.0`), but full campaign progression is not playable yet (`v0.10.2.2`). |
| **Half-Life 1 Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Retail `pak0.pak` & loose `/valve/` installs, vanilla Crowbar + 9mm Handgun spawn loadout, 5-bucket weapon HUD & Satchel Charges, Smart Bots with indoor/walkable-glass `NavGraph`, ALT-fire & clean Tau/Gluon loop teardown, Anti-Snowball Bounty Coalition, `TAB` scoreboard with `BOT`/`[BOUNTY]` tags, `hud.txt` kill log icons, unbreakable glass (`matUnbreakableGlass`), rotating spawns, and `crossfire` nuke trigger work (`v0.10.2.2`). |
| **Counter-Strike 1.6 (Bots / Surf / Local)** | 🟢 **Mostly Playable (Alpha)** | Buy menu, C4/hostages, Smart Bots (`gsr_ai` economy, utility lineups, death memory, `Trade` peeks, nav & `bot_debug 0..3`), live bot-kill scoreboard & authentic `d_*` kill log icons, 100 Hz surf physics, spectator mode, and authentic HUD (`cl_hitmarker 0`) work (`v0.10.2.2`). |
| **Multiplayer (LAN / UDP / `gsr_relay`)** | 🟡 **Partially Playable (Experimental)** | Create Server, 5-tab Server Browser, Friends, `GSR-` invite codes, and IMA-ADPCM voice chat work; undergoing continuous netcode & prediction hardening (`v0.10.2.2`). |
| **Hazard Course (`t0a0`)** | 🟡 **Partially Playable** | Core movement, long-jump, ladders, water, hologram `sentences.txt` narration, cranks, and shooting range work; minor scripted polish remains WIP (`v0.10.2.2`). |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by Windows/Desktop/Android Launchers; layered BSP/WAD/MDL/PAK assets and data-driven `v_*.mdl` weapons load; custom native mod DLL logic varies (`v0.10.2.2`). |

## Platforms, Launchers & Renderers

| Platform | Launcher / Host | Default Backend | Optional Backend | Status |
| --- | --- | --- | --- | --- |
| **Windows x64** | `goldsrc_launcher.exe` (Rust `egui` + `gsr_engine_ffi.dll`) & `goldsrc_reborn.exe` (Win32) | DirectX 12 | Vulkan 1.1+ | Supported (CI + Release) |
| **macOS (`arm64`)** | `goldsrc_reborn` (Cocoa + Built-in 4-Tab Launcher) | Apple Metal | Vulkan (MoltenVK) | Supported (CI + Release) |
| **Linux x64** | `goldsrc_reborn` (X11 + Built-in 4-Tab Launcher) | Vulkan 1.1+ | Headless Null (`--headless`) | Supported (CI + Release + `ASan/UBSan`) |
| **Android (`arm64-v8a`)** | Jetpack Compose Material 3 Launcher + NDK `SurfaceView` + SAF | Vulkan (`minSdk 26`) | — | Supported (CI + APK Release) |

## Half-Life 1 (`valve`) Detailed Breakdown

| Area / Chapter | Status | Notes (`v0.10.2.2`) |
| --- | --- | --- |
| **Black Mesa Inbound (`c0a0`–`c0a0e`)** | 🟡 **WIP / Partial** | Tram `wheels` orientation and blast doors work; active fixes tracked for `c0a0d` tram carry ([`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37)), `c0a0e` Barney/tram door ([`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38)), and campaign spawn inventory ([`#39`](https://github.com/Orstkhoy/goldsrc-reborn/issues/39)). |
| **Anomalous Materials (`c1a0`–`c1a0e`)** | 🟡 **WIP / Partial** | HEV suit pedestal, Barney `multisource` suit gate, 4 scientist heads, solid NPC hulls/walking, eye scanners, elevator, button, and crystal cart actively being tested (`v0.10.2.2`). |
| **Later Campaign Chapters (`c1a1`–`c5a1`)** | 🔴 **Not Playable** | Scheduled for **`v0.11.0 — Playable Half-Life 1 Campaign`** (end-to-end scripted sequences, transitions, HECU Marines, and Xen monsters). |
| **Hazard Course (`t0a0`)** | 🟡 **Partially Playable** | Long Jump Module, ladders, water, crouching, Gina hologram voice queue, rotary crank bridge, and range targets work (`v0.10.2.2`). |
| **Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Vanilla Crowbar + 9mm loadout, 5-bucket HUD + Satchel Charges, Smart Bots with indoor/glass `NavGraph`, ALT-fire & tracked Tau/Gluon loops, Bounty Coalition, `TAB` scoreboard, `d_*` kill feed, `matUnbreakableGlass`, rotating spawns, and `crossfire` nuke (`v0.10.2.2`; bot FOV/corner audio/coalition search polish tracked in [`#42`](https://github.com/Orstkhoy/goldsrc-reborn/issues/42)). |

## Counter-Strike 1.6 (`cstrike`) Detailed Breakdown

| Mode / Feature | Status | Notes (`v0.10.2.2`) |
| --- | --- | --- |
| **Bomb Defusal (`de_dust2`, `de_inferno`, etc.)** | 🟢 **Mostly Playable** | Buy menu, C4 plant/defuse, round economy, Smart Bots (`gsr_ai` NavGraph, utility pop-flash/smoke/HE, death memory, `Trade` peeks & `bot_debug 0..3`) (`v0.10.2.2`). |
| **Hostage Rescue (`cs_office`, `cs_assault`, etc.)** | 🟢 **Mostly Playable** | Hostage follow & rescue zones, killable `cs_italy` chickens, and authentic HUD without crosshair hitmarker (`cl_hitmarker 0`) (`v0.10.2.2`). |
| **Surf / KZ (`surf_ski_2`, etc.)** | 🟢 **Mostly Playable** | 100 Hz fixed-step air-accel (`sv_accelerate 5.0`), `sv_stepsize`, surf boosters, and swept `trigger_teleport` (`v0.10.2.2`). |
| **Spectator Mode** | 🟢 **Playable** | First-Person, wall-clamped Third-Person Chase Cam, Free Look, and camera-accurate BSP PVS (`v0.10.2.2`). |
| **Multiplayer (Create Server / Browser / Friends)** | 🟡 **Partially Playable** | Classic VGUI2 dialogs, Windows Rust & Built-in Launcher Friends/Browser tabs, LAN + `gsr_relay` master & invite codes, CS team spawns & weapon/damage sync (`v0.10.2.2`). |

# GoldSrc Reborn — Compatibility & Playability Matrix

Current honest playability status for **Half-Life 1**, **Counter-Strike 1.6**, and classic GoldSrc mods on **`v0.10.2.2` (Early Alpha)**.
Found something broken? Press **`F10`** in-game or use the Launcher's **Bug Report** tab to submit a pre-filled report!

## Overall Playability Summary

| Mode / Game | Status | Notes |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Intro maps (`c0a0`–`c1a0e`) load and are actively being repaired, but full campaign progression is not playable yet. |
| **Half-Life 1 Deathmatch (`crossfire`, `boot_camp`, `rapidcore`)** | 🟢 **Mostly Playable** | Maps, vanilla Crowbar + 9mm Handgun spawn loadout, 5-bucket weapon HUD & Satchel Charges, Smart Bots with indoor/walkable-glass `NavGraph`, ALT-fire & clean Tau/Gluon audio, Anti-Snowball Bounty Coalition, `TAB` scoreboard with `BOT`/Bounty tags, `hud.txt` kill log icons, unbreakable glass (`matUnbreakableGlass`), rotating spawns, and `crossfire` nuke trigger work (`v0.10.2.2`). |
| **Counter-Strike 1.6 (Bots / Surf / Local)** | 🟢 **Mostly Playable (Alpha)** | Buy menu, C4/hostages, Smart Bots (`gsr_ai` economy, tactics, nav & `bot_debug`), live bot-kill scoreboard & authentic `d_*` kill log icons, 100 Hz surf physics, spectator mode, and authentic HUD (`cl_hitmarker 0`) work (`v0.10.2.1`). |
| **Multiplayer (LAN / UDP / `gsr_relay`)** | 🟡 **Partially Playable (Experimental)** | Create Server, Find Servers, Friends, and invite codes work; still experimental under real multi-player load. |
| **Hazard Course (`t0a0`)** | 🟡 **Partially Playable** | Core movement, long-jump, ladders, and water work; some scripted sequences remain WIP. |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by the Launcher; BSP/WAD/MDL assets load, mod-specific DLL logic varies. |

## Platforms & Renderers

| Platform | Default Backend | Optional Backend | Status |
| --- | --- | --- | --- |
| **Windows x64** | DirectX 12 | Vulkan 1.1+ | Supported (CI + Release) |
| **macOS (`arm64`)** | Apple Metal | Vulkan (MoltenVK) | Supported (CI + Release) |
| **Linux x64** | Vulkan 1.1+ | — | Supported (CI + Release) |
| **Android (`arm64-v8a`)** | Vulkan 1.1+ | — | Supported (APK Release) |

## Half-Life 1 (`valve`) Detailed Breakdown

| Area / Chapter | Status | Notes |
| --- | --- | --- |
| **Black Mesa Inbound (`c0a0`–`c0a0e`)** | 🟡 **WIP / Partial** | Tram orientation, blast doors, and Barney reception script improved; still needs end-to-end polish |
| **Anomalous Materials (`c1a0`–`c1a0e`)** | 🟡 **WIP / Partial** | HEV suit, Barney suit gate, 4 scientist heads, NPC collisions/walking, eye scanners, elevator, button, and crystal cart actively being tested |
| **Later Campaign Chapters (`c1a1`–`c5a1`)** | 🔴 **Not Playable** | Not yet playtested end-to-end; scripted sequences, triggers, and boss encounters are still in progress |
| **Hazard Course (`t0a0`)** | 🟡 **Partially Playable** | Long Jump Module, ladders, water, and crouching work |
| **Deathmatch (`crossfire`, `boot_camp`, `rapidcore`)** | 🟢 **Mostly Playable** | Vanilla Crowbar + 9mm spawn loadout, 5-bucket HUD + Satchel Charges, Smart Bots with ALT-fire & HL1 weapon audio, Anti-Snowball Bounty Coalition, `matUnbreakableGlass`, `sv_cheats`-gated `noclip`, rotating spawns, and `crossfire` nuke trigger (`v0.10.0.1`) |

## Counter-Strike 1.6 (`cstrike`) Detailed Breakdown

| Mode / Feature | Status | Notes |
| --- | --- | --- |
| **Bomb Defusal (`de_dust2`, `de_inferno`, etc.)** | 🟢 **Mostly Playable** | Buy menu, C4 plant/defuse, round economy, Smart Bots (`gsr_ai` NavGraph, economy, fire discipline & `bot_debug`) |
| **Hostage Rescue (`cs_office`, `cs_assault`, etc.)** | 🟢 **Mostly Playable** | Hostage follow & rescue zones; authentic HUD without crosshair hitmarker (`cl_hitmarker 0`) |
| **Surf / KZ (`surf_ski_2`, etc.)** | 🟢 **Mostly Playable** | 100 Hz fixed-step air-accel & swept `trigger_teleport` |
| **Spectator Mode** | 🟢 **Playable** | First-Person, wall-clamped Third-Person Chase Cam, Free Look, camera-accurate BSP PVS (`v0.9.7.1`) |
| **Multiplayer (Create Server / Browser / Friends)** | 🟡 **Partially Playable** | Classic VGUI2 dialogs, Launcher Friends tab, LAN + `gsr_relay` master & invite codes, CS team spawns & weapon/damage sync (`v0.9.7.1`) |

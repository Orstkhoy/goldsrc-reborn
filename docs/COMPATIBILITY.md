# GoldSrc Reborn — Compatibility & Playability Matrix

Current honest playability status for **Half-Life 1**, **Counter-Strike 1.6**, **Multiplayer**, and classic GoldSrc mods on **`v0.11.7` (Early Alpha)**.
Found something broken? Press **`F10`** in-game or use the Launcher's **Bug Report** tab to submit a pre-filled report!

## Overall Playability Summary

| Mode / Game | Status | Verified Baseline & Notes |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Intro maps (`c0a0`–`c1a0e`) start authentically empty-handed (`#39`) with optional Hardware RT lighting and are repaired through `c0a0d`/`c0a0e`/`c1a0d` (`#37`, `#38`, `#65`). All 103 maps load, teleports and tilting floors no longer catch the player, characters walk, and lifts and the airlocks of Blast Pit work in both directions (`#159`, `#166`, `#167`, `#173`, `#174`). Titles, music, automatic saves, decals and Xen plants are there (`#168` to `#170`). Spawners, bosses, helicopters, doors, ways around corners and companions across maps work (`#178`, `#180` to `#183`), and the last map leads to the ending (`#184`). Since `v0.11.7` soldiers fight as a squad (`#202`, `#205`), water and belts move (`#203`), and a loaded game is complete (`#207`). Aliens have no attacks of their own yet, a map forgets what happened there when the player leaves it, and nobody has played the campaign from start to end. That is the goal of **`v0.12.0`**. |
| **Half-Life 1 Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Complete **14-weapon HL1 arsenal** (adding Hornet Gun, Laser Tripmine, and Snark in `v0.11.4`), retail `pak0.pak` & loose `/valve/` installs, optional **Hardware Ray Tracing (`r_rt_mode 1/2`) + DLSS-RR / FSR + `.zip` HD Texture Packs**, `impulse 201` (`T`) spraypaint decals, **AI Debug Studio (`F4`)** + Live PiP Bot Camera, Anti-Snowball Bounty Coalition, and `crossfire` nuke work. |
| **Counter-Strike 1.6 (Bots / Surf / Multiplayer)** | 🟢 **Mostly Playable (Alpha)** | Fixed `#99` combat hitboxes/distance falloff/unarmored legs/dropped silencer & `#100` hull-padded/CT-spawn hostage rescue zones, optional **Hardware Ray Tracing + DLSS / FSR + `.zip` HD Texture Packs**, mouse/touch VGUI2 Buy Menu, C4/hostages, `FireBullets3` wallbangs, Smart Bots, 100 Hz surf physics, and authentic 1:1 `640hud` work. Guns have the original spread, and both zoom steps work (`#145`). A new round starts clean, and everybody on a server plays the same round (`#206`). Guests do not see the planted bomb yet. |
| **Multiplayer (LAN / Internet / `gsr_relay`)** | 🟢 **Mostly Playable (Alpha)** | Authoritative CS 1.6 round/economy/buy/C4 director & HL1 DM/Co-op server (`--host` & `--dedicated`), unified 44-weapon sync, lerped `(0.5*RTT)+cl_interp` multi-hitgroup lag comp (players + bots), stateless `GSR-` Room Codes, Desktop + Android 16 kHz Push-to-Talk voice chat, `.bsp` `CRC32` + HTTP FastDL / UDP map downloads, `gsr_relay` STUN + `RelayForward` symmetric-NAT tunneling, `mapcycle.txt` + `rtv`/`nominate`, `impulse 201` sprays, expanded RCON, and human+bot spectator cycling work. |
| **Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), `+0`/`+a` obstacle progress wall lights (`#45`), spinning bridge wheel (`#46`), breakable & `+use`-pullable `func_pushable` crates (`#47`, `#63`), pre-suit HEV HUD gate (`#62`), `t0a0d` elevator button (`#64`), firing range targets & gates (`#48`), elevator transitions (`#49`), long-jump, ladders, water, and hologram voice queue work. |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by Windows/Desktop/Android Launchers; layered GoldSrc VFS + native `.zip` HD texture packs, non-destructive `config.cfg`/`userconfig.cfg` fallback bind import, BSP/WAD/MDL/PAK/MP3 assets, and data-driven `v_*.mdl` weapons load; custom native mod DLL logic varies. |

## Platforms, Launchers & Renderers

| Platform | Launcher / Host | Default Backend | Optional Backend | Status |
| --- | --- | --- | --- | --- |
| **Windows x64** | `goldsrc_launcher.exe` (Rust `egui` + `gsr_engine_ffi.dll`) & `goldsrc_reborn.exe` (Win32 + `waveIn` mic) | DirectX 12 (DXR 1.1 RT + DLSS/FSR) | Vulkan 1.2+ (RayQuery) | Supported (CI + Release) |
| **macOS (`arm64`)** | `goldsrc_reborn` (Cocoa + in-game menu + CoreAudio mic + `MOUSE3..5`) | Apple Metal (Metal RT) | Vulkan (MoltenVK) | Paused until `v1.0.0` (last package: `v0.11.4`) |
| **Linux x64** | `goldsrc_reborn` (X11 + in-game menu + dynamic ALSA mic + `MOUSE3..5`) | Vulkan 1.2+ (RayQuery) | Headless Null (`--headless` / `--dedicated`) | Supported (CI + Release + `ASan/UBSan`) |
| **Android (`arm64-v8a`)** | `#11151B` Dark-Glass Compose Launcher + Direct VGUI2 Touch + Gyro + SAF `.pak`/`.zip` | Vulkan 1.1/1.2 (`minSdk 26`, TBDR RayQuery RT) | — | Supported (CI + APK Release) |

## Half-Life 1 (`valve`) Detailed Breakdown

| Area / Chapter | Status | Notes |
| --- | --- | --- |
| **Black Mesa Inbound (`c0a0`–`c0a0e`)** | 🟡 **WIP / Partial** | Empty-handed spawn fixed (`#39`), tram `wheels` orientation and blast doors work; 1:1 `c0a0d` tram carry (`#37`) and `c0a0e` parented tram cabin door & Barney sequence (`#38`) fixed. The tram ride works from start to end (`#140`). |
| **Anomalous Materials (`c1a0`–`c1a0e`)** | 🟡 **WIP / Partial** | Glass-gated HEV suit pedestal (`#65`), Barney `multisource` suit gate, 4 scientist heads, solid NPC hulls/walking, eye scanners, elevator, button, and crystal cart work. |
| **Later Campaign Chapters (`c1a1`–`c5a1`)** | 🔴 **Not Playable** | Scheduled for **`v0.12.0 — Playable Half-Life 1 Campaign`** (the steps on the way are in [`ROADMAP.md`](ROADMAP.md)). Monsters, bosses and helicopters are there since `v0.11.5`, but aliens have no attacks of their own yet. Characters move with their real animations since `v0.11.6`. Soldiers fight as a squad since `v0.11.7`. |
| **Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), `+0`/`+a` obstacle wall lights (`#45`), spinning bridge wheel (`#46`), breakable crates (`#47`), firing range targets & exit gates (`#48`), elevator changelevel (`#49`), Long Jump, ladders, water, and hologram voice queue work. |
| **Deathmatch (`crossfire`, `boot_camp`, `rapidcore`, `datacore`)** | 🟢 **Mostly Playable** | Complete **14-weapon HL1 arsenal** (Crowbar, 9mm, .357, MP5+M203, SPAS-12, Crossbow, RPG, Tau Cannon, Gluon Gun, Hivehand/Hornet Gun, Hand Grenade, Satchel Charge, Laser Tripmine, Snark), optional Hardware RT + DLSS/FSR + `.zip` HD packs, wall chargers, AI Debug Studio (`F4`) + Live PiP Bot Camera, Bounty Coalition, `impulse 201` sprays, and `crossfire` nuke. |

## Counter-Strike 1.6 (`cstrike`) Detailed Breakdown

| Mode / Feature | Status | Notes |
| --- | --- | --- |
| **Bomb Defusal (`de_dust2`, `de_inferno`, etc.)** | 🟢 **Mostly Playable** | Authoritative offline & multiplayer round/economy/buy/C4 director, `#99` combat fixes (gated shield hitbox, forearm-to-torso penetration, unarmored leg Kevlar exemption, `pow(range_mod, dist/500)` falloff, dropped silencer/burst & CT `item_thighpack`), Hardware RT + `.zip` HD packs, and Smart Bots. |
| **Hostage Rescue (`cs_office`, `cs_assault`, etc.)** | 🟢 **Mostly Playable** | `#100` hull-padded `func_hostage_rescue` zones, `260u` CT-spawn fallback when no zone entity exists, `148u` escort pull-in, and hostage-death win re-check alongside `#95` Fear/`PlayerMove` hostage AI. |
| **Surf / KZ (`surf_ski_2`, etc.)** | 🟢 **Mostly Playable** | 100 Hz fixed-step air-accel (`sv_accelerate 5.0`), `sv_stepsize`, surf boosters, and swept `trigger_teleport`. |
| **Spectator Mode** | 🟢 **Playable** | Cycles seamlessly across **both live remote human players and bots** in First-Person POV, wall-clamped Third-Person Orbit Chase, and Free-Look flight. |
| **Multiplayer (Create Server / Browser / Room Codes)** | 🟢 **Mostly Playable (Alpha)** | Stateless 1-click **`GSR-XXXX-XXXX-XXXXX` Room Codes** (retired Friends social layer), lerped multi-hitgroup lag comp, Desktop + Android 16 kHz mic voice chat, FastDL/UDP `.bsp` downloads, `gsr_relay` `RelayForward` NAT traversal, `mapcycle.txt` + `rtv`/`nominate`, `*DEAD*`/`(Terrorist)` chat prefixes, `impulse 201` sprays, and expanded RCON. |

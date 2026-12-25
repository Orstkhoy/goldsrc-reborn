<div align="center">

# GoldSrc Reborn (`goldsrc-reborn`)

**A modern, clean-room C++20 GoldSrc-compatible engine for Half-Life 1, Counter-Strike 1.6 & classic mods — powered by native Vulkan, DirectX 12 & Apple Metal.**

[![Latest Release](https://img.shields.io/github/v/release/Orstkhoy/goldsrc-reborn?include_prereleases&style=for-the-badge&color=f59c1e&label=Release)](https://github.com/Orstkhoy/goldsrc-reborn/releases)
[![CI Status](https://img.shields.io/github/actions/workflow/status/Orstkhoy/goldsrc-reborn/ci.yml?branch=main&style=for-the-badge&label=CI)](https://github.com/Orstkhoy/goldsrc-reborn/actions/workflows/ci.yml)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![Vulkan](https://img.shields.io/badge/Vulkan-1.1%2B-AC162C?style=for-the-badge&logo=vulkan&logoColor=white)](engine/rhi/src/vulkan/)
[![DirectX 12](https://img.shields.io/badge/DirectX-12-107C10?style=for-the-badge&logo=windows&logoColor=white)](engine/rhi/src/dx12/)
[![Metal](https://img.shields.io/badge/Apple-Metal-555555?style=for-the-badge&logo=apple&logoColor=white)](engine/rhi/src/metal/)
[![Platforms](https://img.shields.io/badge/Platforms-Windows%20%7C%20Linux%20%7C%20Android-2ea44f?style=for-the-badge)](https://github.com/Orstkhoy/goldsrc-reborn/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue?style=for-the-badge)](LICENSE)

[Playability Status](#current-playability-status-early-alpha) · [Downloads](#downloads) · [Latest Update (v0.11.4.2)](#latest-update--v01142-gun-animation-sound--model-hotfix) · [Features](#feature-highlights) · [Controls](#controls) · [Architecture](#architecture) · [Building](#building) · [Docs](docs/README.md) · [Compatibility](docs/COMPATIBILITY.md) · [Changelog](CHANGELOG.md) · [Roadmap](docs/ROADMAP.md)

</div>

> **Goal:** Run classic GoldSrc games and mods (Half-Life 1, Counter-Strike 1.6, community mods) at locked **120+ FPS** across **Windows**, **Linux**, and **Android** (macOS returns with `v1.0.0`) — powered by a clean, backend-agnostic C++20 RHI with native **Vulkan**, **DirectX 12**, and **Apple Metal** backends.

---

## Current Playability Status (Early Alpha)

> **Public Alpha Notice:** GoldSrc Reborn is in active early development. Many core engine systems work, **but it is not yet a complete replacement for playing through the full Half-Life 1 campaign.** Testers are welcome — press **`F10`** in-game or open the **Bug Report** tab in the Launcher to submit bugs with automatic map/coordinate diagnostics.

| Mode / Game | Status | Reality Check |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable (Planned for `v0.12.0`)** | Early intro maps (`c0a0`–`c1a0e`) start authentically empty-handed (`#39`) with controllable trams/turrets, all 14 HL1 weapons, optional Hardware RT lighting, and rich `sentences.txt` VOX audio, while full monster schedules, `.nod` graphs, bosses, and multi-map `.sav` progression target **`v0.12.0`**. |
| **Half-Life 1 Deathmatch (`crossfire`, `subtransit`, `rapidcore`, etc.)** | 🟢 **Mostly Playable** | Complete **14-weapon HL1 arsenal** (including Hornet Gun, Laser Tripmine & Snark), retail `pak0.pak` & loose `/valve/` installs, optional **Hardware Ray Tracing + DLSS-RR / FSR + `.zip` HD Texture Packs**, controllable `func_tracktrain` trams & `func_tank*` turrets/mortars, `room_type` DSP reverb & MP3 music, 7-hitgroup Studio OBB hitboxes, `impulse 201` (`T`) sprays, **Rust AI Debug Studio** (`F4`) + Live PiP Bot Camera, and `crossfire` nuke work. |
| **Counter-Strike 1.6 (Bots / Surf / Multiplayer)** | 🟢 **Mostly Playable (Alpha)** | Fixed `#99` combat hitboxes/distance falloff/unarmored legs/dropped silencer & `#100` hull-padded/CT-spawn hostage rescue zones, optional **Hardware Ray Tracing + DLSS / FSR + `.zip` HD Texture Packs**, `FireBullets3` wallbangs, 2D `KickBack` recoil, `3.0x` knife backstabs, VGUI2 Buy/Team/Class/Radio menus, 6-tab Options, Nightvision (`N`), Smart Bots, and 100 Hz surf physics work. |
| **Multiplayer (LAN / Internet / `gsr_relay`)** | 🟢 **Mostly Playable (Alpha)** | Authoritative CS 1.6 round/economy/buy/C4 director & HL1 DM/Co-op (`--host` & `--dedicated`), unified 44-weapon sync, lerped `(0.5*RTT)+cl_interp` multi-hitgroup lag comp (players + bots), zero-account **`GSR-` Room Codes**, Desktop + Android 16 kHz Push-to-Talk voice chat, HTTP FastDL / UDP `.bsp` downloads, `gsr_relay` STUN + `RelayForward` NAT traversal, `mapcycle.txt` + `rtv`/`nominate`, `impulse 201` sprays, and human+bot spectator cycling work. |
| **Half-Life: Hazard Course (`t0a0`–`t0a0d`)** | 🟢 **Mostly Playable** | Empty-handed start (`#44`), obstacle progress wall lights (`#45`), spinning bridge wheel (`#46`), breakable & `+use`-pullable pushable crates (`#47`, `#63`), firing range targets & gates (`#48`), elevator `trigger_changelevel` (`#49`, `#64`), `env_sound` room reverb, and rich VOX hologram sentences work. |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Full GoldSrc VFS search chain (`_downloads`/`_addon`/`_hd`/mod/`fallback_dir`) + native `.zip` HD texture packs, fallback `config.cfg`/`userconfig.cfg` bind import, BSP/WAD/MDL/SPR/PAK/ADPCM/MP3 assets load; native mod DLL logic varies. |

See the full breakdown in [**`docs/COMPATIBILITY.md`**](docs/COMPATIBILITY.md) or check open issues on [**GitHub Issues**](https://github.com/Orstkhoy/goldsrc-reborn/issues).

---

## Downloads

Prebuilt binaries for every release are published automatically on [**GitHub Releases**](https://github.com/Orstkhoy/goldsrc-reborn/releases):

| Platform | Package | Quick Start |
| --- | --- | --- |
| **Android (`arm64-v8a`)** | `goldsrc-reborn-v0.11.4.2-android-arm64-v8a.apk` | Install on Android 8.0+ (Vulkan) and pick your Half-Life `/valve/` folder via Storage Access Framework |
| **Windows x64** | `goldsrc-reborn-v0.11.4.2-windows-x64.zip` | Unzip and run `goldsrc_launcher.exe` (Rust + Direct FFI) or `goldsrc_reborn.exe` — switch **DirectX 12 / Vulkan**, **Ray Tracing**, and **DLSS / FSR** in **Graphics & Config** |
| **Linux x64** | `goldsrc-reborn-v0.11.4.2-linux-x64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` |

> **macOS is paused until `v1.0.0`.** `v0.11.4` is the last release with a macOS package. The Metal backend stays in the source tree, but it is not built or tested.

*(Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not bundled. Bring your own `/valve/` folder.)*

---

## Latest Update — `v0.11.4.2` (Gun Animation, Sound & Model Hotfix)
- **Complete First-Person Animations (`#124`):** Added `ViewmodelAnimator` so draw, shoot, reload, silencer, and throw sequences play to completion instead of cutting off after `0.35 s` (while Tau charge and C4 planting stop immediately on release), and removed the artificial reload dip on real `.mdl` viewmodels.
  - **Grenades & Shotguns:** Grenades pull their pin (`pullpin`/`pinpull`) and play the full throw (`0.75 s` CS 1.6 / `0.60 s` HL1) before drawing the next one or auto-switching when empty; online `LoadoutSync` now updates weapons in place instead of re-drawing the held gun (and omits zero-reserve grenades). **M3** (`0.45 s`/shell), **XM1014** (`0.30 s`/shell), and **SPAS-12** (`0.50 s`/shell) load one shell at a time (`start_reload` → `insert` → `after_reload`/`pump`) and can fire between shells to interrupt reloading.
  - **Counter-Strike 1.6 & Half-Life 1 Weapons:** Dual Elites alternate left/right fire (`shoot_left1..5` / `shoot_right1..5`, `shoot_leftlast`/`shoot_rightlast`, `idle_leftempty`), empty pistols lock back (`shootlast`/`shoot_empty`), **M4A1** (`2.0 s`) and **USP** (`3.0 s`) play full silencer attach/detach animations with dedicated `_unsil` sets, **C4** plays `pressbutton` while planting, and duplicate `v_knife_r.mdl` discovery is skipped. In HL1, the snark, hand grenade, satchel (swapping to `v_satchel_radio.mdl` while deployed or detonating), Hivehand (`up` draw), Tau Cannon (`spinup` → `spin` charge loop & `fire2`), Gluon Gun (`fire3`/`fire4`), MP5 M203 launcher (`grenade`), SPAS-12 double shot (`shoot_big` + `scock1.wav` pump), and Crossbow/RPG empty vs. loaded states (`draw2`, `idle2`, crossbow `fire3`) use their authentic sequences.
- **Weapon Sound & MDL Event Parity (`#124`):**
  - Embedded sequence sound events (`mstudioevent_t 5004`) now trigger on exact animation frames (flushing remaining pin events on a quick throw), and manual reload, silencer, and pin sounds are suppressed whenever the model already provides its own — fixing doubled audio.
  - Added variant cycling across **23** multi-recording sound families (`ak47-1/2`, `deagle-1/2`, `famas-1/2`, `galil-1/2`, `m249-1/2`, `m4a1_unsil-1/2`, `mp5-1/2`, `sg552-1/2`, `tmp-1/2`, `usp1/2`, `knife_slash1/2`, `knife_hit1..4`, `hegrenade-1/2`, `flashbang-1/2`, `357_shot1/2`, `hks1/2`, `cbar_hit1/2`, `cbar_hitbod1..3`, `ag_fire1..3`, `sqk_hunt2/3`, `reload1/3`, `xbow_hitbod1/2`, `g_bounce1..3`).
  - Fixed missing and mismatched sound paths: `dryfire_rifle.wav` on empty CS rifles, `357_cock1.wav` empty click in HL1, `knife_hitwall1.wav` / `cbar_hitbod1.wav` wall-vs-flesh melee hits, `weapons/hegrenade-1.wav` for CS HE explosions (falling back to `explode3.wav`), `radio/ct_enemys.wav` & `radio/ct_fireinhole.wav` for bots and grenade throws, silent `v_rpg` reload, `sqk_hunt2.wav` for snarks, `weapons/reload1.wav` for XM1014, and removed spurious zoom/laser `blip1.wav` and redundant throw/detonator sounds.
- **Third-Person Poses & Tripmine Models (`#125`):** Players and bots now use each weapon's own third-person pose (`ref_aim_*` / `ref_shoot_*` / `ref_reload_*` & `crouch_*` across **20** poses: `crowbar`, `knife`, `onehanded`, `python`, `dualpistols`, `shotgun`, `mp5`, `rifle`, `ak47`, `carbine`, `m249`, `bow`, `rpg`, `gauss`, `egon`, `hive`, `squeak`, `trip`, `grenade`, `c4`) instead of shared group poses — fixing CS grenades held like C4 and most rifles held like MP5s; custom mod weapons fall back to the nearest grip group. Because GoldSrc ships no `w_tripmine.mdl`, placed mines (`world`) and floor pickups (`ground`) are now built from `models/v_tripmine.mdl` with the hands removed instead of rendering as boxes.
- **`goldsrc-gym` Replay Playback & QA Worker (`#122`, `#123`):** `goldsrc_reborn --replay=<file>` plays `GSR_QA_REPLAY 1` recordings from [**goldsrc-gym**](https://github.com/Orstkhoy/goldsrc-gym) in the game window (Win32 verified; X11 wired, untested) through the shared `ScriptedInputDriver`, enforcing standard movement CVars (`sv_gravity 800`, `sv_maxspeed 320`, etc.) so runs match across frame rates and map changes, restoring your settings on exit or menu open, then handing control back to you. Developers can also build the standalone headless `gsr_qa_worker` target (not bundled in release archives), speaking shared-memory ABI `v2` (`67,136` bytes/slot, cold-start deterministic resets, `64x36` depth raygrid, entity interaction counters, bundled test chamber without `--map`, and clean exit when the trainer disconnects).
- **Known Gaps & Internal Refactoring (`#121`, `#122`–`#125`):** Not yet covered: raising/lowering the CS tactical shield, map-placed `armoury_entity` guns, and replication of guns dropped by other online players. Internally, viewmodel loading/animation/event-sound code moved out of `engine.cpp` into `engine_viewmodel.cpp`, new regression suites (`tests/test_weapon_anim.cpp`, `tests/test_qa_session.cpp`) were added, and CI gained Windows Ninja + `ccache` caching, `400 MB` compressed per-commit `main` caches, docs-only PR build skipping, and automatic re-queueing for starved jobs.

See the full notes in [**`CHANGELOG.md`**](CHANGELOG.md).

> **Up Next:** **`v0.11.5 — Demo Recording/Playback (`.dem`) & Server Admin Polish`** and **`v0.12.0 — Playable Half-Life 1 Campaign`** (`c0a0`–`c5a1`)! See [**`docs/ROADMAP.md`**](docs/ROADMAP.md).

<details>
<summary><strong>Previous Releases (v0.9.0 – v0.11.4.1)</strong> — click to expand</summary>

| Version | Highlights |
| :--- | :--- |
| **`v0.11.4.1`** | Original CS 1.6 sniper scope (`#110`), no more glowing crates (`#109`), dropped guns stay for the round (`#111`), old built-in launcher removed (`#112`), working `gsr_relay` (`#117`) and background map downloads (`#118`) |
| **`v0.11.4`** | CS 1.6 combat & hostage rescue fixes (`#99`, `#100`), all 14 HL1 weapons, authoritative CS 1.6 / HL1 multiplayer with lag compensation, stateless `GSR-` Room Codes, CRC32-verified map downloads, desktop mic voice, `rtv`/`nominate` and `impulse 201` sprays (`#103`–`#107`) |
| **`v0.11.3`** | Android Mobile TBDR Vulkan Ray Tracing (`2x <= 4`-MRT G-buffer + `rt_gbuffer_finalize`, pre-rotated `hudless_color` swapchain composite before native-res viewmodels & 2D HUD, spatial RT scaling + `O(1)` 8-tap bloom), NDK `AMediaCodec` MP3, SAF `pak0.pak` (`gsrpak://`) & `.zip` HD packs, `#11151B` dark-glass Compose UI, direct VGUI2 touch bridge, and hardware Gyroscope aiming (`#101`) |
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
| **`v0.9.7`** | Multiplayer, Friends & CS 1.6 Overhaul: CS MP physics & T/CT teams (`#8`), Launcher Edit Name & Invite codes, CS grenade models + CT Tactical Shield (`#18`), hide `[E] USE` in CS (`#17`), bot C4 plant/defuse (`#19`), walkable slope adhesion (`#20`) |
| **`v0.9.6.3`** | Physics & Map Hotfix: high-res Win32 frame limiter (`#14`), surf boosters (`#11`, `#16`), `sv_stepsize` (`#12`), drop-gate collision (`#13`), `crossfire` nuke (`#7`), `cs_italy` chickens (`#9`), spawn overlap (`#10`), bot jail teleports (`#15`) |
| **`v0.9.6.2`** | Multiplayer Hotfix: 100 Hz high-FPS multiplayer `UserCmd` physics parity & authentic CS 1.6/HL1 remote player models (`#6`) |
| **`v0.9.6.1`** | Gameplay Hotfix: HL1 DM bot hitscan/audio (`#1`), spawn rotation (`#2`), DM monster filtering (`#3`), MP5 grenades (`#4`), vanilla CS HUD `cl_hitmarker 0` (`#5`) |
| **`v0.9.6`** | Modern 4-tab dark-slate Launcher (`Library`, `Friends`, `Graphics`, `Bug Report`), crisp stroke font atlas, Steam auto-detect, `F10` bug capture |
| **`v0.9.5`** | Neutral multi-game launcher, split engine/mod configs, fullscreen mouse coordinate scaling fix, 100 Hz fixed-step physics, 16 HL1/CS 1.6 fixes |
| **`v0.9.4`** | Major QA pass: CS 1.6 surf teleporters, MDL chrome UVs, `c0a0` tram doors, clean `Disconnect`, fullscreen resolution switching |
| **`v0.9.3`** | Classic CS 1.6 Create Server, 5-tab Server Browser, historical Friends & `gsr_relay` UDP server |
| **`v0.9.0`–`v0.9.2`** | Native DirectX 12 & Apple Metal backends, in-settings renderer switcher, `cl_showfps`, `net_graph 0..3`, 4-platform automated CI/Release |

See **[CHANGELOG.md](CHANGELOG.md)** for the complete version history from `v0.1.0` onward.

</details>

## Feature Highlights

| Subsystem | Capabilities |
| --- | --- |
| **Multi-API RHI & Hardware RT** | Native **Vulkan 1.1/1.2+**, **DirectX 12**, and **Apple Metal** backends switchable in-game (`r_backend`); optional Compute Inline `RayQuery` **Hardware Ray Tracing (`r_rt_mode 0/1/2`)** on Desktop & Android TBDR + built-in **SVGF**, runtime **NVIDIA DLSS-RR/SR/G + Reflex** & **AMD FSR 4.1.2 / 2.4** adapters, and native `.zip` HD texture packs (`r_hd_textures`) |
| **Models & Animation** | Native MDL v10 loader with two-layer RLE skeletal blending, posed per-bone OBB hitboxes, `STUDIO_MERGE` held `p_*.mdl` weapons, external `*t.mdl` texture models, and `*01.mdl`–`*08.mdl` sequence groups |
| **World & Physics** | 100 Hz GoldSrc `pm_shared`-style `PlayerMove` (shared 1:1 across human players, bots, and hostages), exact BSP world & rotated submodel clip hulls, controllable `func_tracktrain`/`func_vehicle` & `func_tank*` turrets/mortars, `+use`-pullable `func_pushable` crates, and `GSR_SAVE_V1` Save/Load |
| **Arsenal & Combat** | Complete **14-weapon HL1 arsenal** (Crowbar, 9mm, .357, SPAS-12, MP5+M203, Hand Grenade, Satchel Charge, Laser Tripmine, Crossbow, RPG, Tau Cannon/Gauss, Gluon Gun/Egon, Hivehand/Hornet Gun, Snark) + **30-item CS 1.6 arsenal** (`FireBullets3` wallbangs, distance falloff, tagging, Tactical Shield), and `impulse 201` (`T`) spraypaints |
| **Smart Bots (`gsr_ai`)** | Zero-allocation C++20 AI core with spatial-hashed BSP `NavGraph`, 10 Hz perception + `R_LightPoint` stealth, spring-damper aim, IAUS Utility AI, `SquadBlackboard` death memory & `Trade` peeks, Fear/`PlayerMove` Hostage AI, HL1 DM Bounty Coalition, Live PiP Bot Camera (`bot_pip`), and Rust **AI Debug Studio (`F4`)** |
| **Audio & UI** | 3D spatial WAV/ADPCM/MP3 mixer + 29-preset `room_type` Schroeder-Moorer reverb DSP, native 16 kHz microphone voice capture (Win32/ALSA/CoreAudio/Android), exact 1:1 `640x480` GoldSrc `640hud` sprites, and `#11151B` dark-glass VGUI2 menus with hardware scissor clipping |
| **Multiplayer & Compat** | Authoritative CS 1.6 & HL1 UDP client/server (`--host` & `--dedicated`), unified 44-weapon sync, lerped `(0.5*RTT)+cl_interp` multi-hitgroup lag comp, stateless `GSR-` Room Codes, HTTP FastDL & chunked UDP `.bsp` downloads, `mapcycle.txt` + `rtv`/`nominate`, `gsr_relay` STUN/`RelayForward` NAT traversal, and isolated C-ABI compat (`engine/compat`) |

---

## Controls

<details>
<summary><strong>Desktop (Windows, macOS & Linux) & Console Commands</strong></summary>

| Input | Action |
| --- | --- |
| `W` `A` `S` `D` + Mouse (`MOUSE1..5`) | Move & locked-cursor FPS look (full `MOUSE4`/`MOUSE5` side-button bind support on Win32, X11 & macOS) |
| `Space` / `Ctrl` / `Shift` | Jump (Long Jump when crouching + moving with module) / Crouch / Walk-or-Sprint (`cl_hl1_shift_mode`, Silent Walk in CS 1.6) |
| `LMB` / `RMB` / `R` | Primary Fire / Alt-Fire / Reload |
| `1`–`5` / Mouse Wheel | Select / Cycle Weapons (authentic 5-bucket `640hud` slots in HL1 & CS 1.6) |
| `E` / `F` / `T` | Use (buttons, vehicles, turrets, chargers, doors, hostages) / HEV Flashlight (`impulse 100`) / Spraypaint Logo (`impulse 201`, `cl_logo 0..3`) |
| `F6` / `F9` | Quick Save / Quick Load |
| `B` / `O` / `,` / `.` / `F1` / `F2` | CS 1.6 VGUI2 Buy Menu / Equipment / Primary & Pistol Ammo / Auto-Buy / Re-Buy |
| `M` / `Q` / `G` / `N` | Team Select / Quick-Switch (`lastinv`) / Drop Weapon / Nightvision |
| `K` / `Y` / `U` | Push-To-Talk Multiplayer Voice Chat (`+voicerecord`) / Global Chat / Team Chat |
| `F11` / `Alt+Enter` / `F4` | Toggle Borderless Fullscreen / Interactive AI Debug Studio |
| `TAB` / `ESC` / `~` / `F10` | Scoreboard / Main Menu / Developer Console / Bug Report Capture |

**Useful Console Commands:** `map <name>`, `r_backend auto|dx12|vulkan|metal`, `r_rt_mode 0..2`, `r_upscaler_quality native|quality|balanced|performance`, `hd_pack <pack.zip>`, `cl_showfps 0|1`, `net_graph 0..3`, `bot_quota <n>`, `bot_difficulty 0..3`, `bot_pip 0..2`, `host [port]`, `room_code`, `join_code <GSR-...>`, `connect <ip:port|GSR-...>`, `rtv`, `nominate <map>`, `nextmap`, `timeleft`, `spray`, `cl_logo 0..3`, `rcon <cmd>`

</details>

<details>
<summary><strong>Android Touch, Gyroscope & Controller Controls</strong></summary>

- Left `dp` thumbstick (with push-to-edge auto-sprint) for movement, right-side swipe + optional hardware **Gyroscope (`Sensor.TYPE_GYROSCOPE`)** aiming, direct touch operation of in-engine 6-tab VGUI2 Options and CS 1.6 VGUI2 Buy/Team/Class/Radio menus, customizable Touch Layout Editor, and hardware Gamepad support.
- Unobstructed 4-corner 1:1 GoldSrc HUD, 1–5 quick weapon strip, dedicated `FIRE`, `ALT`, `JMP`, `CRCH`, `USE`, `RLD`, `MIC` (Push-to-Talk), `FLSH`, `BUY`, `TEAM`, `DROP`, and `MENU` controls, plus 1-click `GSR-` Room Codes in the **Network** tab.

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
        Core["Job System · Layered VFS (Dir/PAK/ZIP/WAD3/SAF) · CVar & Log"]
    end

    subgraph Subsystems["Game & Asset Subsystems"]
        World["World Simulation, 14 HL1 & 30 CS 1.6 Weapons (gsr_world)"]
        AI["Shared Smart Bots & Hostage AI Core (gsr_ai)"]
        Physics["BSP Clip-Hull Collision & 100 Hz PlayerMove (gsr_physics)"]
        Formats["Parsers: BSP30 · WAD3 · MDL10 · SPR2 · TGA · WAV · MP3"]
        AudioUI["3D Audio + 16 kHz Mic · 1:1 640hud/VGUI2 · Authoritative Net/Relay · Compat"]
    end

    subgraph RHI["Thin Modern RHI & Hardware RT (gsr_rhi)"]
        Vulkan["Vulkan 1.1/1.2+ (SPIR-V · volk · Desktop & Mobile TBDR RT)"]
        DX12["DirectX 12 (HLSL/DXIL · DXR 1.1 · DLSS/FSR)"]
        Metal["Apple Metal (MSL · CAMetalLayer · Metal RT)"]
        Null["Null Backend (Headless CI & --dedicated)"]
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
| `engine/core/` | Multithreaded job system, logging (stdout + Android logcat), flagged CVar/console, and layered VFS (loose dirs, `.pak`, `.zip`/`.pk3`, SAF) |
| `engine/rhi/` | Backend-agnostic RHI + **Vulkan**, **DirectX 12**, **Apple Metal**, and **Null** backends, Inline `RayQuery` RT, SVGF, and runtime DLSS/FSR adapters |
| `engine/formats/` | Clean C++20 binary loaders for GoldSrc formats (`BSP v30`, `WAD3`, `MDL v10`, `SPR v2`, `TGA`, `liblist.gam`, VGUI `.res`) |
| `engine/physics/` | BSP v30 clip-hull collision (world + rotated submodel hulls), `sv_physics`, and 100 Hz GoldSrc `PlayerMove` |
| `engine/ai/` | Shared C++20 AI core (`gsr_ai`): BSP `NavGraph`, 10 Hz perception, spring aim, IAUS Utility AI, `SquadBlackboard`, and CS/DM adapters |
| `engine/world/` | Modular brush entities, vehicles/turrets, triggers, all 14 HL1 & 30 CS 1.6 weapons, pickups, hostages, bots, FX, and Save/Load |
| `engine/audio/` | Real-time 3D spatial WAV/ADPCM/MP3 mixer, 29-preset `room_type` reverb DSP, `sentences.txt` VOX, and 16 kHz desktop mic capture |
| `engine/ui/` | Exact 1:1 `640x480` GoldSrc `640hud` renderer, `1024x512` proportional font, scissored `#11151B` VGUI2 menus, Server Browser, and scoreboard |
| `engine/net/` | Authoritative CS 1.6 & HL1 UDP client/server, 44-weapon sync, lerped lag comp, stateless `GSR-` Room Codes, FastDL/UDP map transfer, and `A2S_INFO` |
| `engine/compat/` | Isolated C-ABI compatibility bridge for classic GoldSrc game shared libraries |
| `engine/runtime/` | Modular `Engine` orchestrator (`<= 1,350` lines/file) + `gsr_engine_ffi` C-ABI library wiring all subsystems |
| `shaders/` | GLSL 450/460 SPIR-V shaders (world, UI, mobile TBDR G-buffer, and `RayQuery` RT) paired with DX12 HLSL/DXIL and Metal MSL |
| `platform/desktop/` | Modular Windows (Win32), macOS (Cocoa/Metal), & Linux (X11) desktop hosts and `--dedicated` headless server runner |
| `platform/windows/launcher/` | Standalone Rust `eframe`/`egui` Windows launcher (`goldsrc_launcher.exe`) + `F4` AI Debug Studio using `gsr_engine_ffi` |
| `platform/android/` | Android Gradle + `#11151B` Jetpack Compose + Direct VGUI2 Touch + Gyro + NDK `arm64-v8a` Vulkan & SAF project |
| `tools/` | Self-hostable `gsr_relay` Master/STUN/`RelayForward` UDP daemon, `preflight.py`, `check_ffi_abi.py`, `bump_version.py`, `gsr_upscale_pack.py`, and the `gsr_qa_worker` engine for `goldsrc-gym` |
| `docs/` | Central [Documentation Hub](docs/README.md), compatibility matrix, roadmap, subsystem specs, historical archive, and release playbooks |
| `tests/` | Parallel CTest domain suites (`core_formats`, `world_physics`, `multiplayer_ui`, `ai_bots`, `qa_session` + `gsr_test_game`) verified under Release & `ASan/UBSan` |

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
# Run static preflight (FFI ABI, RHI isolation, <= 1,350-line cap) & configure Release build
python3 tools/preflight.py --clippy
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGSR_ENABLE_VULKAN=ON

# Build engine, FFI library, relay & unit tests
cmake --build build --parallel

# Run all 5 parallel CTest suites
ctest --test-dir build --output-on-failure --parallel

# Run the desktop engine (point to your Half-Life /valve/ folder via Main Menu or --base)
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

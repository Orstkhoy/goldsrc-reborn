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

[Playability Status](#current-playability-status-early-alpha) · [Downloads](#downloads) · [What's New in v0.9.6.2](#whats-new-in-v0961--gameplay-hotfix) · [Features](#feature-highlights) · [Controls](#controls) · [Architecture](#architecture) · [Building](#building) · [Compatibility](docs/COMPATIBILITY.md) · [Roadmap](docs/ROADMAP.md)

</div>

> **Goal:** Run classic GoldSrc games and mods (Half-Life 1, Counter-Strike 1.6, community mods) at locked **120+ FPS** across **Windows**, **macOS (Apple Silicon)**, **Linux**, and **Android** — powered by a clean, backend-agnostic C++20 RHI with native **Vulkan**, **DirectX 12**, and **Apple Metal** backends.

---

## Current Playability Status (Early Alpha)

> **Public Alpha Notice:** GoldSrc Reborn is in active early development. Many core engine systems work, **but it is not yet a complete replacement for playing through the full Half-Life 1 campaign.** Testers are welcome — press **`F10`** in-game or open the **Bug Report** tab in the Launcher to submit bugs with automatic map/coordinate diagnostics.

| Mode / Game | Status | Reality Check |
| --- | --- | --- |
| **Half-Life 1 Campaign (`c0a0`–`c5a1`)** | 🔴 **Not Playable** | Early intro maps (`c0a0`–`c1a0e`) load and are actively being fixed, but scripted sequences, triggers, and later chapters are incomplete — you cannot play through the campaign yet. |
| **Half-Life 1 Deathmatch (`crossfire`, etc.)** | 🟡 **Partially Playable** | Maps, movement, weapons, projectiles, FFA hitscan bot combat, HL1 gunfire/pain audio, spawnpoint rotation, and MP5 AR grenade ammo work (`v0.9.6.2`); broader map/weapon parity is ongoing. |
| **Counter-Strike 1.6 (Offline Bots / Surf)** | 🟢 **Mostly Playable (Alpha)** | Buy menu, C4/hostages, bots, 100 Hz surf physics, spectator mode, and authentic HUD (`cl_hitmarker 0`) work; minor gameplay polish ongoing. |
| **Multiplayer (LAN / Online / Friends)** | 🟡 **Partially Playable (Experimental)** | Create Server, Server Browser, Friends, and UDP networking are implemented, but still need broader playtesting and bugfixes. |
| **Half-Life: Hazard Course (`t0a0`)** | 🟡 **Partially Playable** | Movement, long-jump, ladders, and water work; some scripted prompts are still WIP. |
| **Custom GoldSrc Mods (`liblist.gam`)** | 🟡 **Experimental** | Auto-discovered by the Launcher; BSP/WAD/MDL assets load, mod-specific DLL logic varies. |

See the full breakdown in [**`docs/COMPATIBILITY.md`**](docs/COMPATIBILITY.md) or check open issues on [**GitHub Issues**](https://github.com/Orstkhoy/goldsrc-reborn/issues).

---

## Downloads

Prebuilt binaries for every release are published automatically on [**GitHub Releases**](https://github.com/Orstkhoy/goldsrc-reborn/releases):

| Platform | Package | Quick Start |
| --- | --- | --- |
| **Android (`arm64-v8a`)** | `goldsrc-reborn-v0.9.6.2-android-arm64-v8a.apk` | Install on Android 8.0+ (Vulkan 1.1+) and pick your Half-Life `/valve/` folder via Storage Access Framework |
| **Windows x64** | `goldsrc-reborn-v0.9.6.2-windows-x64.zip` | Unzip and run `goldsrc_reborn.exe` — switch **DirectX 12 / Vulkan** in **Settings → Graphics Settings** |
| **Linux x64** | `goldsrc-reborn-v0.9.6.2-linux-x64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` |
| **macOS (`arm64` Metal)** | `goldsrc-reborn-v0.9.6.2-macos-arm64.tar.gz` | Extract and run `./goldsrc_reborn --base=/path/to/Half-Life/valve` (Metal default; switchable in Graphics Settings) |

*(Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not bundled. Bring your own `/valve/` folder.)*

---

## What's New in `v0.9.6.2` — Gameplay Hotfix

Fixes all **5 gameplay bug reports** (`#1`–`#5`) from `v0.9.6` across Half-Life 1 Deathmatch (`crossfire`) and Counter-Strike 1.6 (`cs_assault`):

- **Fixed HL1 Deathmatch Hitscan Bot Kills, Damage Feedback & Gunfire Audio (`#1`):** Enabled hitscan bullet detection against offline bots in Half-Life 1 Deathmatch (previously only explosives could kill them), added Free-For-All bot combat with authentic `/valve/sound/` weapon, reload, and pain/death audio fallbacks, and emitted audible hit feedback on non-lethal shots.
- **Fixed Player & Bot Spawnpoint Rotation (`#2`):** Player respawns and individual bot respawns (every 3 seconds in HL1 Deathmatch) now rotate across `info_player_deathmatch` spawn points—avoiding the previous spot and nearby bots—instead of always respawning at the exact same coordinates.
- **Removed Stray Barney on `crossfire` (`#3`):** Respected GoldSrc `SF_NOTDEATHMATCH` (`spawnflags & 2048`) and suppressed `monster_*` NPCs on Deathmatch maps by default (`mp_allowmonsters 0`), preventing `monster_barney` from spawning on `crossfire`.
- **Fixed MP5 9mm AR Grenade Ammo Pickups (`#4`):** Mapped `ammo_argrenades` / `ammo_mp5grenades` to a dedicated `Mp5GrenadeAmmo` pickup so picking up AR grenade ammo properly refills the MP5's underbarrel grenade launcher (`+2`, up to `10`) instead of adding hand grenades.
- **Removed Non-Vanilla CS 1.6 Crosshair Hit/Kill Indicator (`#5`):** Disabled the crosshair hitmarker by default (`cl_hitmarker 0`) to match authentic Counter-Strike 1.6 and Half-Life 1 HUD behavior.

## What's New in `v0.9.6` — Modern Launcher Redesign, Friends Tab, Bug Reporter & Window Title Fix

- **Complete Modern Launcher Redesign (4-Tab Dark-Slate Desktop UI):** Replaced the old floating text box and blocky 8×8 pixel font with a full-window modern dark-slate launcher rendered with a crisp **512×256 smooth anti-aliased stroke font**, left navigation sidebar (**Library**, **Friends**, **Graphics**, **Bug Report**), game hero banner, 3-column installed game cards with per-game accents, and **removed `Bundled Test Chamber`** from the launcher.
- **Clean Modern Friends Tab in the Launcher:** Displays your local identity card (`Player#XXXX`) with one-click **Copy Tag**, an inline **+ Add Friend / Invite Code** bar (`Name#XXXX` or `GSR-XXXX-XXXX-XXXXX`), incoming friend request cards (**Accept** / **Decline**), and sleek horizontal friend cards with colored live presence dots (**Online** / **In Game** / **In Menu** / **Offline**) and **Join** / **Invite** / **Remove** pills.
- **Integrated Dark-Slate Graphics Tab & Steam Auto-Detection:** Graphics Settings now live cleanly inside the Launcher's 2-column dark-slate cards (no more jumping into a neon-green debug box) with a one-click **Reset Engine Graphics** button, and the launcher automatically detects standard Steam Half-Life installations (`libraryfolders.vdf` + `steamapps/common/Half-Life`) on Windows, Linux, and macOS.
- **In-App & In-Game (`F10`) Bug Reporter + GitHub Issue Forms:** Press **`F10`** in-game, use **Pause Menu → Report a Bug**, or open the Launcher's **Bug Report** tab to save a complete diagnostic file (`bug_reports/gsr_bug_<map>_<timestamp>.txt` with exact `setpos` coordinates, active RHI backend, resolution, CVars, and console log), copy Markdown system info to the clipboard, or open a **pre-filled GitHub Bug Report** in your browser. Added structured `.github/ISSUE_TEMPLATE/` YAML forms, PR template, `docs/COMPATIBILITY.md`, and `CONTRIBUTING.md`.
- **Fixed Window Title Bar Backend Mismatch:** Removed the hardcoded `[Vulkan]` title text on Win32 and X11—the window title bar now always displays the real active GPU backend (`[DirectX 12]`, `[Vulkan]`, or `[Metal]`) and shows `GoldSrc Reborn v0.9.6 [<Backend>] - Launcher` while in the launcher.

## What's New in `v0.9.5` — Neutral Launcher, Split Configs, Mouse Scaling Fix & 16 HL1/CS 1.6 Fixes

- **Neutral GoldSrc Reborn Launcher & Game-Native UI Takeover:** Starts in a clean, game-agnostic launcher that auto-discovers all installed GoldSrc games/mods (`valve`, `cstrike`, `gearbox`, `bshift`, `tfc`, and custom `liblist.gam` mods), lets you configure **Graphics Settings** directly from the launcher, and hands off seamlessly to each game's native `BackgroundLayout.txt` / `GameMenu.res` / `ClientScheme.res` / `sprites/hud.txt` UI — with a clean **Change Game** button to return to the launcher anytime.
- **Two-Layer Settings Isolation:** Engine-wide video, audio, and renderer settings are stored in `gsr_engine.cfg` (with automatic migration from legacy `gsr_settings.cfg`), while per-game bindings, sensitivity, FOV, and mod CVars live separately in `<mod>/gsr_config.cfg`.
- **Fullscreen & Resolution Mouse Cursor Fix:** Maps Win32 and X11 client cursor coordinates into the active HUD render resolution (`hud_w / client_w`, `hud_h / client_h`) and updates HUD extents immediately on `Engine::resize`, so menu clicks hit the exact button under your cursor at every resolution in both Fullscreen and Windowed modes.
- **High-FPS Physics Parity (100 Hz Fixed-Step):** `PlayerMove` now runs a fixed **100 Hz (`0.01s`)** GoldSrc physics accumulator with smooth visual eye interpolation and jump-edge latching, ensuring identical jump height, air acceleration, friction, and surfing at 30, 100, 300, or 2000+ FPS.
- **HL1 Campaign (`c0a0`–`c1a0e`) & NPC Fixes:** Fixed `c0a0` tram orientation (`func_tracktrain` `-X` front convention so the door faces the platform), kept `item_suit` on its pedestal, wired `multisource` HEV suit check so Barney lets you through in `c1a0`, added eye scanner locked/access sounds, fixed `c1a0b` `func_plat` trigger pad and `c1a0e` `func_button` travel/direction animation, fixed `c1a0c` crystal cart `SF_TRIGGER_NOCLIENTS`/`SF_TRIGGER_PUSHABLES` triggers, added solid player-vs-NPC hull collisions, added `MDL v10` `body` bodygroup selection so scientists render all 4 heads (`Walter`, `Einstein`, `Luther`, `Slick`), and enabled walking leg animations for moving NPCs.
- **Authentic Movement Audio, Sprite Weapon Bucket HUD & CS 1.6 Spectator:** Replaced synthetic jump/land placeholders with authentic 4-variant GoldSrc `player/pl_step1..4.wav`, `pl_ladder1..4.wav`, `pl_wade1..4.wav`, `pl_splash1..2.wav`, and `pl_fallpain1/3.wav`; upgraded the weapon selection bar to render original `sprites/hud.txt` / `640hud*.spr` weapon icons and ammo bars for both HL1 and CS 1.6; and added a full CS 1.6 Spectator mode with **First-Person**, **Third-Person Chase Cam** (wall-clamped orbit), and **Free Look** (`Space` cycles mode, `LMB`/`RMB` cycles alive players/bots).

## What's New in `v0.9.4` — Major CS 1.6 & HL1 QA Bugfix Pass

Fixes all **13 gameplay, rendering, campaign, and UI bugs** reported across Counter-Strike 1.6 (`surf_ski_2`) and Half-Life 1 (`crossfire`, `c0a0`, `c1a0`):

- **CS 1.6 Surf & Teleporters:** Added `info_target` / `misc_teleporter_dest` destination support, applied destination yaw on teleport, lowered cooldown to `0.15s`, and added swept previous-to-current player hull AABB overlap so fast surf players never tunnel through thin `trigger_teleport` brushes (e.g. `surf_ski_2`).
- **MDL Chrome Shading & Weapon Visuals:** Implemented authentic GoldSrc `STUDIO_NF_CHROME` (`0x0002`) sphere-mapped UV generation so the `.357` Python barrel and HEV grenade gloves render with proper metallic sheen instead of solid black, and removed the legacy 2D orange placeholder muzzle-flash square.
- **HL1 Projectiles, Respawn & Deathmatch Bots:** Fixed `rpgrocket.mdl` and `crossbow_bolt.mdl` orientation so rockets and bolts fly nose-first; kept projectiles ticking after player death and refreshed the dynamic texture atlas + cleared stale trails/viewmodel cache on respawn; blocked bots from spawning in HL1 singleplayer campaign chapters (`c0a*`–`c5a*`, `t0a*`) while enabling full bot AI, combat, explosion splash damage, and auto-respawn in HL1 Deathmatch (`crossfire`).
- **HL1 Campaign (`c0a0` / `c1a0`) & Grounding:** Added `DROP_TO_FLOOR` grounding for world pickups and standing NPCs so items and scientists never float; fixed `path_track` `message` ("Fire on Pass") firing and auto-opening of blast doors ahead of moving `func_tracktrain` trams in `c0a0`; fixed `scripted_sequence` arrival/completion + stuck recovery so Barney reliably opens the `c0a0e`/`c1a0` tram door; preserved `scripted_sequence` idle pose/yaw so sitting NPCs (Barney at the `c1a0` reception desk) stay seated instead of rotating through desks.
- **UI & Display Fixes:** Wired `Leave Game` / `Disconnect` (and console `disconnect`) to cleanly unload the active map back to the main menu, and fixed fullscreen resolution switching so changing `r_width x r_height` in Graphics Settings resizes the render surface in Fullscreen mode too.

## What's New in `v0.9.3` — Classic CS 1.6 Create Server, Server Browser & Friends

> **Notice on DLSS 5:** Experimental NVIDIA Streamline / DLSS 5 support has been **temporarily removed** in `v0.9.3` so DirectX 12 stays lean, fast, and rock-solid while we focus on core multiplayer, classic CS 1.6 UI, and stability. We plan to revisit DLSS / neural rendering in a later update.

- **Classic CS 1.6 Tabbed "Create Server" Dialog (`VGUI2`):** Full authentic olive-drab VGUI2 modal with **`Server`**, **`Game`**, and **`CPU Player Options`** tabs — map dropdown (`< Random Map >` + all discovered `.bsp` maps), quick bot toggle (`Include CPU players`), bot count (`0–31`), 4 difficulty levels (`Easy`/`Normal`/`Hard`/`Expert`), `hostname`/`sv_password`/`sv_lan`, CS 1.6 match rules (`mp_timelimit`, `mp_winlimit`, `mp_roundtime`, `mp_freezetime`, `mp_startmoney`, `mp_friendlyfire`), and bot weapon/behavior controls.
- **Classic CS 1.6 5-Tab "Find Servers" Server Browser:** **`Internet`**, **`Favorites`**, **`History`**, **`LAN`**, and **`Friends`** tabs with 6 sortable columns (`PW`, `Servers`, `Game`, `Players` + bot count, `Map`, color-coded `Latency`), map/latency/not-full/has-players/no-password filters, persistent `gsr_favorites.json` & `gsr_history.json`, direct Add-by-IP & password popups, and classic Valve/GoldSrc `0x31` + `gsr_relay` master server querying.
- **Finalized Friends, Presence & Invite System:** Persistent local player identity (`Player#XXXX` in `gsr_identity.json`) and friend graph (`gsr_friends.json`), in-game **`Friends`** VGUI2 window (live presence dots, requests, one-click Invite / Join, clipboard-copied `GSR-XXXX-XXXX-XXXXX` codes & `goldsrc-reborn://join/` deep links), short-lived signed invite tokens bypassing `sv_password`, and non-intrusive live **Lobby Invite toast** (`F1` Accept / `F2` Decline).
- **Self-Hostable `gsr_relay` Server (`tools/gsr_relay.cpp`):** Zero-dependency C++20 UDP server combining Master Server heartbeats/queries, Friends presence/invite signaling, and STUN / UDP hole-punching (`sv_master` / `sv_relay`).

## What's New in `v0.9.2` — NVIDIA DLSS 5 (3D-Guided Neural Rendering) Support via Streamline (Windows DirectX 12)

- **Native Streamline DLSS 5 (`kFeatureDLSS_NR`) Runtime Bridge:** Dynamically loads NVIDIA-signed `sl.interposer.dll`, `sl.common.dll`, `sl.dlss_nr.dll`, and `nvngx_dlssnr.dll` (placed by the user in `<game_dir>/streamline/` or next to `goldsrc_reborn.exe` — zero proprietary binaries bundled; keep `sl.interposer.dll` + `sl.common.dll` ABI-matched with `sl.dlss_nr.dll`, e.g., 2.12.x/2.13.x together or 2.14.x together) on Windows DirectX 12, querying `slIsFeatureSupported(kFeatureDLSS_NR)` and falling back cleanly when absent or on non-RTX 50-series hardware.
- **Pre-UI Offscreen Scene + Per-Pixel Motion Vector Pipeline (`Dx12Device`):** When DLSS 5 is active, `Dx12Device` renders all 3D passes (world, skybox, entities, sprites, decals, viewmodel) to an offscreen `R8G8B8A8_UNORM` scene buffer + `R32_TYPELESS`/`R32_FLOAT` readable depth buffer, runs a fullscreen HLSL depth-reprojection pass to generate exact `R16G16_FLOAT` screen-space motion vectors (`clipToPrevClip`), evaluates `slEvaluateFeature(kFeatureDLSS_NR)`, copies the uplifted frame to the swapchain, and composites crisp native-resolution 2D HUD & VGUI2 menus on top (with automatic temporal resets on map loads and window resizes).
- **In-Settings Toggle (`r_dlss5`) & Live Status:** Added **`DLSS 5 (NEURAL)`** to **Settings → `GRAPHICS SETTINGS...`** (persisted in `gsr_settings.cfg`) showing real-time readiness (`ON (ACTIVE)`, `OFF (READY)`, `SWITCH TO DX12`, or missing DLL diagnostics) plus a `[DLSS5]` badge in `net_graph` and `r_speeds 1`.

### Previous Release (`v0.9.1` — In-Settings Renderer Backend Selector (DirectX 12 / Vulkan / Metal))

- **Switchable Renderer in Graphics Settings (`Settings → GRAPHICS SETTINGS...`):** Added a **`RENDERER`** toggle at the top of Graphics Settings so you can switch between **`AUTO`**, **`DIRECTX 12`**, and **`VULKAN`** on Windows (and **`AUTO`** / **`METAL`** / **`VULKAN`** on macOS) directly from the in-game menu without needing command-line flags.
- **Persistent Startup Config (`r_backend` in `gsr_settings.cfg`):** Selecting a renderer immediately saves `r_backend` (`auto`, `dx12`, `vulkan`, or `metal`) to `gsr_settings.cfg` and displays `(RESTART)` when a restart is required to apply the newly chosen API. On next launch, `gsr_settings.cfg` is read before RHI initialization (while explicit `--rhi=` / `--backend=` CLI flags still override for a single session).
- **Live Active Backend Badge:** The Main Menu subtitle now dynamically displays the active GPU backend (`[DIRECTX 12]`, `[VULKAN]`, or `[METAL]`) alongside `net_graph` and `r_speeds 1`.

### Previous Release (`v0.9.0` — Native DirectX 12 & Metal RHI Backends, Unified-Memory Performance, `cl_showfps`, `net_graph 0..3` & Resolution Switching)

- **Native DirectX 12 Backend (`--rhi=dx12`, Windows x64):** Full `gsr::rhi::Device` implementation (`Dx12Device`) using DXGI 1.6 flip-model swapchain (`ALLOW_TEARING` for uncapped FPS), shader-visible SRV/sampler descriptor heaps with live Linear/Nearest + 1×–16× Anisotropy, and embedded HLSL shaders (`D3DCompile`) covering BSP world + lightmaps + flashlight, translucent/additive brushes, 6-sided skybox, animated dynamic entities/bots, cleared-depth 3D viewmodels, sprites/decals, and multi-texture 2D VGUI2/HUD.
- **Native Apple Metal Backend & macOS App (`--rhi=metal`, macOS Apple Silicon):** Full Objective-C++ `gsr::rhi::Device` implementation (`MetalDevice`) with `CAMetalLayer`, triple-buffered rendering, GPU mipmap generation (`MTLBlitCommandEncoder`), live sampler switching, embedded MSL shader library, native Cocoa windowing (`main_macos.mm`), and automated macOS arm64 CI & Release packages.
- **Unified-Memory Fast Path & Smart Batch Merging:** Vulkan now detects `DEVICE_LOCAL | HOST_VISIBLE` unified/ReBAR VRAM (Android Adreno/Mali, Intel/AMD iGPUs, Resizable-BAR GPUs) for zero-staging direct world updates, and dynamic entity batch merging skips sorting/compaction whenever all visible entities already use distinct textures.
- **Authentic `cl_showfps 1` & Fixed `net_graph 0..3`:** Added classic top-left color-coded `cl_showfps 1` FPS counter and fixed `net_graph` to work both **offline and online** across all 3 modes (`net_graph 1` compact text + live 64-frame colored bar graph, `net_graph 2` detailed graph with 60/120 FPS reference lines + 3-line telemetry, `net_graph 3` classic compact text-only readout) with active RHI backend (`vulkan`/`dx12`/`metal`) displayed in both `net_graph` and `r_speeds 1`.
- **Live Desktop Resolution Switching (`r_width`, `r_height` & Graphics Settings):** Added 8 standard resolution presets (`800×600` through `3840×2160`) in **Settings → `GRAPHICS SETTINGS...`** (plus live `r_width`/`r_height` console sync, `cl_showfps`, `net_graph`, and `r_speeds` toggles), persisted automatically to `gsr_settings.cfg`.

### Previous Release (`v0.8.21` — Major Performance & Optimization Pass (Vulkan, Skinning, Bot AI & Frame Loop))

- **Batched Vulkan Texture Uploads & Hardware Mipmaps:** Replaced per-texture synchronous `vkQueueWaitIdle` stalls with a batched staging uploader (`create_texture_images_batch`, up to 64 MB per single command buffer submission) and automatic GPU `vkCmdBlitImage` mipmap chains (`minLod = 0`, `maxLod = VK_LOD_CLAMP_NONE`) for world, bot, weapon, and viewmodel textures — dramatically speeding up map loads and boosting texture cache locality on Adreno/Mali mobile GPUs.
- **`DEVICE_LOCAL` VRAM World Buffers:** Moved BSP static world vertex and index buffers into `VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT` VRAM with race-free per-frame staging uploads for dynamic PVS index updates and animated brush/studio slices.
- **Frustum Culling, Cached Sequences & Dynamic Batch Merging:** Bots, hostages, and dropped weapons outside the camera view frustum now skip skeletal skinning and vertex emission completely; `.mdl` animation sequence IDs are pre-cached once on load (zero per-frame string scanning); and dynamic entity draw batches sharing the same texture are automatically merged to collapse Vulkan draw calls and descriptor binds.
- **Zero-Allocation MDL10 Skinning, A\* Pathfinding & Frame Loop:** Replaced per-call heap allocations in `evaluate_mdl10_pose` with a 128-bone stack buffer (`std::array<BoneTransform, 128>`), promoted A\* pathfinding buffers (`nav_g_score_`, `nav_came_from_`, `nav_closed_`, `nav_open_`) and PVS/HUD upload buffers to persistent scratch storage, and staggered bot LOS scans (~13 Hz round-robin with fast squared-distance early-out and instant wake on damage or gunfire) + throttled A\* re-pathing for smooth frame pacing with high bot counts.
- **Live Renderer Profiler (`r_speeds 1`):** Added `rhi::FrameStats` and the classic `r_speeds` CVar to display live smoothed CPU frame time (`ms`), draw calls (world + dynamic), triangle count, and frustum-culled entity count directly on the HUD.

### Previous Release (`v0.8.20` — Dedicated Bot Models & Tactical AI, Graphics Settings & Desktop Fullscreen)

- **Authentic Animated CS 1.6 Bot & Hostage Models + Held Weapons:** Replaced blocky placeholder bot boxes with real skeletal-animated GoldSrc `.mdl` player models (`urban`, `gsg9`, `sas`, `gign` for Counter-Terrorists; `terror`, `leet`, `arctic`, `guerilla` for Terrorists) and hostage models (`hostage.mdl` / `scientist.mdl`), complete with automatic floor alignment, full animation state transitions (`Idle`, `Run`, `Crouch`, `Shoot`, `Reload`, `Plant`, `Defuse`, and `Dead` corpse animations held for 3.5s), and each living bot holding its real equipped `models/w_*.mdl` weapon (or `w_c4.mdl` while planting).
- **BSP NavGraph A* Pathfinding & Tactical Bot Behaviour:** Added automatic BSP walkable navigation graph generation (`build_nav_graph`, flood-fill up to 384 nodes with stair step-up validation) and A* pathfinding (`find_nav_path`) so bots route around walls, corridors, bombsites, and hostage zones cleanly instead of walking into obstacles. Upgraded combat AI with difficulty-tuned reaction times (`Easy`–`Expert`), realistic magazine tracking & 2.1s reload cycles (`items/9mmclip1.wav`), controlled 3–5 shot rifle bursts, lateral combat strafing with collision checks, tactical crouching (+18% accuracy), strategic HE/Flashbang throws, gunfire sound awareness (`alert_sound`), and team CS radio callouts (`enemys`, `fireinhole`, `ct_inpos`, `stormfront`).
- **Desktop Fullscreen Toggle (Windows & Linux):** Added instant borderless fullscreen support on Windows (Win32 `WS_POPUP` monitor-aware sizing + `ClipCursor` preservation) and Linux (X11 EWMH `_NET_WM_STATE_FULLSCREEN`), controllable anytime via **`F11`**, **`Alt+Enter`**, console (`r_fullscreen 0`/`1`), or the new **Graphics Settings** menu.
- **Live Graphics Settings Menu & Persisted Config (`gsr_settings.cfg`):** Added a dedicated **Settings → `GRAPHICS SETTINGS...`** page on desktop (and matching graphics options in Android **Options**) with live Vulkan sampler switching (no map reload required!): **Display Mode** (`r_fullscreen`), **VSync** (`gl_vsync`), **FPS Cap** (`fps_max`), **Field of View** (`default_fov`), **Texture Filtering** (`r_texture_filter`: Linear vs Retro Nearest), **Anisotropic Filtering** (`r_anisotropy`: 1x–16x), **Overbright Lighting** (`r_overbright`), **Dynamic Lights** (`r_dynamic`), **Fullbright Mode** (`r_fullbright`), **Viewmodel Hand** (`cl_righthand`), and **Viewmodel FOV** (`vm_fov`), saved automatically to `gsr_settings.cfg`.

### Previous Release (`v0.8.19` — Full-Codebase Audit Fixes, Radar/HUD, Bots, Vulkan Shaders, Voice & Android Controls)

- **Counter-Strike 1.6 Gameplay & Bot AI Overhaul:** Fixed CT bots getting stuck on walls en route to planted C4 (lateral detour routing + alternating corner steering), preserved C4 on `bot_kick`/`bot_kill`/`bot_quota` reductions, taught T bots to pick up dropped C4, floor-snapped bot-dropped gear, unified the dual C4 timers so detonation always triggers VFX/damage, fixed hostage-map timeouts awarding Terrorist wins, fixed hostage gravity/escort/reward rules, eliminated the infinite-ammo drop/pickup exploit, fixed wall-clipping grenades and HE friendly-fire/LOS rules, enforced CS 1.6 armor penetration + Helmet math, blocked firing during freeze time/defusal, fixed Spectator mode & `cs_team` slaying, and fixed Buy Menu / console `buy` loopholes (`$350` Helmet upgrade, slot-specific ammo refills, buyzone enforcement).
- **CS 1.6 Radar, Flashbang, Scoreboard & HUD Fixes:** Fixed CS radar blip orientation (90° CCW & inverted yaw bug) and removed the fake static C4 fallback dot; moved flashbang whiteout to draw *on top* of sniper scope, crosshair, radar, and HUD; added Spectator HUD banners and CS scoreboard Spectator rows; fixed right-edge `$16000` cash/ammo clipping, console text wrapping/truncation, and overlapping menus.
- **Vulkan Renderer, Shaders & Asset Formats:** Raised dynamic entity (`262K` verts), decal (`256` quads), and sprite (`8K` verts) caps; respected alpha/additive blend modes on dynamic entities & viewmodels; fixed `{` alpha-masked fences/grates/ladders to receive lightmaps instead of rendering fullbright; added animated water UV warp & flashlight support to `bsp_translucent.frag`; eliminated bright blue chroma-key fringes on WAD3/MDL/SPR alpha-masked textures; fixed additive SPR double-attenuation, legacy 32-bpp TGAs, `"angles"` parsing, and VGUI2 `ClientScheme.res` / `BackgroundLayout.txt` / platform conditionals.
- **Half-Life 1 & Physics Polish:** Added wall LOS occlusion to HL1 explosions (RPG, M203, Hand Grenade), fixed C4 viewmodel animation & USP/M4A1 silencer sounds, fixed bolt-action sniper unscoping and HL1 `.357` Magnum zoom, smoothed ladder pitch & ground crouch camera transitions, added water-jump ledge mantling, unstuck nudging, NPC stair step-up, `func_rotating` 360° wrap fix, and `SF_DOOR_START_OPEN` on rotating doors.
- **Multiplayer, Multi-Speaker Voice & Audio:** Fixed delta-snapshot baseline desyncs, passworded server `challenge == 0` bypass, gunfire direction quantization, high-FPS `UserCmd` flooding, listen/dedicated server map changes, and dead-player voice muting; upgraded `AudioEngine` to 8-channel per-speaker voice mixing with continuous-phase resampling (no 50 Hz clicks), 3D-weighted voice stealing, and Android AAudio disconnect auto-recovery.
- **Windows, Linux & Android Platform Fixes:** Fixed Win32/X11 mouse/keyboard suppression during Buy/Team/Chat overlays, chat `'y'`/`'u'` character leak, Team Menu `Enter` selection, WinMM/X11/Android mic & PTT lifecycle leaks, Android `ALT` (Alt-Fire) + `WALK` touch buttons, `VIEWMODEL HAND` Android option, multi-touch fire-aim tracking, CS player model SAF preloading, and C-ABI compat bridge fixes.

### Previous Release (`v0.8.18` — Playtest Bugfixes, Real World Models, Explosions & Viewmodel Handedness)

- **Right-Handed CS 1.6 Viewmodels & `cl_righthand` Toggle:** CS 1.6 viewmodels now render **right-handed by default** (`cl_righthand 1`), with live X-axis mirroring + triangle-winding preservation so you can switch between Right and Left hand anytime via console (`cl_righthand 0`/`1`) or the **Options → `VIEWMODEL HAND`** menu.
- **Authentic C4 Bomb Planting, Detonation & World Model:** Planting C4 now immediately removes `weapon_c4` from your hands and switches to your next weapon, freezes movement during the 3.2s plant animation, renders the real textured `models/w_c4.mdl` snapped cleanly to the floor with a blinking red LED, keeps the C4 countdown ticking even if you die, and detonates with a massive multi-layer 3D fireball/shockwave and authentic lethal CS 1.6 blast damage (`1750u` radius, Gaussian falloff).
- **Real `.mdl` World Models & Floor-Snapped Dropped Items:** Dropped weapons, planted C4, thrown CS grenades (`w_hegrenade.mdl`, `w_flashbang.mdl`, `w_smokegrenade.mdl`), HL1 RPG rockets (`rpgrocket.mdl`), HL1 grenades (`w_grenade.mdl`), and crossbow bolts now load and render their real textured `.mdl` world models (with detailed 3D silhouette fallbacks when assets are absent) via mixed-texture Vulkan Pass 1.5 batches, snapped cleanly onto floor geometry.
- **HL1 & CS 3D Explosions, RPG Trails & Translucent Smoke:** Added animated 3D fireball + shockwave + rising smoke-puff explosion FX for HL1 RPG rockets, M203 grenades, HL1 hand grenades, CS HE grenades, and CS C4, plus live RPG exhaust smoke trails and translucent billowing CS smoke clouds (replacing the opaque smoke box).
- **Authentic Jump Physics (No Auto-BHop by Default):** Fixed holding `Space` continuously chaining bunnyhops — jumping is now edge-triggered by default (`sv_autobunnyhopping 0`), with an opt-in `sv_autobunnyhopping 1` CVar and **Options → `AUTO BHOP`** toggle for surf/bhop servers.
- **Team-Change Death, Buy Zone Enforcement & Bot Polish:** Switching teams (`M` / `jointeam`) while alive now properly kills your player and drops C4; `func_buyzone` and `mp_buytime` are now enforced across the Buy Menu and `buy`/`buyammo`/`autobuy`/`rebuy` commands (with `mp_buyanywhere 1` override); CS flashbangs hold peak whiteout before smoothly fading; and offline bots emit spatial footsteps while moving.

### Previous Release (`v0.8.17` — Offline CS Bots, Bomb Plant/Defuse, Hostage Rescue, Grenades & Voice Chat)

- **Offline Counter-Strike 1.6 Bots (`CsMatchSystem`):** Full clean-room offline bot AI with 4 difficulty tiers (`bot_difficulty 0..3`: Easy, Normal, Hard, Expert), team auto-balancing (`bot_quota`, `bot_add`, `bot_add_t`, `bot_add_ct`, `bot_kick`, `bot_kill`, `bot_knives_only`, `bot_pistols_only`, `bot_stop`, `bot_freeze`), round-start economy buying, objective navigation (planting/defusing C4, escorting/guarding hostages), line-of-sight combat with head/body hitboxes, killfeed & CT/T scoreboard integration, and Host Server menu + Android `BOTS` quick-toggle support.
- **Bomb Planting & Defusal (`de_*`):** Parses `func_bomb_target` volumes directly from BSP maps, gives Terrorists C4 in slot 5, plays 3.2s planting with a centered VGUI2 progress bar + flashing C4 HUD icon, accelerates C4 beeps until detonation (`mp_c4timer`), and supports CT defusal with `E` (10s without kit, 5s with Defuse Kit) plus classic radio announcements (`bombpl`, `bombdef`, `terwin`, `ctwin`).
- **Hostage Rescue (`cs_*`):** Parses `hostage_entity` and `func_hostage_rescue` zones; CTs press `E` to lead hostages to the rescue zone for `+$1000` each (winning the round when all living hostages are rescued), with HUD hostage counters and live blue radar blips.
- **Buy Zones, Dropped Weapons & CS Grenades:** Parses `func_buyzone` (with `mp_buyanywhere` override), physically drops weapons and C4 into the world (`G` / `drop` or on death) for walk-over pickup, and simulates HE Grenade splash damage, Flashbang view-angle whiteout, and Smoke Grenade clouds that block bot line of sight.
- **Multiplayer Voice Chat (IMA-ADPCM UDP + Live Mic Capture):** Added 16 kHz mono 4:1 IMA-ADPCM voice codec (`voice.hpp`), authoritative UDP server relay (`sv_voiceenable`, `sv_alltalk`, team-filtered or all-talk), resampled stereo voice mixing in `AudioEngine` (`voice_enable`, `voice_scale`), `K` Push-To-Talk with Windows WinMM live microphone capture, Android `MIC` hold-to-talk with `AudioRecord` capture, and bottom-right HUD speaker badges.
- **Live CS 1.6 Radar & Objective HUD:** Top-left yaw-rotated radar now plots live blips for teammates, hostages, and planted/dropped C4 alongside left-edge Buy Zone, flashing C4, Defuse Kit, and Hostage status indicators.

### Previous Release (`v0.8.16` — Auto-Audio, Authentic CS Movement, Raw Input & Android Mod Auto-Detect)

- **Automatic Gun & Mod Audio (`play_sound_auto`):** On-demand layered WAV loader and cache across `<mod>/sound/`, `/valve/sound/`, and Android SAF — fixes missing gunshots, silenced fire, reloads, knife hits, and MDL `5004` animation sounds in Half-Life 1, Counter-Strike 1.6, and third-party mods automatically.
- **Round Win/Loss Spawn Reset & CS 1.6 Economy:** Winning, losing, or expiring a round now cleanly teleports players back to team spawns (`info_player_start` CT / `info_player_deathmatch` T), snaps view angles, resets HP/freeze-time, preserves surviving weapons/armor, and awards authentic CS 1.6 win (`+$3250`) and loss-streak (`+$1400`–`+$3400`) cash.
- **Authentic Mod-Driven Movement & `.cfg` Auto-Loader:** Automatically executes `server.cfg` / `game.cfg` / `listenserver.cfg` from the mounted mod folder. Counter-Strike 1.6 now uses **no sprint** (`Shift` = Silent Walk at `52%` speed with silent footsteps), per-weapon max speeds (`210`–`260 ups`, `150 ups` zoomed), crouch scaling, landing stamina slowdown, and `mp_freezetime` movement lock, while Half-Life 1 preserves `320 ups` + Long Jump physics.
- **Complete CS 1.6 Console Commands & CVars:** Added `sv_restart` / `sv_restartround`, `mp_freezetime`, `mp_roundtime`, `mp_buytime`, `mp_c4timer`, `mp_startmoney`, `sv_gravity`, `sv_maxspeed`, `sv_accelerate`, `sv_airaccelerate`, `sv_friction`, `sv_cheats`, `buy`/`buyammo1`/`buyammo2`/`buyequip`/`rebuy`/`autobuy`, `chooseteam`/`jointeam`, `drop` (`G`), `lastinv` (`Q`), `slot1`–`slot5`, `kill`, `cl_crosshair_*`, `hud_fastswitch`, `exec`, `alias`, `bind`, and `impulse 101` (`$16,000` in CS).
- **PC Raw Input Mouse-Look Fix & HUD Polish:** Switched Win32 FPS mouse look to `WM_INPUT` Raw Input + `ClipCursor` (and filtered X11 warp spikes) to eliminate horizontal-turn flicker and vertical jitter; updated window titles to show the active mod and weapon, fixed CS 0 starting armor, and widened top weapon slot boxes.
- **Android Automatic Mod Detection & CS Touch Controls:** Android SAF now automatically indexes `liblist.gam`, `.cfg` files, `resource/`, `gfx/vgui/`, `sprites/`, `models/v_*.mdl`, and `sound/weapons/`, updates the launcher title/theme automatically, supports switching mods inside a parent Half-Life folder, and displays auto-toggled CS 1.6 touch controls (`BUY` + `1`–`8` keypad, `TEAM`, `DROP`, `Q`).

### Previous Release (`v0.8.15` — Original Half-Life 1 & Counter-Strike 1.6 UI)

- **Data-Driven Original VGUI2 & GoldSrc UI Loader (`vgui_resources.hpp`):** Always reads authentic UI files directly from your mounted `/valve/` (Half-Life 1) and `/cstrike/` (Counter-Strike 1.6) folders — including stitched `resource/BackgroundLayout.txt` + `resource/background/800_*_loading.tga` menu artwork, `resource/GameMenu.res` menu items and `#GameUI_*` tokens, `resource/ClientScheme.res` / `TrackerScheme.res` color schemes (CS 1.6 olive-green `#4C5844` vs. HL1 charcoal/amber), `sprites/hud.txt` + `640hud*.spr` / `radar640.spr` HUD sprite atlases, `gfx/vgui/*.tga` weapon previews, and `sound/UI/buttonrollover.wav` / `buttonclick.wav`.
- **Multi-Texture & Additive-Blend Vulkan 2D UI Pass:** Added 4 dedicated UI texture slots (`Font`, `Background`, `HudSprites`, `Preview`) plus an additive-blend HUD pipeline inside the single Vulkan render pass for authentic glowing `640hud*.spr` digits and icons on Android and Desktop.
- **Authentic Original Menus & In-Game HUDs:** Bottom-left `GameMenu.res` main menu over the stitched TGA background, beveled VGUI2 sub-dialogs and console (`~`), sprite-driven Health/HEV/Kevlar+Helmet/Ammo/`$` Cash/Round Timer HUD, CS 1.6 top-left Radar, full-vignette Sniper Scope, categorized **CS 1.6 VGUI2 Buy Menu (`B` + `1`–`8`)** with `gfx/vgui/*.tga` previews, **Team Select (`M`)**, and **CT/T Split Scoreboard (`TAB`)**.

### Previous Release (`v0.8.14`)

- **Universal GoldSrc Mod Auto-Loader (`liblist.gam` + Layered VFS):** Select `/cstrike/` (or `/gearbox/`, `/bshift/`, `/tfc/`, `/dod/`, or any custom mod folder) on Desktop or Android — the engine automatically parses `liblist.gam`, mounts `<mod>/` on top of `/valve/`, updates the game title/menus, and discovers all maps and weapons with zero manual config.
- **Data-Driven Weapons & Embedded MDL v10 Events (`mstudioevent_t`):** Replaces fixed HL1 slots for mods with `ModArsenal` + `discover_mod_weapons()`, reading `sprites/weapon_*.txt` and `models/v_*.mdl` sequences (`draw`, `idle`, `shoot`, `reload`, `add_silencer`, `detach_silencer`, `stab`) and firing authentic `5004` WAV reload/bolt/clip sound triggers baked inside each `.mdl`!
- **Authentic Counter-Strike 1.6 Gameplay Runtime:** Full 28-weapon CS 1.6 catalog (AK-47, M4A1, AWP, Deagle, USP, Glock-18, MP5, P90, FAMAS, Galil, Knife, HE/Flash/Smoke, C4) with USP/M4A1 attachable silencers, Glock/FAMAS 3-round burst, AWP/Scout/AUG/SG552 dual-stage scopes, dynamic expanding crosshair (`cl_dynamiccrosshair`), `cl_righthand`, `$` Buy Menu (`B` key), and Round/C4 timer (`CsRoundManager`).

### Previous Release (`v0.8.13`)

- **Upgraded Multiplayer Game Modes & Match Rules:** Full support for **Deathmatch**, **Team Deathmatch** (Red vs. Blue auto-balance, `mp_friendlyfire`, team scoring), and **Co-op**, plus `mp_fraglimit`, `mp_timelimit`, intermission winner banners, automatic `mp_mapcycle` rotation with `MapChange` broadcast, multi-spawn anti-telefrag selection (`info_player_deathmatch`/`info_player_coop`), and **Spectator mode** (`spectate`).
- **Combat Feedback, Projectiles & Netcode Polish:** Added networked projectile replication (`ProjectileEvent`), hitmarker HUD flash + audio confirmation (`HitConfirm`), a **16-snapshot `cl_interp` interpolation ring buffer** with smooth reconciliation blending, live **`net_graph 1`** telemetry overlay, **challenge-response + `sv_password`** handshake, and **RCON** (`rcon_password`, `rcon`, `kick`, `status`, `mp_restart`).
- **Upgraded Multiplayer UI & Chat:** Added **Host Server Lobby** menu (mode, frag/time limits, friendly fire, max players), in-game chat input bar (`Y` All Chat / `U` Team Chat), team-colored `TAB` scoreboard (`[RED]`/`[BLU]`/`[SPEC]`), and mode/lock badges in the LAN browser.
- **Friends & Invites Foundations (`v0.8.15+`):** Added architecture spec ([`docs/FRIENDS_AND_INVITES.md`](docs/FRIENDS_AND_INVITES.md)) and C++20 roots (`engine/net/include/gsr/net/friends.hpp` — `InviteCode` `GSR-XXXX-XXXX-XXXXX` codec + `IFriendService`/`LocalFriendService` + `invite_code`/`join_code` console commands).

### Previous Highlights (`v0.8.10` → `v0.8.12`)

Recent releases (`v0.8.10` → `v0.8.12`) focused on **full-codebase hardening**, **Hazard Course parity**, and **Half-Life 1 campaign reliability**:

- **Seamless Level Transitions (`c0a0` ↔ `c0a0a` Fix):** Exit-gated `trigger_changelevel` suppression + transition cooldown prevents bidirectional map ping-pong lag, with destination `changetarget` firing and cross-level `env_global` state persistence.
- **Authentic Tram & Platform Physics:** Jumping inside a moving `func_tracktrain` now inherits horizontal/vertical base velocity (`PlayerMove`), and `SV_PushMove`-style moving-solid push resolution keeps airborne players inside moving trams and elevators.
- **Hazard Course End-to-End Parity:**
  - `sound/sentences.txt` parser + sequential voice queue for Gina's hologram narration (`scripted_sentence`, `speaker`, triggered `ambient_generic` with looping stop handles).
  - Invulnerable `holo.mdl` / `monster_gman`, brush + NPC `env_render` visibility control, and `scripted_sequence` smooth walk/run + animation chaining.
  - `item_longjump` & `item_suit` pickups with authentic HL1 crouch+forward+jump Long Jump physics (`560` ups horizontal / `299.33` ups vertical).
  - Working cranks & bridges (`momentary_rot_button`, `momentary_door`, `func_rot_button`, rotated-hull `func_door_rotating` collision), Weapon Range targets (`button_target`, `trigger_counter`, `game_counter`, multi-input `multisource`), and elevators (`path_corner` `WAITFORTRIG`, `func_plat` toggle, `func_trackchange`).
- **Campaign Entities & FX:** `func_wall_toggle`, universal `killtarget`, `func_conveyor`, `trigger_push`, `trigger_gravity`, `func_rotating`, `func_pendulum`, `func_pushable` (gravity + trigger activation + breakable), `func_breakable` (`explodemagnitude` chain explosions), toggleable `trigger_hurt`, `env_explosion`/`env_shake`/`env_fade`/`env_beam`/`env_laser`/`env_spark`, `player_weaponstrip`, NPC death triggers, and missing campaign weapon/ammo pickups.
- **Engine Hardening (`v0.8.10`):** Full-codebase audit fixing memory/UB/bounds safety across BSP/WAD/MDL/SPR/TGA/WAV parsers, Vulkan RHI resource teardown, audio mixer lock discipline, and UDP netcode hardening (ASan + UBSan clean).

---

## Feature Highlights

| Subsystem | Capabilities |
| --- | --- |
| **Multi-API RHI Renderer** | Native **Vulkan 1.1+**, **DirectX 12** (with optional **NVIDIA Streamline DLSS 5** pre-UI + motion-vector pass), and **Apple Metal** backends switchable in-game (`r_backend`); BSP v30 geometry, overbright lightmaps, animated lightstyles, 6-sided TGA skyboxes, PVS + frustum culling, GPU mipmaps, `DEVICE_LOCAL` VRAM & unified-memory fast paths, live resolution & fullscreen switching, `cl_showfps`, `net_graph 0..3`, and `r_speeds 1` |
| **Models & Animation** | Native MDL v10 loader with RLE bone animation, SLERP interpolation, external `*t.mdl` texture models, and `*01.mdl`–`*08.mdl` sequence groups for first-person viewmodels (`v_*.mdl`), 3D world pickups (`w_*.mdl`), player models, and NPCs |
| **World & Physics** | GoldSrc `pm_shared`-style player movement (18u step-up, crouch Hull 3, water, ladders, Long Jump, tram base-velocity inheritance), exact BSP world & submodel clip hulls, `func_tracktrain` with HLSDK `wheels` lookahead, `func_train`, `func_plat`, `func_door`/`func_door_rotating`, `momentary_*`, `func_pushable`, `func_conveyor`, triggers, and `GSR_SAVE_V1` Save/Load |
| **Arsenal & Combat** | Full 10-weapon HL1 arsenal (Crowbar, 9mm, .357, SPAS-12, MP5, Hand Grenade, Crossbow, RPG, Tau Cannon/Gauss, Gluon Gun/Egon) with alt-fire (SPAS-12 double-barrel, M203 grenade, Gauss charged blast), toggleable HEV flashlight cone, and hostile/friendly NPC AI |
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
| `1`–`0` / Mouse Wheel | Select / Cycle Weapons |
| `E` | Use (buttons, cranks, chargers, friendly NPCs) |
| `F` | Toggle HEV Flashlight |
| `F6` / `F9` | Quick Save / Quick Load |
| `B` / `M` / `Q` / `G` | CS 1.6 Buy Menu (`1`–`8`, `0` back) / Team Select / Quick-Switch (`lastinv`) / Drop Weapon |
| `K` | Push-To-Talk Multiplayer Voice Chat (`+voicerecord`) |
| `F11` / `Alt+Enter` | Toggle Borderless Fullscreen (Windows & Linux) |
| `TAB` / `ESC` / `~` | Scoreboard (CT/T split in CS 1.6) / Main Menu / Developer Console |

**Useful Console Commands:** `map <name>`, `maps`, `r_backend auto|dx12|vulkan|metal`, `r_dlss5 0|1`, `r_width <px>`, `r_height <px>`, `r_fullscreen 0|1`, `cl_showfps 0|1`, `net_graph 0..3`, `r_speeds 0|1`, `bot_quota <n>`, `bot_difficulty 0..3`, `bot_add`, `bot_kick`, `sv_restart 1`, `sv_alltalk 0|1`, `voice_scale <f>`, `noclip`, `god`, `impulse 101`, `gl_vsync 0|1`, `fps_max <n>`, `fov <deg>`, `save <slot>`, `load <slot>`, `connect <ip:port>`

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
        Physics["BSP Clip-Hull Collision & PlayerMove (gsr_physics)"]
        Formats["Parsers: BSP30 · WAD3 · MDL10 · SPR2 · TGA · WAV"]
        AudioUI["3D Audio · 2D HUD/Menu · UDP Net · C-ABI Compat"]
    end

    subgraph RHI["Thin Modern RHI (gsr_rhi)"]
        Vulkan["Vulkan 1.1+ (SPIR-V · volk)"]
        DX12["DirectX 12 (HLSL · Streamline DLSS 5)"]
        Metal["Apple Metal (MSL · CAMetalLayer)"]
        Null["Null Backend (Headless CI & Dedicated)"]
    end

    Platform --> Engine
    Engine --> Core
    Engine --> World & Physics & Formats & AudioUI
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
| `engine/world/` | Interactive brush entities, triggers, weapons, pickups, NPCs, FX, `env_global`, and Save/Load |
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

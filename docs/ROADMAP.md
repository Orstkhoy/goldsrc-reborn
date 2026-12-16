# GoldSrc Reborn — Release Roadmap

> Back to [**Documentation Hub (`docs/README.md`)**](README.md) · Full historical release notes live in [**`../CHANGELOG.md`**](../CHANGELOG.md).

This roadmap defines the forward-looking scope, tracked GitHub issues, and acceptance gates for upcoming **`goldsrc-reborn`** releases, followed by a newest-first index of shipped milestones.

> **Engineering Invariants (All Releases):**
> - **Strict RHI Isolation:** Zero `Vk*`, `ID3D12*`, or `MTL*` symbols outside `engine/rhi/src/`.
> - **Mobile & TBDR GPU Safety:** Push constants `<= 128 bytes`, zero `discard` in opaque world shaders (Early-Z / HSR intact), explicit `StoreOp::DontCare` on transient depth attachments, runtime `vkEnumerateInstanceVersion` support (`minSdk 26`).
> - **C++/Rust FFI Lockstep:** `python3 tools/check_ffi_abi.py` must pass on every change.
> - **Zero Proprietary Assets:** Never commit Valve or third-party `.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, `.pak`, `.dll`, or `.so` files.
> - **Green 5-Job CI Before Every Tag:** Linux Release (Vulkan + X11), Linux Debug (`ASan/UBSan`), Windows (MSVC + DX12/Vulkan + Rust Launcher `--self-test`), macOS (`arm64` Metal), and Android (`arm64-v8a` APK) + all parallel `ctest` suites must pass.

---

## 1. Active & Upcoming Releases

### `v0.10.3` — Map Vehicles, Mounted Weapons & Bot Polish *(Active Milestone)*
**Goal:** Add interactive controllable map vehicles and mounted turrets/mortars while polishing HL1 Deathmatch / CS 1.6 bot perception, hearing, and full-map `NavGraph` coverage.

- **Deliverables:**
  - **Controllable Map Vehicles:** `func_tracktrain` + `func_traincontrols` player driving controls (throttle, reverse, speed tiers, rider carry, and dismount) for maps such as `subtransit.bsp` and custom CS `func_vehicle` maps.
  - **Mounted Weapons & Turrets:** `func_tank`, `func_tankmortar`, `func_tanklaser`, and `func_tankrocket` (`+use` mount/dismount, yaw/pitch arc limits, fire rates, and airstrike/turret integration on `crossfire.bsp` and campaign maps).
  - **HL1 DM & CS 1.6 Bot Perception / NavGraph Polish:** Strict forward-FOV vision cutover, corner footstep/gunfire hearing, cooperative Bounty Coalition sector sweeps ([`#42`](https://github.com/Orstkhoy/goldsrc-reborn/issues/42)), teleporter/elevator `NavGraph` links, and `NavEdgeFlags` crouch/door/ladder traversal.

---

### `v0.11.0` — Playable Half-Life 1 Campaign *(Next Major Milestone)*
**Goal:** Playable end-to-end Half-Life 1 singleplayer campaign (`c0a0`–`c5a1`) built on the shared `gsr_ai` core, with reliable scripted sequences, chapter transitions, and authentic progression.

- **Tracked Early-Chapter Fixes:**
  - [`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37) — `c0a0d.bsp` moving tram player push/carry drift.
  - [`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38) — `c0a0e.bsp` Barney door-opening scripted sequence and tram door visibility.
  - [`#39`](https://github.com/Orstkhoy/goldsrc-reborn/issues/39) — Campaign maps (`c0a0e.bsp`) starting with zero weapons until HEV suit & crowbar/pistol pickups.
- **Deliverables:**
  - Full `scripted_sequence`, `multisource`, `trigger_changelevel`, `info_landmark`, and cross-chapter `GSR_SAVE_V1` Save/Load parity across `c0a0`–`c5a1`.
  - **Campaign Squad & Monster AI (`gsr_ai`):** Squad-coordinated HECU Marine flanking, grenade flush, and cover use (`HG_*` barks); Scientist and Barney ally follow/wait/combat; and Xen monster behaviors (`monster_headcrab`, `monster_zombie`, `monster_houndeye`, `monster_bullchicken`, `monster_alien_slave`, `monster_alien_grunt`, `monster_gargantua`, `monster_nihilanth`).

---

### `v0.12.0` — Modern Visual Enhancements, Upscalers (DLSS / FSR) & Android Handheld Polish
**Goal:** Deliver optional modern visual upgrades, cross-vendor upscaling, and flagship Android handheld ergonomics while keeping default classic GoldSrc rendering authentic and fast.

- **Deliverables:**
  - **Cross-Vendor Upscaling & AA:** Optional DLSS Super Resolution and open-source AMD FSR / CAS sharpening built on the pre-UI offscreen + depth motion-vector pipeline.
  - **Optional Enhanced Visual Mode:** Dynamic flashlight shadow mapping, optional PBR material overrides (`*_norm.png`, `*_rough.png`, `*_metal.png`), and MSAA.
  - **Android Handheld & Controller Polish:** Android Frame Pacing (**Swappy**) for locked 60/90/120 Hz displays, expanded Touch HUD Layout presets, and full DualSense / Xbox / Backbone haptics + gyro aiming.

---

### `v1.0.0` — Production GoldSrc Replacement
**Goal:** Stable, daily-driver replacement for Xash3D-FWGS across Windows, Linux, macOS, and Android.

- **Deliverables:**
  - End-to-end Half-Life 1 campaign parity, Counter-Strike 1.6 LAN/Internet stability, and retail `.pak` + mod compatibility.
  - Signed Android release APK / AAB pipeline, portable Windows x64 bundle, Linux tarball/AppImage, and macOS Apple Silicon app bundle with automated `SHA256SUMS.txt` verification.
  - Sandboxed **WebAssembly (WASM) Mod API** enabling cross-platform custom mod logic across Desktop and Android `arm64-v8a` without per-OS `.dll`/`.so` recompilation.
  - Published 120+ FPS desktop & mobile benchmark suite and complete modder documentation.

---

## 2. Shipped Milestones Index (Newest First)

Detailed per-release changelogs and fixed issue links are maintained in [**`../CHANGELOG.md`**](../CHANGELOG.md):

| Version | Focus & Key Shipped Capabilities |
| :--- | :--- |
| **`v0.10.2.3`** | Full-engine architecture hardening across Core/Formats/Physics/Audio/UI, 5-stage RHI/shader pass parity, Smart Bot perception & customization (`#42`), netcode/runtime stability, and Windows/Desktop/Android host fixes |
| **`v0.10.2.2`** | Windows launcher in-process relaunch & `--game=valve` direct launch (`#36`), ceiling-aware indoor & walkable-glass `NavGraph` (`#40`), and tracked Tau Cannon / Gluon Gun loop teardown (`#41`) |
| **`v0.10.2.1`** | Windows Direct FFI ABI fix + `--self-test` + `check_ffi_abi.py`, CS coalition isolation (`#32`), DX12/BSP30 black shadowed lightmap fix (`#33`), `sprites/hud.txt` `d_*` kill log (`#34`), and HL1 DM / bot-kill `TAB` scoreboard (`#35`) |
| **`v0.10.2`** | `NavSectorCallout` map learning, `SquadBlackboard` death memory & `Trade` double-peeks, CS utility lineups, HL1 DM item timers/bunker rush/satchel traps, `bot_debug 1/2/3` Brain Inspector, static MSVC CRT & Launcher Bots tabs |
| **`v0.10.1`** | Jetpack Compose Material 3 Android Launcher, Rust `eframe`/`egui` Windows Launcher (`goldsrc_launcher.exe`), and `gsr_engine_ffi` C-ABI Direct FFI |
| **`v0.10.0.2`** | Full-engine security, RCON/relay, DX12/Metal/Vulkan RHI, Hull 2 physics, and real-time audio hardening pass |
| **`v0.10.0.1`** | Authentic HL1 5-bucket weapon HUD & usable Satchel Charge (`#26`, `#28`), HL1 bot weapon sounds & ALT-fire (`#27`), strict DM Bounty Coalition truce/search (`#30`), and mod-switch bot teardown (`#31`) |
| **`v0.10.0`** | **Next-Gen Smart Bots Overhaul:** Shared C++20 `gsr_ai` core (`NavGraph`, 3-point LOS/FOV/hearing, spring aim, IAUS Utility AI, `SquadBlackboard`), CS 1.6 economy/tactics, HL1 DM Bounty Coalition, and `bot_debug` ([`specs/BOT_AI_DESIGN.md`](specs/BOT_AI_DESIGN.md)) |
| **`v0.9.7` – `v0.9.7.1`** | HL1 DM vanilla loadout & `matUnbreakableGlass` (`#21`–`#23`), spectator 3rd-person PVS (`#24`), MP team spawns (`#25`), CS MP physics/teams & Friend Invites (`#8`), CT Tactical Shield (`#18`), bot C4 (`#19`), slope adhesion (`#20`) |
| **`v0.9.6` – `v0.9.6.3`** | Modern 4-tab dark-slate Launcher, `F10` diagnostic bug reporter + GitHub Issue Forms, high-res Win32 frame limiter (`#14`), surf boosters (`#11`, `#16`), 100 Hz MP `UserCmd` parity (`#6`), and HL1 DM bot combat (`#1`–`#5`) |
| **`v0.9.3` – `v0.9.5`** | Classic VGUI2 Create Server & 5-tab Server Browser, Friends & self-hostable `gsr_relay` ([`specs/FRIENDS_AND_INVITES.md`](specs/FRIENDS_AND_INVITES.md)), neutral multi-game launcher, split configs, 100 Hz fixed-step physics, surf teleporters, and MDL chrome |
| **`v0.9.0` – `v0.9.2`** | Native **DirectX 12** (Windows) and **Apple Metal** (macOS `arm64`) RHI backends, in-settings renderer switcher (`r_backend`), `cl_showfps`, `net_graph 0..3`, live resolutions, and 4-platform automated CI/Release |
| **`v0.8.10` – `v0.8.21`** | Universal `liblist.gam` mod auto-loader, 28-weapon Counter-Strike 1.6 runtime, original VGUI2/`hud.txt` UI, offline CS bots, IMA-ADPCM voice chat, Hazard Course & tram transitions, `DEVICE_LOCAL` VRAM & batched mipmap optimizations |
| **`v0.1.0` – `v0.8.9`** | Clean-room C++20/Vulkan engine foundation: BSP v30 + lightmaps, WAD3, skeletal MDL v10, Hull 1/3 collision + `pm_shared` movement, skyboxes, PVS, CVar console, 3D spatial audio, C-ABI compat bridge, 11 HL1 weapons + viewmodels, UDP multiplayer, and `GSR_SAVE_V1` Save/Load |

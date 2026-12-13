> **Archived Historical Document:** All pre-`v0.9.0` milestones below have shipped. See [`docs/ROADMAP.md`](docs/ROADMAP.md) and [`AGENTS.md`](AGENTS.md) for current development and release workflow.

# PRE_V090_PLAN.md — Campaign, Hardening & Polish Gate (Before `v0.9.0`)

This document defines the mandatory gameplay, renderer, UI, and multiplayer deliverables for **`goldsrc-reborn`** that must be completed and verified **before** starting `v0.9.0` (multi-backend RHI: DX12 / Metal).

Read this alongside [AGENTS.md](AGENTS.md) and [docs/ROADMAP.md](docs/ROADMAP.md) before picking up tasks in this milestone.

---

## 1. Real Half-Life Campaign & Gameplay Completeness (Highest Priority)

Focus: Make the singleplayer campaign (`c0a0.bsp` through core combat chapters) genuinely playable end-to-end on both Desktop and Android.

- [x] **Tram / Train Entities (`world_simulation.cpp`):**
  - Implement `func_tracktrain` + `path_track` and `func_train` + `path_corner`.
  - Carry the standing player smoothly with moving platforms/trams so `c0a0.bsp` (*Black Mesa Inbound*) plays through the transit intro.
- [x] **Translucent & Additive BSP Brushes (`bsp30.cpp`, `vk_device.cpp`):**
  - Support `rendermode 2` (alpha-blended glass/viewports) and `rendermode 5` (additive light cones) on `func_wall` and `func_illusionary`.
  - Add a dedicated alpha-blended BSP pass (`depthTest = true`, `depthWrite = false`) executed after opaque World Pass 1 (building on existing `{` alpha-cutout grates and `!` water).
- [x] **Visible 3D World Pickups (`world_simulation.cpp`, `engine.cpp`):**
  - Render `/valve/models/w_*.mdl` (with clean-room fallback boxes when `/valve/` is absent) via the dynamic entity batch for `item_healthkit`, `item_battery`, `weapon_*`, and `ammo_*`.
- [x] **NPCs / Monsters (`monster_*`) OR Full `hl.dll` / `libhl.so` C-ABI Parity (`server_bridge.cpp`, `world_simulation.cpp`):**
  - *Standalone path (Android-friendly):* Add lightweight `monster_*` entities (animated MDL + hitbox + health + basic patrol/chase/attack) so singleplayer works without an `arm64` `libhl.so`.
  - *C-ABI path:* Expand `ServerBridge` (`pfnCreateNamedEntity`, `pfnFindEntityByString`, `pfnSetModel`, `pfnSetOrigin`, `pfnMessageBegin`/`Write*`/`MessageEnd`) so compiled Half-Life SDK game libraries can drive full campaign AI.
- [x] **Save / Load Game System (`engine.cpp`):**
  - Implement `save` / `load` commands and Quicksave (`F6`) / Quickload (`F9`).
  - Persist current map name, player origin/yaw/pitch/velocity, health/HEV, weapon inventory/ammo, and broken/opened entity states to disk.
  - Wire a **Load Game** button into the Starter Menu.
- [x] **Flashlight & Weapon Alt-Fire (`bsp_world.frag`, `world_simulation.cpp`):**
  - Add toggleable flashlight (`impulse 100` / `F` key / Android HUD button) with a spotlight cone in `bsp_world.frag` and HEV battery drain/recharge.
  - Add secondary fire (MP5 grenade, SPAS-12 double shot) and remaining weapons (`weapon_handgrenade`, `weapon_crossbow`, `weapon_rpg`, `weapon_gauss`, `weapon_egon`).
- [x] **Impact Sparks & Bullet Decals:**
  - Spawn brief spark sprites or hit decals at `trace_hull` impact points for crisp visual feedback on walls and crates.

---

## 2. Vulkan & Rendering Hardening (Pre-`v0.9.0` RHI Freeze)

Focus: Eliminate frame-in-flight hazards, strip legacy scaffolding, and lock down the backend-agnostic RHI boundary.

- [x] **Double-Buffer `dyn_ent_vb_` (`vk_device.cpp`):**
  - Match `world_vb_`, `world_ib_`, `hud_vb_`, and `vm_vb_` by double-buffering `dyn_ent_vb_` per `kMaxFramesInFlight` (`2`) to prevent CPU-write / GPU-read races at 120 FPS in multiplayer.
- [x] **Remove Legacy `v0.1.0` Demo Cube Pipeline (`vk_device.cpp`, `CMakeLists.txt`):**
  - Delete `demo_scene.vert`, `demo_scene.frag`, `vertex_buffer_`, `index_buffer_`, `pipeline_`, and `pipeline_layout_`.
- [x] **Enforce 100% Backend-Agnostic `gsr::rhi::Device` (`rhi_device.hpp`):**
  - Audit `engine/runtime/`, `engine/ui/`, and `platform/` to guarantee zero `Vk*` types leak across the RHI boundary before DX12/Metal backends are introduced.

---

## 3. Desktop & Android Controls + UI Polish

Focus: Native FPS feel on both mouse/keyboard and touchscreens, with full menu parity and lifecycle-safe Android dialogs.

- [x] **Real PC FPS Mouse Look (`platform/desktop/main.cpp`):**
  - Replace hold-Left-Click drag-to-look with locked/hidden cursor FPS look in-game.
  - Bind `Left-Click` = Fire, `Right-Click` = Alt-Fire, `ESC` = release cursor & open Pause Menu.
- [x] **Desktop Menu Parity (`platform/desktop/main.cpp`):**
  - Add `CHAPTERS / MAPS`, `JOIN SERVER (IP:PORT)`, and `OPTIONS` submenus to `DesktopMenuController` to match Android.
- [x] **Android FPS Controls & Dialog Hygiene (`MainActivity.kt`):**
  - **Drag-to-aim on FIRE:** Allow aiming while holding the FIRE button so players can track moving targets.
  - **Visual thumbstick:** Render a left-side thumbstick indicator during movement.
  - **Leak-free dialogs:** Route `showMultiplayerDialog` and `showLanBrowserDialog` through `showManagedDialog(...)` instead of calling `.show()` directly.
  - **Optional Half-Life Menu Atmosphere:** Load `/valve/sound/ui/buttonclick.wav` for menu taps and `/valve/gfx/shell/splash.bmp` as the Starter Menu backdrop when `/valve/` is mounted.

---

## 4. Multiplayer Sync Polish (`engine/net/`)

Focus: Seamless join flow and consistent interactive world state across clients.

- [x] **Auto-Load Server Map on Connect (`engine.cpp`, `client.cpp`):**
  - On `S2C_Accept` with `server_map_`, automatically load the target map (`load_bsp_file` on Desktop / `external_changelevel_request_` on Android) if the client is not already on it.
- [x] **Replicate Interactive World Entities (`server.cpp`):**
  - Sync `func_door`, `func_button`, and `func_breakable` states (open/closed/shattered) in network snapshots.
- [x] **Authentic Remote Player Models (`engine.cpp`):**
  - Render `/valve/models/player/*.mdl` (`gordon.mdl`, `helmet.mdl`, `barney.mdl`) when `/valve/` is mounted, keeping the procedural HEV character as fallback.

---

## 5. Verification Gate Before Starting `v0.9.0`

Do **not** open `v0.9.0` (DX12 / Metal RHI) until every item below is green:

1. **Unit Tests (`tests/core_tests.cpp`):**
   - Coverage added for `func_tracktrain` / `path_track` movement, translucent/additive BSP pass sorting, save/load serialization round-trips, and multiplayer entity state replication.
2. **CI Matrix (`.github/workflows/ci.yml`):**
   - `Linux (GCC + Vulkan + X11)` — **PASS**
   - `Windows (MSVC + Vulkan + Win32)` — **PASS**
   - `Android APK (arm64-v8a + Vulkan)` — **PASS**
3. **End-to-End Smoke Tests:**
   - **Desktop:** Boot `c0a0.bsp` with locked-cursor FPS look, ride the tram, Quicksave (`F6`) / Quickload (`F9`), toggle flashlight (`F`), and verify glass/additive brushes in `c1a0.bsp`.
   - **Android:** Verify drag-to-aim on FIRE, rotate/background activity with MP dialogs open (no `WindowLeaked` crash), and confirm 120 FPS multiplayer stability with double-buffered `dyn_ent_vb_`.
   - **Multiplayer:** Client joins LAN server on a different map, auto-loads `server_map_`, sees remote `player/*.mdl`, and observes synced doors/breakables.
4. **RHI Boundary Check:**
   - `git grep -E "\bVk[A-Z]" engine/runtime engine/ui platform` returns **0 matches**.

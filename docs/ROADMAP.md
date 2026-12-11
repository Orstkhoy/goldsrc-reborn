# GoldSrc Reborn — Release-by-Release Roadmap

This document defines the exact scope, target modules, and acceptance criteria for every release of **`goldsrc-reborn`** so both human contributors and AI agents can pick up any milestone cleanly and ship incrementally.

> **Engineering Invariants (All Releases):**
> - **Vulkan-First** until `v0.9.0` (keep `gsr::rhi` backend-agnostic; DX12/Metal come later).
> - **Mobile GPU Safety:** Push constants `<= 128 bytes`, explicit `StoreOp::DontCare` on transient depth attachments, Vulkan 1.1+ baseline (`minSdk 26`).
> - **Zero Proprietary Assets:** Never commit Valve `.bsp`, `.wad`, `.mdl`, `.wav`, or `.dll` files. Use clean-room procedural test assets and unit tests.
> - **Green 3-Platform CI Before Every Tag:** Linux (`GCC + Vulkan + X11`), Windows (`MSVC + Vulkan + Win32`), and Android (`arm64-v8a` APK + Vulkan) + all `ctest` suites must pass.

---

## Shipped Releases

### `v0.1.0` — First Launchable Vulkan Preview *(Shipped)*
- C++20 + CMake modular architecture (`core`, `formats`, `rhi`, `compat`, `runtime`).
- Native Vulkan 1.1+ backend via `KhronosGroup/Vulkan-Headers` + `zeux/volk` (zero SDK/DLL runtime deps).
- Embedded SPIR-V shader pipeline (`glslangValidator` + `cmake/EmbedSpv.cmake`).
- Launchable Windows (`Win32`), Linux (`X11`), and Android (`arm64-v8a` APK) apps rendering a live 3D depth-buffered scene.

### `v0.2.0` — Real GoldSrc BSP v30 World Renderer *(Shipped)*
- Full `BSP v30` geometry, texinfo UV, entity spawn, and `2048x2048` RGB lightmap atlas packer (`engine/formats/src/bsp30.cpp`).
- Full `WAD3` 8-bit paletted texture decoder with `{` alpha-cutout support (`engine/formats/src/wad3.cpp`).
- Batched Vulkan texture + lightmap descriptor pipeline (`shaders/world/bsp_world.*`).
- Desktop WASD fly-cam + `.bsp` drag-and-drop; Android `Open .bsp` SAF picker + dual-thumb controls.

### `v0.3.0` — Playable GoldSrc Physics, MDL10 & Android Folder Picker *(Shipped)*
- Authentic BSP Hull 1 / Hull 3 ClipNode collision (`engine/physics/src/bsp_collision.cpp`).
- Classic GoldSrc `pm_shared` player movement: gravity, friction, 18-unit stair climbing, crouching, wall sliding, and 30 ups air-strafing (`engine/physics/src/player_move.cpp`).
- `MDL v10` studio model parser (`engine/formats/src/mdl10.cpp`), `TGA` decoder (`engine/formats/src/tga.cpp`), animated `!water` UV ripples.
- Original open-source playable `gsr_testchamber.bsp` bundled in every build (`engine/formats/src/test_map_gen.cpp`).
- Android `Game Folder` picker (`ACTION_OPEN_DOCUMENT_TREE`), map list dialog, Jump/Crouch/Walk HUD, live FPS + speed (`ups`) readout.

### `v0.4.0` — Real Skyboxes, Animated Studio Models, Sprites, PVS & Console *(Shipped)*
- 6-sided GoldSrc TGA skybox renderer (`shaders/world/skybox.*`, infinite depth, clamp-to-edge) + procedural Black Mesa desert canyon fallback.
- Animated `MDL v10` RLE `mstudioanimvalue_t` bone decoding + quaternion slerp interpolation + external `*T.mdl` texture pack fallback (`engine/formats/src/mdl10.cpp`).
- `SPR` v2 (`IDSP`) loader + Vulkan additive/alpha camera-facing billboard pipelines (`engine/formats/src/spr.cpp`, `shaders/world/sprite.*`).
- BSP PVS leaf visibility decompression & runtime room culling (`engine/formats/src/bsp30.cpp`).
- Quake/GoldSrc `Console` + `CVar` subsystem (`engine/core/src/cvar.cpp`) with `.cfg` parser, live physics/render CVars, and Android Console dialog + SAF `gfx/env`, `sprites`, `models` scanning.

### `v0.4.1`–`v0.4.2` — Android Pre-Rotation Aspect Ratio Fix & Classic Options *(Shipped)*
- Proper Vulkan surface `preTransform` rotation + swapped swapchain `imageExtent` for true 1:1 square pixels on landscape Android phones.
- GoldSrc Hor+ `default_fov` (`60°–120°`), `sensitivity`, `m_invert_y`, and persisted Android Options menu.

### `v0.5.0` — Low-Latency Spatial Audio & Interactive World Entities *(Shipped)*
- **`gsr_audio` (`engine/audio/`):** RIFF/WAVE PCM (8/16-bit) + GoldSrc `cue` loop decoder, 44.1 kHz 32-voice 3D stereo mixer, native Android AAudio / Windows WaveOut / Linux ALSA / Null backends, plus procedural retro fallbacks.
- **`gsr_world` (`engine/world/`):** Standalone simulation for `func_door`, `func_door_rotating`, `func_button`, `func_plat`, `func_ladder`, `func_water`, `trigger_once`, `trigger_multiple`, `trigger_teleport` + `info_teleport_destination`, `ambient_generic`, live GPU brush animation, and 12-channel GoldSrc dynamic lightstyles (`0..11`).
- **Water, Ladders & Footsteps (`engine/physics/`):** Dynamic solid AABB collision, 3D swimming/buoyancy, ladder climbing, cadence-matched footsteps/jumps/splashes, `E` / Android `USE` button, and Audio Options.

### `v0.6.0`–`v0.6.1` — GoldSrc C-ABI Bridge, 2D HUD & Real Half-Life BSP/WAD3 Fixes *(Shipped)*
- **Server & Client Game Bridges (`engine/compat/`):** Cross-platform `LoadLibrary`/`dlopen` loader, 1024-slot `edict_t` pool, 256 KB string arena, UserMessage dispatch, and `HUD_Redraw` forwarding.
- **Vulkan 2D HUD & Bitmap Font (`engine/ui/`, `shaders/ui/hud_2d.*`):** Single-draw-call pre-rotation-aware 2D HUD + Android lazy background `/valve/` indexing.
- **BSP T-Junction Newell Winding & WAD3 Cache (`v0.6.1`):** Full-polygon Newell normal winding eliminates missing walls on real Half-Life maps (`boot_camp.bsp`, `crossfire.bsp`), and Android WAD caching persists across SAF folder picker lifecycle restarts.

### `v0.7.0` — Playable Weapons, 3D Viewmodels, Health/HEV/Damage, Pickups & Breakables *(Shipped)*
- **5-Weapon Arsenal (`engine/world/src/weapons.cpp`):** Crowbar, 9mm Handgun, .357 Magnum, SPAS-12 Shotgun (6-pellet spread), and MP5 9mm AR with clips, reserve ammo, reloading, recoil kick, walk bobbing, and procedural audio synths.
- **Vulkan Cleared-Depth 3D Viewmodel Pass (Pass 3.5):** Renders authentic `/valve/models/v_*.mdl` animated viewmodels (plus clean-room procedural 3D fallback weapons) without wall clipping inside a single tile-friendly render pass.
- **Working Health, HEV Armor, Damage, Pickups & Breakables:** Fall damage, underwater drowning, `trigger_hurt`, 80% HEV armor absorption, death & respawn, `item_healthkit`, `item_battery`, `weapon_*`/`ammo_*` pickups, `func_healthcharger`/`func_recharge` wall chargers, shootable `func_breakable` crates/glass, and `impulse 101` / `god` commands.
- **Mobile & Desktop Combat Controls + Seamless Skybox:** Android `FIRE`, `RLD`, `WEP` buttons + automatic `/valve/models/v_*.mdl` & weapon WAV preloading; Desktop RMB/Enter Fire, `R` Reload, `1`–`5`/`Q`/Scroll Wheel; fixed GoldSrc skybox face orientation seam (`bk/ft/up/dn/rt/lf`).

### `v0.8.0`–`v0.8.1` — Multiplayer & Authentic Half-Life Starter UI *(Shipped)*
- **Cross-Platform UDP Transport (`engine/net/`):** Non-blocking Winsock2/POSIX UDP sockets, dual-channel reliable/unreliable `NetChannel` with 32-bit ACK history, RTT ping tracking, and automatic multi-fragment reassembly.
- **Authoritative 60 Hz Listen & Dedicated Server (`server.cpp`):** Bit-packed delta-compressed snapshots, lag-compensated Hull-0 hitscan combat, HEV armor/damage/frags/deaths/respawn, LAN broadcast discovery, and standard GoldSrc/Source **`A2S_INFO`** query responses.
- **Client Prediction, Interpolation & 3D Remote Players (`client.cpp`, `vk_device.cpp`):** 64-command client-side prediction + reconciliation, smooth remote player interpolation rendered in a single extra Vulkan draw call (zero render-pass breaks), live Chat, Killfeed, Ping badge, and **`TAB` / Android Scoreboard**.
- **Half-Life PC-Style Starter UI & Persisted `/valve/` Launcher (`v0.8.1`):** Removed the bundled test map from app startup and release packaging; added an authentic Half-Life Main Menu (`NEW GAME` → `c0a0.bsp`, `HAZARD COURSE` → `t0a0.bsp`, `CHAPTERS & MAPS`, `MULTIPLAYER`, `OPTIONS`, `SELECT /valve/ GAME FOLDER`) with persisted Android SAF URI auto-loading, seamless `trigger_changelevel` chapter transitions, and a clean single in-game `MENU` button.

### `v0.8.2` — Campaign World & Rendering Foundations *(Shipped)*
- **Trains, Trams & Map Trigger Logic (`world_simulation.cpp`, `bsp_collision.cpp`, `player_move.cpp`):** Added `func_tracktrain` + `path_track`, `func_train` + `path_corner`, `trigger_auto`, `trigger_relay`, `multi_manager`, `ent_dump`, exact BSP submodel clip-hull collision (`models[N].headnodes[1..3]`), and smooth standing player carry (`PlayerMove::translate_goldsrc`).
- **Translucent & Additive BSP Brushes (`bsp30.cpp`, `bsp_translucent.frag`, `vk_device.cpp`):** Added `rendermode 2` (alpha glass), `rendermode 4` (solid alpha-cutout), and `rendermode 5` (additive light cones) rendered in Pass 2.5 after the skybox with back-to-front alpha sorting.
- **Visible 3D World Pickups (`engine.cpp`, `world_simulation.cpp`):** Static-prop rendering of `/valve/models/w_*.mdl` (with 4×4 colored fallback boxes) that collapse on collection and restore on respawn.
- **Dynamic Impact Sparks & Oriented Bullet Decals (`vk_device.cpp`, `engine.cpp`):** Double-buffered dynamic additive spark sprites with gravity + ricochet audio and a 64-quad oriented bullet-hole decal ring buffer on static world geometry.

---

## Upcoming Releases

---

### `v0.9.0` — Android Performance Polish, Controller/Gyro & Modern RHI Backends (DX12 / Metal)
**Goal:** Make the Android experience rival or surpass Xash3D-FWGS on phones, tablets, and handhelds (Retroid, Odin, Steam Deck).

- **Deliverables:**
  - **In-Engine Launcher & Settings UI (`engine/ui/`)**: Dear ImGui or custom Vulkan UI for Mod/Game selector, graphics settings, keybindings, and visual Touch HUD Layout Editor (drag/resize/opacity for every touch button).
  - **Android Mobile Performance**:
    - `VkPipelineCache` disk persistence (eliminates shader stutter).
    - Android Frame Pacing (**Swappy**) for locked 60/90/120Hz delivery.
    - `VK_KHR_dynamic_rendering` fast path where supported (Android 13+ / Desktop Vulkan 1.3) while keeping Vulkan 1.1 `VkRenderPass` fallback.
    - Surface pre-rotation matrix support (`surface_caps.currentTransform`) to eliminate compositor blit overhead.
    - GPU mipmap generation & anisotropic filtering for crisp distant textures.
  - **Controller & Gyro Aiming**: Full DualSense / Xbox / Backbone gamepad support (`KeyEvent` / `MotionEvent` axes) + optional gyroscope aiming on Android.
- **Acceptance Criteria:**
  - Verified `VkPipelineCache` save/load round-trip test and Android APK builds cleanly with Swappy + controller input hooks.

---

### `v0.9.0` — Modern Visual Enhancements & Additional RHI Backends
**Goal:** Deliver optional next-gen graphics upgrades and expand `gsr::rhi` beyond Vulkan.

- **Deliverables:**
  - **Optional Modern Enhanced Visual Mode** (toggleable vs Classic Faithful Mode):
    - Real-time dynamic flashlight shadow map + optional cascaded sun shadows blended cleanly with BSP lightmaps.
    - Optional PBR material pack loader (`*_norm.png`, `*_rough.png`, `*_metal.png` overrides alongside classic WAD3 textures).
    - MSAA + optional FSR/CAS sharpening post-process pass.
  - **DirectX 12 RHI Backend** (`engine/rhi/src/dx12/`): Native Windows DX12 backend implementing `gsr::rhi::Device` with HLSL/Slang -> DXIL shaders.
  - **Metal RHI Backend (Optional)** (`engine/rhi/src/metal/`): Native macOS / iOS support.
- **Acceptance Criteria:**
  - Windows CI builds and tests both Vulkan and DirectX 12 backends behind `gsr::rhi::create_device(...)`.

---

### `v1.0.0` — Production GoldSrc Replacement
**Goal:** Stable, thoroughly tested daily-driver replacement for Xash3D-FWGS across Windows, Linux, and Android.

- **Deliverables:**
  - End-to-end Half-Life 1 singleplayer save/load compatibility & Counter-Strike 1.6 LAN/online stability.
  - Signed Android release APK / AAB pipeline, Windows installer/portable zip, Linux AppImage/tarball.
  - Experimental sandboxed **WebAssembly (WASM) Mod API** so new cross-platform mods run on Android `arm64-v8a` and Desktop without per-platform `.so`/`.dll` recompilation.
  - Full documentation, performance benchmarks (120+ FPS mobile target), and contributor guide.

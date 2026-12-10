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

---

## Upcoming Releases

---

### `v0.5.0` — Low-Latency Spatial Audio & Interactive World Entities
**Goal:** Bring maps alive with real GoldSrc `.wav` sound effects, ambient loops, footsteps, and interactive brush entities (doors, buttons, elevators, triggers, ladders).

- **Deliverables:**
  - **Audio Engine (`engine/audio/`)**:
    - Clean `gsr::audio` mixer supporting 8-bit/16-bit PCM `.wav` decoding (including GoldSrc `cue` loop points), 3D distance attenuation, stereo panning, and multi-channel mixing.
    - Backends: **Oboe / AAudio** on Android, **WASAPI** (or `miniaudio`) on Windows/Linux, and **Null** audio backend for CI tests.
  - **Built-In Entity World Simulation (`engine/world/`)**:
    - Parse and simulate core GoldSrc map entities without requiring a game DLL yet: `func_door`, `func_door_rotating`, `func_button`, `func_plat`, `func_ladder`, `trigger_teleport`, `ambient_generic`, `light` styles (flickering lights!).
    - Dynamic lightstyle table (`a`–`z` GoldSrc light animations) updating lightmap intensity cleanly.
  - **Water Physics & Footstep Audio** (`engine/physics/src/player_move.cpp`): Swimming, water buoyancy, ladder climbing, and surface-material footstep sounds.
- **Acceptance Criteria:**
  - CTest tests for WAV decoder (including loop cue chunks), audio mixer buffer output, door/trigger entity state transitions, and ladder/water movement physics.
  - Opening `gsr_testchamber.bsp` plays ambient/footstep audio and supports interactive buttons/doors on Windows & Android.

---

### `v0.6.0` — GoldSrc C-ABI Compatibility Bridge (`hl.dll` / `client.dll`)
**Goal:** Load and run real GoldSrc server and client game libraries (`dlls/` and `cl_dlls/`) through a strictly isolated C-ABI compatibility layer.

- **Deliverables:**
  - **Server Game Bridge (`engine/compat/src/server_bridge.cpp`)**:
    - Dynamic library loader (`LoadLibrary` / `dlopen`) exporting `GiveFnptrsToDll` and implementing core `enginefuncs_t` + `globalvars_t` + `edict_t` entity pool.
    - Full BSP trace/clipping (`pfnTraceLine`, `pfnTraceHull`, `pfnPointContents`, `pfnFindEntityInSphere`, `pfnPrecacheModel`, `pfnPrecacheSound`, `pfnEmitSound`).
  - **Client Game Bridge (`engine/compat/src/client_bridge.cpp`)**:
    - Implement `cl_enginefunc_t`, `studio_api_t`, `efx_api_t`, and `event_api_t` for client HUD, viewmodels, weapon prediction, and decals.
  - **2D HUD & Bitmap Font Renderer (`engine/ui/`)**:
    - Vulkan orthographic 2D sprite/quad batcher for GoldSrc `sprites/hud.txt` health/armor/ammo HUD, crosshair, and console overlay.
- **Acceptance Criteria:**
  - CTest compiles a clean-room synthetic test game shared library (`.dll` / `.so`) implementing `GiveFnptrsToDll` + `GetEntityAPI`, loads it into `gsr_compat`, spawns entities, runs 10 server ticks, and shuts down cleanly with zero leaks.

---

### `v0.7.0` — Networking & Multiplayer (Client / Server)
**Goal:** Playable local & LAN multiplayer with backwards-compatible GoldSrc protocol support and modern client-side prediction.

- **Deliverables:**
  - **Transport Layer (`engine/net/`)**: Cross-platform non-blocking UDP sockets (Winsock2 / POSIX), reliable/unreliable fragmented `netchan`, and clean listen-server + dedicated-server loop.
  - **Protocol & Delta Compression**: Entity baseline + delta-compressed snapshots, client command (`usercmd_t`) transmission, client-side movement prediction + reconciliation, and lag compensation.
  - **Server Browser & LAN Discovery**: Broadcast LAN server discovery + direct `connect <ip:port>` command.
- **Acceptance Criteria:**
  - Automated CTest loopback client-server integration test connecting a headless client to a local server, exchanging 30 snapshots, verifying delta entity replication and clean disconnect.

---

### `v0.8.0` — Android Polish, Performance & In-Engine UI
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

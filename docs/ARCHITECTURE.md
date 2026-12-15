# GoldSrc Reborn — Technical Architecture

## 1. Why Rewrite Instead of Patching Xash3D-FWGS?

Xash3D-FWGS is an extraordinary preservation project, but its core inherits a 1990s single-threaded C architecture with global mutable state and OpenGL/GLES2-centric rendering abstractions. Modern GPUs — especially **mobile tile-based GPUs (Adreno, Mali, Xclipse)** and modern desktop APIs — reward a fundamentally different design:

| Area | Classic Xash3D-FWGS | GoldSrc Reborn |
| --- | --- | --- |
| **Graphics API** | OpenGL / GLES2 / GL4ES | Thin `gsr::rhi` with native **Vulkan 1.1+**, **DirectX 12**, **Apple Metal**, and **Null** backends |
| **Shaders** | Fixed-function / legacy GLSL | GLSL 450 → embedded SPIR-V (Vulkan), HLSL (DX12), and MSL (Metal) |
| **Threading** | Mostly single-threaded main loop | Lock-free / worker-pool **Job System** (`gsr_core`) |
| **BSP Drawing** | Per-texture/lightmap CPU state sorting | Batched world geometry + PVS culling + lightmap atlas |
| **Android** | GLES wrapper + legacy JNI glue | Native **Vulkan + Pre-Rotation + SAF VFS** |
| **Game DLLs** | Tightly coupled global pointers | Strictly isolated **C-ABI Compatibility Layer** (`engine/compat`) |

---

## 2. Multi-Backend RHI (`gsr::rhi`)

All GPU calls stay strictly behind `gsr::rhi::Device` (`engine/rhi/include/gsr/rhi/`), isolating backend implementations cleanly inside `engine/rhi/src/`:
- **Vulkan (`engine/rhi/src/vulkan/`)**: Loaded dynamically via `volk` (`KhronosGroup/Vulkan-Headers` `v1.3.296`) with zero LunarG SDK requirement — powers **Linux**, **Android**, and optional **Windows** / **macOS (MoltenVK)**.
- **DirectX 12 (`engine/rhi/src/dx12/`)**: Native Windows x64 default backend with runtime renderer switching in the Launcher and Graphics Settings.
- **Apple Metal (`engine/rhi/src/metal/`)**: Native macOS `arm64` default backend with Cocoa integration.
- **Null (`engine/rhi/src/null/`)**: Headless backend enabling fast automated CI tests (`gsr_core_tests`) and dedicated server/relay tooling without a GPU.

### Key `gsr::rhi` Design Principles
- **Explicit Render Passes (`RenderPassDesc`)**: Every color and depth attachment declares explicit `LoadOp` and `StoreOp`. On Android tile-based GPUs, setting depth `StoreOp::DontCare` keeps the depth buffer in on-chip tile memory, cutting DRAM bandwidth.
- **Push Constants `<= 128 bytes`**: Enforced for universal compatibility with Android Mali and Adreno GPUs.
- **Persistent Pipeline Cache**: Saves `VkPipelineCache` to disk to eliminate gameplay shader-compilation stutter.

---

## 3. Android & Mobile Performance Strategy

1. **Vulkan 1.1+ Baseline (`minSdk 26`):** Targets hardware-accelerated Vulkan directly, skipping GLES driver translation layers.
2. **Pre-Rotation Awareness:** Passes display rotation matrices in the projection matrix to avoid Android compositor rotation blits.
3. **100 Hz Fixed-Step GoldSrc Physics (`gsr_physics`):** Decouples `PlayerMove` from display refresh rate with smooth visual eye interpolation so jumping, air acceleration, and surfing feel identical at 30, 100, 120, or 1000+ FPS.
4. **Storage Access Framework (SAF):** Mounts user-selected `/valve/` or mod directories asynchronously through `gsr::core::Vfs`.

---

## 4. GoldSrc Compatibility Boundary (`engine/compat`)

Classic GoldSrc mods expect C function pointer tables (`enginefuncs_t`, `cl_enginefunc_t`, `studio_api_t`). In `goldsrc-reborn`, those legacy structs live **exclusively** inside `engine/compat` and translate calls into the modern C++20 engine core (`gsr_core`, `gsr_formats`, `gsr_physics`, `gsr_world`, `gsr_rhi`, `gsr_net`, `gsr_ui`, `gsr_runtime`).

---

## 5. Source File Organization & Modularity

Large subsystems are intentionally split by responsibility into focused translation units (keeping every runtime/world/UI/desktop/test `.cpp` cohesive and fast to compile in parallel):
- **Runtime (`engine/runtime/src/`):** `engine.cpp` (lifecycle, assets, viewmodel, compat, save/load), `engine_commands.cpp` (CVars & console), `engine_world_load.cpp` (BSP/skybox/sprites/PVS/unload), `engine_audio_ui.cpp` (auto sound loader, weapon audio loops, UI resources & CS menus), `engine_combat.cpp` (weapons, kill feed, FX, projectiles, damage/respawn), `engine_net_diag.cpp` (multiplayer, spectator, mod discovery, diagnostics, remote meshes), `engine_frame.cpp` (`step_player` & `render_frame`), `dialog_controller.cpp`, `engine_ffi.cpp`, and shared `engine_internal.hpp`.
- **World Simulation (`engine/world/src/`):** `world_simulation.cpp` (tick, solids, NPCs, save/load, replication), `world_sim_load.cpp` (entity parsing & transitions), `world_sim_triggers.cpp` (triggers, breakables, scripted sequences), `cs_match.cpp` (nav/spawns/roster/`bot_debug`), `cs_match_objectives.cpp` (C4, hostages, grenades, dropped weapons), `cs_match_bots.cpp` (bot AI step, combat & raycasts), `weapons.cpp`, and `mod_weapons.cpp`.
- **UI (`engine/ui/src/`):** `hud_renderer.cpp` (primitives, bitmap font, VGUI widgets, HUD/radar/scoreboard), `hud_menus.cpp` (main menu, console overlay, built-in launcher), and `multiplayer_dialogs.cpp`.
- **Desktop Host (`platform/desktop/`):** `main.cpp` (CLI/headless/dedicated entry & `gsr_desktop_entry`), `desktop_common.hpp`, `desktop_menu.cpp` (menu controller, settings, URL/clipboard), `platform_win32.cpp`, `platform_x11.cpp`, and `main_macos.mm`.
- **Automated Tests (`tests/`):** Shared `test_harness.hpp` + `test_main.cpp` (`--suite=...`) running 4 parallel CTest domain suites: `test_core_formats.cpp`, `test_world_physics.cpp`, `test_multiplayer_ui.cpp`, and `test_ai_bots.cpp`.


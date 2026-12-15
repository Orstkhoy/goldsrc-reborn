# GoldSrc Reborn — Technical Architecture

> See the [**Documentation Hub (`docs/README.md`)**](README.md) for subsystem specifications ([`specs/BOT_AI_DESIGN.md`](specs/BOT_AI_DESIGN.md), [`specs/SHADERS_AND_RHI.md`](specs/SHADERS_AND_RHI.md), [`specs/FRIENDS_AND_INVITES.md`](specs/FRIENDS_AND_INVITES.md)).

## 1. Why Rewrite Instead of Patching Xash3D-FWGS?

Xash3D-FWGS is an extraordinary preservation project, but its core inherits a 1990s single-threaded C architecture with global mutable state and OpenGL/GLES2-centric rendering abstractions. Modern GPUs — especially **mobile tile-based GPUs (Adreno, Mali, Xclipse)** and modern desktop APIs — reward a fundamentally different design:

| Area | Classic Xash3D-FWGS | GoldSrc Reborn |
| --- | --- | --- |
| **Graphics API** | OpenGL / GLES2 / GL4ES | Thin `gsr::rhi` with native **Vulkan 1.1+** (1.0 fallback), **DirectX 12**, **Apple Metal**, and **Null** backends |
| **Shaders** | Fixed-function / legacy GLSL | GLSL 450 → embedded SPIR-V (Vulkan), HLSL (DX12), and MSL (Metal) ([`specs/SHADERS_AND_RHI.md`](specs/SHADERS_AND_RHI.md)) |
| **Threading** | Mostly single-threaded main loop | Deterministic Game Thread + **Job System** (`gsr_core`) & real-time lock-free audio mixing |
| **BSP Drawing** | Per-texture/lightmap CPU state sorting | `(texture, rendermode)`-batched world geometry + Early-Z opaque / `{` alpha-test split + PVS culling + lightmap atlas |
| **AI & Bots** | External metamod/bot DLLs | Native zero-allocation C++20 **Shared AI Core (`gsr_ai`)** ([`specs/BOT_AI_DESIGN.md`](specs/BOT_AI_DESIGN.md)) |
| **Android** | GLES wrapper + legacy JNI glue | Jetpack Compose Material 3 Launcher + Native **Vulkan + Pre-Rotation + SAF VFS** |
| **Game DLLs** | Tightly coupled global pointers | Strictly isolated **C-ABI Compatibility Layer** (`engine/compat`) |

---

## 2. Multi-Backend RHI (`gsr::rhi`)

All GPU calls stay strictly behind `gsr::rhi::Device` (`engine/rhi/include/gsr/rhi/`), isolating backend implementations cleanly inside `engine/rhi/src/` (see [`specs/SHADERS_AND_RHI.md`](specs/SHADERS_AND_RHI.md) for the full pipeline contract):
- **Vulkan (`engine/rhi/src/vulkan/`)**: Loaded dynamically via `volk` (`KhronosGroup/Vulkan-Headers` `v1.3.296`) with zero LunarG SDK requirement — powers **Linux**, **Android** (with runtime `vkEnumerateInstanceVersion` query for Android 8.0+ compatibility), and optional **Windows** / **macOS (MoltenVK)**.
- **DirectX 12 (`engine/rhi/src/dx12/`)**: Native Windows x64 default backend with `D3D12_HEAP_TYPE_DEFAULT` static VRAM geometry and runtime renderer switching in the Launcher and Graphics Settings.
- **Apple Metal (`engine/rhi/src/metal/`)**: Native macOS `arm64` default backend with `MTLStorageModeMemoryless` tile depth and Cocoa integration.
- **Null (`engine/rhi/src/null/`)**: Headless backend enabling fast automated CI tests (`gsr_core_tests` under Release and Linux Debug `ASan/UBSan`) and dedicated server/relay tooling without a GPU.

### Key `gsr::rhi` Design Principles
- **Explicit Render Passes & Hardware Early-Z**: Every color and depth attachment declares explicit `LoadOp` and `StoreOp`. Opaque BSP geometry contains zero fragment `discard` instructions (separating `{` alpha cutouts into a dedicated alpha-test pipeline), preserving hardware Early-Z and mobile TBDR Hidden Surface Removal while `StoreOp::DontCare` keeps transient depth in tile SRAM.
- **Canonical Skybox-Before-Translucents Order**: Opaque world, alpha-tested cutouts, and opaque dynamic models render before the skybox (`depth = 1.0`), followed by back-to-front translucent/additive world brushes and translucent/additive dynamic entities/sprites so sky pixels never overwrite alpha-blended geometry.
- **Push Constants `<= 128 bytes`**: Enforced via `static_assert` for universal compatibility with Android Mali and Adreno GPUs.
- **Persistent Pipeline Cache**: Saves `VkPipelineCache` to disk to eliminate gameplay shader-compilation stutter.

---

## 3. Android & Mobile Performance Strategy

1. **Native Vulkan (`minSdk 26`):** Queries `vkEnumerateInstanceVersion` dynamically (using Vulkan 1.1+ features where supported and gracefully initializing Vulkan 1.0 on older Android 8.0–8.1 drivers), skipping GLES translation layers.
2. **Pre-Rotation Awareness:** Passes display rotation matrices in the projection matrix to avoid Android compositor rotation blits.
3. **100 Hz Fixed-Step GoldSrc Physics (`gsr_physics`):** Decouples `PlayerMove` from display refresh rate with smooth visual eye interpolation so jumping, air acceleration, and surfing feel identical at 30, 100, 120, or 1000+ FPS.
4. **Layered VFS (Loose Directories + `.pak` Archives + Android SAF):** Mounts retail Half-Life `pak0.pak`/`pak1.pak` archives, `<mod>/` overrides (`liblist.gam`), and Android Storage Access Framework trees transparently through `gsr::core::Vfs`.

---

## 4. Platform Launchers & C-ABI Direct FFI (`gsr_engine_ffi`)

GoldSrc Reborn ships dedicated native platform hosts alongside its shared C++20 engine core:
- **C-ABI Direct FFI (`engine/runtime/include/gsr/runtime/engine_ffi.h`, `engine_ffi.cpp`):** Exports a stable `extern "C"` boundary (`gsr_ffi_version`, `gsr_ffi_default_launch_options`, `gsr_ffi_probe_mod`, `gsr_ffi_run_headless_smoke`, `gsr_ffi_launch_desktop`) compiled into `gsr_engine_ffi` (`.dll`/`.so`/`.dylib`) and verified in CI by `python3 tools/check_ffi_abi.py`.
- **Windows Rust Launcher (`platform/windows/launcher/`, `goldsrc_launcher.exe`):** Standalone `eframe`/`egui` desktop hub linking `gsr_engine_ffi.dll` for Steam Registry/`libraryfolders.vdf` mod discovery, RHI selection, bot profile setup, `A2S_INFO` server browsing, headless RHI smoke checks, and `--self-test` CI validation.
- **Desktop Native Hosts (`platform/desktop/`):** Shared menu/CLI controller backing Win32 (`platform_win32.cpp`), Linux X11 (`platform_x11.cpp`), and macOS Cocoa/Metal (`main_macos.mm`).
- **Android Jetpack Compose Host (`platform/android/`):** Material 3 Compose 5-tab landscape launcher (`LauncherHub`, `LauncherViewModel`, `SafRepository`, `GameHostScreen`, `GamepadHandler`, `VoiceCaptureManager`) bridging to `android_main.cpp` via JNI.

---

## 5. GoldSrc Compatibility Boundary (`engine/compat`)

Classic GoldSrc mods expect C function pointer tables (`enginefuncs_t`, `cl_enginefunc_t`, `studio_api_t`) initialized via `GiveFnptrsToDll` followed by `GetEntityAPI2` / `GetEntityAPI`. In `goldsrc-reborn`, those legacy structs live **exclusively** inside `engine/compat` (verified against a clean-room synthetic C-ABI shared library built from `tests/test_game_dll.cpp`) and translate calls into the modern 64-bit/ARM64 C++20 engine core.

---

## 6. Source File Organization & Modularity

Large subsystems are intentionally split by responsibility into focused translation units (keeping every runtime/world/UI/desktop/test `.cpp` cohesive and fast to compile in parallel across our 5 CI jobs, including Linux Debug `ASan/UBSan`):
- **Runtime (`engine/runtime/src/`):** `engine.cpp` (lifecycle, assets, viewmodel, compat, save/load), `engine_commands.cpp` (CVars & console), `engine_world_load.cpp` (BSP/skybox/sprites/PVS/unload), `engine_audio_ui.cpp` (auto sound loader, weapon audio loops, UI resources & CS menus), `engine_combat.cpp` (weapons, kill feed, FX, projectiles, damage/respawn), `engine_net_diag.cpp` (multiplayer, spectator, mod discovery, diagnostics, remote meshes), `engine_frame.cpp` (`step_player` & `render_frame`), `dialog_controller.cpp`, `engine_ffi.cpp`, and shared `engine_internal.hpp`.
- **World Simulation & Bots (`engine/world/src/`, `engine/ai/src/`):** `world_simulation.cpp` (tick, solids, NPCs, save/load, replication), `world_sim_load.cpp` (entity parsing & transitions), `world_sim_triggers.cpp` (triggers, breakables, scripted sequences), `cs_match.cpp` (nav/spawns/roster/`bot_debug`), `cs_match_objectives.cpp` (C4, hostages, grenades, dropped weapons), `cs_match_bots.cpp` (bot AI step, combat & raycasts), `weapons.cpp`, and `mod_weapons.cpp`, backed by `engine/ai/src/` (`nav_graph.cpp`, `perception.cpp`, `human_motor.cpp`, `utility_ai.cpp`, `squad_blackboard.cpp`, `personality.cpp`, `cs_tactical_adapter.cpp`, `dm_arena_adapter.cpp`).
- **UI (`engine/ui/src/`):** `hud_renderer.cpp` (primitives, bitmap font, VGUI widgets, HUD/radar/scoreboard), `hud_menus.cpp` (main menu, console overlay, built-in launcher), and `multiplayer_dialogs.cpp`.
- **Desktop Host (`platform/desktop/`):** `main.cpp` (CLI/headless/dedicated entry & `gsr_desktop_entry`), `desktop_common.hpp`, `desktop_menu.cpp` (menu controller, settings, URL/clipboard), `platform_win32.cpp`, `platform_x11.cpp`, and `main_macos.mm`.
- **Automated Tests (`tests/`):** Shared `test_harness.hpp` + `test_main.cpp` (`--suite=...`) running 4 parallel CTest domain suites (`test_core_formats.cpp`, `test_world_physics.cpp`, `test_multiplayer_ui.cpp`, `test_ai_bots.cpp`) alongside the `gsr_test_game` shared library fixture (`test_game_dll.cpp`).

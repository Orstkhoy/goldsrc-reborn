# GoldSrc Reborn (`goldsrc-reborn`)

A modern, clean-room **C++20** successor to **Xash3D-FWGS**, built around a native **Vulkan** renderer, multithreaded job system, and **Android-first** performance.

> **Goal:** Run classic GoldSrc games and mods (Half-Life 1, Counter-Strike 1.6, community mods) at locked **120+ FPS** across Android, Windows, and Linux — starting with a laser-focused **Vulkan** backend while keeping a thin RHI seam for future backends (DirectX 12, Metal).

## Current Status — `v0.8.8` (PRE-0.9.0 Gate Complete)

- **Vulkan World, FPS Uncapper & Performance:** Full BSP v30 world rendering with overbright lightmaps, animated lightstyles, custom TGA skyboxes, PVS culling, dedicated alpha/additive translucent brush pipelines (`rendermode 2` glass & `rendermode 5` light cones), dynamic impact sparks, oriented bullet-hole decals, **live FPS Uncapper (`gl_vsync 0` / `fps_max` with `IMMEDIATE`/`MAILBOX` swapchain switching)**, **8x anisotropic texture filtering**, and **`VkPipelineCache` disk persistence**.
- **Authentic GoldSrc Models & Weapons:** Native MDL v10 parser with RLE bone animation, SLERP interpolation, external `*t.mdl` texture models, and external `*01.mdl`–`*08.mdl` sequence groups — powering first-person weapon viewmodels (`v_*.mdl`), 3D world pickups (`w_*.mdl`), multiplayer player models (`player/*.mdl`), and animated NPCs.
- **Campaign World Simulation & Physics:** GoldSrc player movement & BSP clip-hull collision (including exact submodel clip hulls for hollow trams, doors, solid metal fences/grates/ladder backs via `func_wall`), smooth `func_tracktrain` / `func_train` with HLSDK `wheels` lookahead & rotational player carry, `func_plat` / `func_platrot` elevators, `trigger_auto` / `trigger_relay` / `multi_manager` map logic, water, ladders, breakables, and chargers.
- **NPCs, Combat & Save/Load:** `monster_*` NPC spawning, hostile AI (aggro/chase/attack/damage/death), friendly `[E] USE` Follow/Wait interaction, authentic per-monster Half-Life WAV playback, and full `GSR_SAVE_V1` Save/Load (`save`/`load` console commands, Desktop `F6`/`F9`, Android Menu).
- **Full 10-Weapon Arsenal, Alt-Fire & HEV Flashlight:** All 10 classic Half-Life weapons (Crowbar, 9mm, .357, SPAS-12, MP5, Hand Grenade, Crossbow, RPG, Tau Cannon/Gauss, Gluon Gun/Egon) with secondary fire (SPAS-12 double-barrel, MP5 M203 grenade, Gauss charged blast) and toggleable HEV flashlight (`F` / `impulse 100` / Android `FLSH`) with spotlight cone shader & battery drain/recharge.
- **Native PC & Android FPS Controls:** Locked/hidden-cursor FPS mouse look on Windows & Linux (`LMB` Fire, `RMB` Alt-Fire, `F` Flashlight, `1`–`0` weapons, `ESC` Menu with `CHAPTERS / MAPS`, `OPTIONS & TOOLS`, and `JOIN SERVER` LAN browser) plus Android drag-to-aim on `FIRE`, visual left-side thumbstick, and lifecycle-safe dialogs.
- **Audio, HUD & LAN Multiplayer:** 3D spatial WAV audio mixer, 2D orthographic GoldSrc HUD + console + main menu, and authoritative UDP client/server multiplayer with delta snapshots, reliable chat, and `A2S_INFO` LAN discovery.
- **Cross-Platform Builds:** Prebuilt **Android (`arm64-v8a` APK)** with Storage Access Framework (`/valve/` folder mounting), **Windows x64**, and **Linux x64** binaries published on [GitHub Releases](https://github.com/Orstkhoy/goldsrc-reborn/releases).

## Core Design Pillars

1. **Vulkan-First Thin RHI (`gsr::rhi`)**
   - **Vulkan** across **Android**, **Windows**, and **Linux** via `volk` + `Vulkan-Headers` — one high-performance modern graphics backend to build and polish first.
   - Designed from Day 1 for **tile-based mobile GPUs** (Adreno, Mali, Xclipse) with explicit render-pass load/store actions and compact push constants (`<= 128 bytes`).
   - **Batched BSP World & Dynamic Buffers:** Eliminates legacy GoldSrc draw-call and lightmap-atlas bottlenecks with double-buffered dynamic vertex streams.
   - **Future-Ready Shaders & RHI:** Compiled **SPIR-V** shaders with a clean RHI interface so **DirectX 12** (Windows) and **Metal** can be plugged in later without touching game or world code.

2. **Toggleable Visual Modes**
   - **Authentic GoldSrc Mode:** Faithful overbright lightmaps, classic texture filtering, skyboxes, and fog.
   - **Modern Enhanced Mode (Planned):** Dynamic shadows (sun + flashlight), optional PBR material overrides loaded alongside WAD3/BSP textures, and modern anti-aliasing/upscaling.

3. **Clean GoldSrc Compatibility Layer**
   - Strictly isolated **C-ABI compatibility bridge** (`engine/compat`) so legacy `cl_dlls` / `dlls` game libraries never leak global state into the modern engine core.
   - Native binary parsers for **BSP v30**, **WAD3**, **MDL v10** (with external `*t.mdl` and `*01.mdl` sequence groups), **SPR v2**, **TGA**, and **WAV**.

4. **Android-First Engineering**
   - Native C++20 NDK core + thin Kotlin launcher targeting `arm64-v8a` with native Vulkan.
   - Explicit tile-memory budgeting, 90/120Hz frame pacing, Storage Access Framework (SAF) `/valve/` mounting with automatic asset preloading, customizable touch HUD, and controller support.

## Architecture Overview

```text
+-------------------------------------------------------------------+
|                     Platform Launchers                            |
|     Desktop (Windows / Linux)       Android (Kotlin + NDK)        |
+-------------------------------------------------------------------+
|                     Engine Runtime & Core (C++20)                 |
|   Job System  |  Async VFS (Dir/WAD3/PAK/SAF)  |  Logging & CVar  |
+-------------------------------------------------------------------+
|  World Sim, Physics, Audio, UI, Net  |  Formats (BSP/WAD/MDL/SPR) |
+-------------------------------------------------------------------+
|                     Thin Modern RHI (gsr::rhi)                    |
|                     Compiled SPIR-V Shaders                       |
+---------------------------------+---------------------------------+
|          Vulkan Backend         |      Future RHI Backends        |
|    (Android / Windows / Linux)  |     (DirectX 12, Metal...)      |
+---------------------------------+---------------------------------+
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/ROADMAP.md](docs/ROADMAP.md), and [AGENTS.md](AGENTS.md) for the technical design, release-by-release roadmap, and contributor / AI agent handoff guide.

## Repository Structure

| Path | Description |
| --- | --- |
| `engine/core/` | Multithreaded job system, logging (stdout + Android logcat), CVar/console, and Virtual File System (VFS) |
| `engine/rhi/` | Thin modern RHI abstraction plus **Vulkan** and **Null** (headless/CI) backends |
| `engine/formats/` | Clean C++20 binary loaders for GoldSrc formats (`BSP v30`, `WAD3`, `MDL v10`, `SPR v2`, `TGA`, `WAV`) |
| `engine/physics/` | BSP v30 clip-hull collision (world + submodel hulls) and GoldSrc player movement |
| `engine/world/` | Interactive brush entities (doors, plats, trains, triggers, fences), weapons, pickups, NPCs, and Save/Load |
| `engine/audio/` | 3D spatial WAV audio mixer and sound playback |
| `engine/ui/` | 2D orthographic GoldSrc HUD, main menu, scoreboard, and console overlay |
| `engine/net/` | Authoritative UDP client/server multiplayer, delta snapshots, and `A2S_INFO` LAN scanner |
| `engine/compat/` | Isolated C-ABI compatibility bridge for classic GoldSrc game DLLs/SOs |
| `engine/runtime/` | High-level `Engine` orchestrator wiring core, VFS, world, physics, audio, UI, net, and RHI |
| `shaders/` | GLSL shaders compiled to SPIR-V for Vulkan (world, translucent/additive, skybox, sprites, HUD) |
| `platform/desktop/` | Windows (Win32) & Linux (X11) Vulkan launcher |
| `platform/android/` | Android Gradle + Kotlin + NDK project targeting `arm64-v8a` with Vulkan and SAF |
| `tests/` | Automated CTest suite covering VFS, formats, physics, world simulation, NPCs, Save/Load, net, and RHI |

## Building

### Prerequisites
- **CMake 3.25+** and **Ninja** (or Visual Studio 2022 on Windows)
- **C++20 compiler** (MSVC 19.36+, Clang 16+, or GCC 12+)
- **glslangValidator / glslang** for SPIR-V shader compilation
- **Vulkan SDK** on Desktop (optional; Vulkan headers + `volk` are fetched automatically via CMake)
- **Android NDK r26+** (for `platform/android`)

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

## License

MIT License — see [LICENSE](LICENSE).
*(Note: Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not included in this repository.)*

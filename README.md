# GoldSrc Reborn (`goldsrc-reborn`)

A modern, clean-room **C++20** successor to **Xash3D-FWGS**, built around a native **Vulkan 1.3** renderer, multithreaded job system, and **Android-first** performance.

> **Goal:** Run classic GoldSrc games and mods (Half-Life 1, Counter-Strike 1.6, community mods) at locked **120+ FPS** across Android, Windows, and Linux — starting with a laser-focused **Vulkan** backend while keeping a thin RHI seam for future backends (DirectX 12, Metal).

---

## Core Design Pillars

1. **Vulkan-First Thin RHI (`gsr::rhi`)**
   - **Vulkan 1.3** across **Android**, **Windows**, and **Linux** — one high-performance modern graphics backend to build and polish first.
   - Designed from Day 1 for **tile-based mobile GPUs** (Adreno, Mali, Xclipse) with explicit render-pass load/store actions and `VK_KHR_dynamic_rendering`.
   - **Bindless & Batched BSP World Drawing:** Eliminates legacy GoldSrc draw-call and lightmap-atlas bottlenecks.
   - **Future-Ready Shaders & RHI:** Unified HLSL/Slang shaders compiled to **SPIR-V** today, with a clean RHI interface so **DirectX 12** (Windows) and **Metal** can be plugged in later without touching game or world rendering code.

2. **Toggleable Visual Modes**
   - **Authentic GoldSrc Mode:** Faithful overbright lightmaps, classic texture filtering, skyboxes, and fog.
   - **Modern Enhanced Mode (Planned):** Dynamic shadows (sun + flashlight), optional PBR material overrides loaded alongside WAD3/BSP textures, smooth high-FPS MDL v10 bone interpolation, and modern anti-aliasing/upscaling.

3. **Clean GoldSrc Compatibility Layer**
   - Strictly isolated **C-ABI compatibility bridge** (`engine/compat`) so legacy `cl_dlls` / `dlls` game libraries never leak global state into the modern engine core.
   - Native binary parsers for **BSP v30**, **WAD3**, **MDL v10**, and **SPR**.

4. **Android-First Engineering**
   - Native C++20 NDK core + thin Kotlin launcher targeting `arm64-v8a` with native Vulkan.
   - Explicit tile-memory budgeting, 90/120Hz frame pacing (Swappy), Storage Access Framework (SAF) game-folder mounting, customizable touch HUD, and controller + gyro aiming.

---

## Architecture Overview

```text
+-------------------------------------------------------------------+
|                     Platform Launchers                            |
|     Desktop (Windows / Linux)       Android (Kotlin + NDK)        |
+-------------------------------------------------------------------+
|                     Engine Runtime & Core (C++20)                 |
|   Job System  |  Async VFS (Dir/WAD3/PAK/SAF)  |  Logging & CVar  |
+-------------------------------------------------------------------+
|  GoldSrc Formats (BSP30 / WAD3 / MDL10)  |  Isolated GoldSrc ABI  |
+-------------------------------------------------------------------+
|                     Thin Modern RHI (gsr::rhi)                    |
|                HLSL / Slang Shaders -> SPIR-V                     |
+---------------------------------+---------------------------------+
|        Vulkan 1.3 Backend       |      Future RHI Backends        |
|    (Android / Windows / Linux)  |     (DirectX 12, Metal...)      |
+---------------------------------+---------------------------------+
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/ROADMAP.md](docs/ROADMAP.md), and [AGENTS.md](AGENTS.md) for the technical design, release-by-release roadmap, and contributor / AI agent handoff guide.

---

## Repository Structure

| Path | Description |
| --- | --- |
| `engine/core/` | Multithreaded job system, logging (stdout + Android logcat), and Virtual File System (VFS) |
| `engine/rhi/` | Thin modern RHI abstraction plus **Vulkan** and **Null** (headless/CI) backends |
| `engine/formats/` | Clean C++20 binary loaders for GoldSrc formats (`BSP v30`, `WAD3`, `MDL v10`) |
| `engine/compat/` | Isolated C-ABI compatibility bridge for classic GoldSrc game DLLs/SOs |
| `engine/runtime/` | High-level `Engine` orchestrator wiring core, VFS, job system, and RHI |
| `shaders/` | HLSL/Slang shaders targeting SPIR-V for Vulkan (portable to DXIL later) |
| `platform/desktop/` | Windows & Linux launcher CLI |
| `platform/android/` | Android Gradle + Kotlin + NDK project targeting `arm64-v8a` with Vulkan |
| `tests/` | Automated CTest suite covering VFS, job system, format parsers, and RHI bring-up |

---

## Building

### Prerequisites
- **CMake 3.25+** and **Ninja** (or Visual Studio 2022 on Windows)
- **C++20 compiler** (MSVC 19.36+, Clang 16+, or GCC 12+)
- **Vulkan SDK** on Desktop (auto-detected by CMake; Android NDK bundles Vulkan headers automatically)
- **Android NDK r26+** (for `platform/android`)

### Quick Start (Desktop)

```bash
# Configure (auto-detects Vulkan SDK if installed; falls back cleanly to Null RHI for headless tests)
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build
cmake --build build --parallel

# Run unit tests
ctest --test-dir build --output-on-failure

# Run desktop launcher
./build/goldsrc_reborn --backend=vulkan --game=valve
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
*(Note: Original Half-Life / GoldSrc game assets are proprietary to Valve Corporation and are not included in this repository.)*

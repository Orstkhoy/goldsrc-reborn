# GoldSrc Reborn (`goldsrc-reborn`)

A modern, clean-room **C++20** successor to **Xash3D-FWGS**, built around a native **Vulkan** renderer, multithreaded job system, authentic GoldSrc physics, and **Android-first** performance.

> **Current Release: `v0.4.0`** — Runs real GoldSrc `BSP v30` maps with baked RGB lightmaps, PVS visibility culling, 6-sided `TGA` skyboxes, animated `MDL v10` studio models (including `*T.mdl`), `SPR v2` sprite billboards, authentic `pm_shared` Hull 1/3 physics, and a full CVar/Console + `.cfg` system across **Android (`arm64-v8a`)**, **Windows**, and **Linux**.

---

## Shipped Highlights (`v0.4.0`)

1. **Vulkan-First Thin RHI (`gsr::rhi`)**
   - **Vulkan 1.1+ Runtime via `volk`:** Runs natively across **Android**, **Windows**, and **Linux** using auto-fetched Khronos `Vulkan-Headers` and `volk` (zero LunarG Vulkan SDK installation required), plus a headless **Null** RHI backend for automated CI testing.
   - **Mobile Tile-GPU Friendly:** Detects Adreno / Mali / PowerVR adapters, keeps push constants within mobile 128-byte budgets, and uses explicit render-pass load/store actions.
   - **GLSL -> SPIR-V Shader Pipeline:** World, skybox, sprite, and demo shaders in `shaders/world/*.{vert,frag}` compile automatically at CMake build time via `glslangValidator` or `glslc` into SPIR-V bytecode embedded as C++20 headers (`cmake/EmbedSpv.cmake`). Keeps a clean `gsr::rhi` abstraction seam for future DirectX 12 and Metal backends.

2. **GoldSrc World Renderer (`BSP v30` + `WAD3` + PVS)**
   - **Batched World Geometry & Packed Lightmap Atlas:** Builds texture-batched world meshes (including brush submodels), packs RGB lightmaps into a 2048x2048 atlas with 1px gutter padding, and supports authentic **Classic Overbright** (`r_overbright`) and fullbright (`r_fullbright`) toggles.
   - **Lump 4 RLE PVS Visibility Culling:** Decompresses GoldSrc RLE Potentially Visible Set rows per BSP leaf and merges visible `MarkSurfaces` draw ranges per frame (toggleable at runtime via `r_novis 1`).
   - **GoldSrc Surface Effects:** `{` alpha-cutout textures (e.g. grates/fences), animated `!`/`*` liquid UV ripples, and embedded/external `WAD3` paletted texture decoding.
   - **Bundled Original Open-Source Map (`gsr_testchamber.bsp`):** Boots straight into a playable Black Mesa-inspired test chamber with stairs, jumpable hazard pedestal, `{` grate railing, `!water` pool, ClipNode hulls, and valid PVS.

3. **6-Sided `TGA` Skyboxes, Animated `MDL v10` & `SPR v2` Billboards**
   - **`TGA` Skyboxes (`gfx/env/<skyname>{rt,bk,lf,ft,up,dn}.tga`):** Uncompressed & RLE-compressed 24/32-bit TGA decoder (including orientation and horizontal-flip descriptor bits) feeding a dedicated depth-tested Vulkan skybox pass driven by `worldspawn` `skyname`, with procedural gradient fallback.
   - **Animated `MDL v10` Studio Models (`IDST`) + External `*T.mdl`:** Parses bone hierarchies, `mstudioseqdesc_t` sequences, and RLE `mstudioanim_t` streams; evaluates smooth 120Hz+ poses using shortest-arc quaternion SLERP; skins vertices per frame into a dynamic Vulkan vertex buffer; and resolves external `*T.mdl` texture packages automatically.
   - **`SPR v2` (`IDSP`) Sprite Billboards:** Full decoder supporting `Normal`, `Additive`, `IndexAlpha`, and `AlphaTest` formats, `SPR_SINGLE` & `SPR_GROUP` frame intervals, and all 5 GoldSrc sprite orientations, rendered for `env_sprite` and `env_glow` entities through dedicated alpha-blended (back-to-front depth-sorted) and additive Vulkan pipelines.

4. **Authentic GoldSrc Physics (`gsr::physics`) & Hardened VFS**
   - **BSP ClipNode Hull Collision & `pm_shared` Movement:** Hull 1 (standing 32x32x72) and Hull 3 (crouching 32x32x36) tracing with accurate active-hull backoff, configurable gravity (`sv_gravity`), ground friction, 18-unit stair step-up, wall sliding, crouching with headroom checks, 30 ups air-strafing/bunnyhopping, and Walk/Noclip toggling.
   - **Priority-Layered Virtual File System (`gsr::core::Vfs`):** Supports host directories and in-memory file overlays, case-insensitive path resolution (for Linux/Android), prefix/extension listing, and strict path-traversal rejection.

5. **CVar Registry, Developer Console & `.cfg` Script Engine**
   - Case-insensitive, range-clamped, NaN/Inf-safe CVars with `Archive` / `ReadOnly` / `Cheat` flags and change callbacks.
   - GoldSrc script tokenizer supporting quotes, escaped quotes, `;` command chaining, `//` comments, startup `config.cfg` / `autoexec.cfg` execution, thread-safe `enqueue_command` queueing, and a depth-8 recursive `exec` guard.

---

## Console Commands & CVars

| CVar | Default | Range | Description |
| --- | --- | --- | --- |
| `sv_gravity` | `800` | `-2000 .. 10000` | World gravity in GoldSrc units/s^2 (updates `PlayerMove` immediately) |
| `r_fullbright` | `0` | `0 .. 1` | Render world and models without lightmap darkening |
| `r_overbright` | `1` | `0 .. 4` | Classic GoldSrc lightmap overbright (`0`=1.0x, `1`=classic 1.85x, `>1`=custom scale) |
| `cl_showpos` | `0` | `0 .. 1` | Show live player coordinates, view angles, and horizontal speed (`ups`) |
| `r_novis` | `0` | `0 .. 1` | Disable BSP PVS visibility culling (`0`=PVS on, `1`=draw all leaves) |

| Command | Usage | Description |
| --- | --- | --- |
| `map` | `map <mapname>` | Load a BSP v30 map from VFS/disk (e.g. `map gsr_testchamber`) |
| `noclip` | `noclip [0\|1]` | Toggle or set fly-through noclip mode |
| `status` | `status` | Print loaded map, player pos/speed, skybox, PVS leaf/batches, models, and sprites |
| `exec` | `exec <cfgfile>` | Execute a `.cfg` script file from the VFS (max recursion depth 8) |
| `toggle` | `toggle <cvar> [a b]` | Toggle a CVar between `0`/`1` or two custom values |
| `echo` | `echo <text...>` | Print text to console scrollback |
| `find` | `find <substring>` | Search registered commands and CVars by substring |
| `cvarlist` | `cvarlist [prefix]` | List CVars and current values |
| `cmdlist` | `cmdlist [prefix]` | List registered console commands |
| `clear` | `clear` | Clear console scrollback |

---

## Architecture Overview

```text
+-------------------------------------------------------------------+
|                     Platform Launchers                            |
|   Desktop (Win32 / Linux X11 / CLI)   Android (Kotlin + NDK SAF)  |
+-------------------------------------------------------------------+
|                     Engine Runtime & Core (C++20)                 |
|  Job System | VFS (Dir + Memory) | CVar Registry & Console (.cfg) |
+-------------------------------------------------------------------+
| Formats (BSP30/PVS, WAD3, MDL10, SPR2, TGA) | Physics (pm_shared) |
|                    Isolated GoldSrc C-ABI Bridge                  |
+-------------------------------------------------------------------+
|                     Thin Modern RHI (gsr::rhi)                    |
|        GLSL Shaders -> SPIR-V (Embedded via EmbedSpv.cmake)       |
+---------------------------------+---------------------------------+
|   Vulkan 1.1+ Backend (volk)    |    Null RHI & Future Backends   |
|    (Android / Windows / Linux)  |     (CI Headless, DX12, Metal)  |
+---------------------------------+---------------------------------+
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and [docs/ROADMAP.md](docs/ROADMAP.md) for the full technical design and milestone history.

---

## Repository Structure

| Path | Description |
| --- | --- |
| `engine/core/` | Multithreaded job system, logging (stdout + Android logcat + sink), VFS (host + memory overlays), CVar registry, and Console + `.cfg` parser |
| `engine/rhi/` | Thin modern RHI abstraction plus **Vulkan** (`volk`) and **Null** (headless/CI) backends |
| `engine/formats/` | Clean C++20 binary loaders for `BSP v30` (mesh, lightmaps, PVS, entities), `WAD3`, animated `MDL v10` (`+ *T.mdl`), `SPR v2`, `TGA` skyboxes, and `gsr_testchamber.bsp` generator |
| `engine/physics/` | GoldSrc `BSP v30` ClipNode Hull 1/3 collision world and `pm_shared` player movement |
| `engine/compat/` | Isolated C-ABI compatibility bridge header boundary for classic GoldSrc game DLLs/SOs |
| `engine/runtime/` | High-level `Engine` orchestrator wiring core, VFS, CVars/Console, physics, formats, PVS, studio skinning, sprite billboards, and RHI |
| `shaders/world/` | GLSL shaders (`bsp_world`, `skybox`, `sprite`, `demo_scene`) compiled to SPIR-V at build time |
| `platform/desktop/` | Windows (Win32 + Vulkan) & Linux (X11 + Vulkan) launcher + headless CLI |
| `platform/android/` | Android Gradle + Kotlin + NDK project targeting `arm64-v8a` with native Vulkan & SAF Game Folder picker |
| `tools/` | `gsr_export_testmap` utility to export standalone `gsr_testchamber.bsp` |
| `tests/` | Automated CTest suite covering core, VFS security, CVars/Console, WAD3, TGA/skyboxes, SPR2, animated MDL10 + `*T.mdl`, BSP30 PVS culling, and Hull 1/3 physics |

---

## Building

### Prerequisites
- **CMake 3.22+** and **Ninja** (or Visual Studio 2022 on Windows)
- **C++20 compiler** (MSVC 19.36+, Clang 16+, or GCC 12+)
- **GLSL-to-SPIR-V compiler** (`glslangValidator` / `glslang-tools` or `glslc`) for Vulkan graphics pipelines
- **Linux Desktop (optional):** `libx11-dev` for windowed X11 mode
- **Android (optional):** JDK 17, Android SDK API 35, and Android NDK r26+ (for `platform/android`)
- *(No separate LunarG Vulkan SDK install is required — `Vulkan-Headers` and `volk` are fetched automatically by CMake when `GSR_ENABLE_VULKAN=ON`.)*

### Quick Start (Desktop)

```bash
# Configure (fetches Vulkan-Headers + volk and compiles GLSL shaders -> SPIR-V)
cmake -B build -DCMAKE_BUILD_TYPE=Release -DGSR_ENABLE_VULKAN=ON

# Build
cmake --build build --parallel

# Run unit tests
ctest --test-dir build --output-on-failure

# Run desktop launcher (boots bundled gsr_testchamber.bsp, or pass any .bsp file)
./build/goldsrc_reborn
./build/goldsrc_reborn --map=path/to/map.bsp --game=valve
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

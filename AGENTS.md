# AGENTS.md — Guide for AI Agents & Contributors

Welcome to **`goldsrc-reborn`** — a modern, clean-room **C++20** successor to **Xash3D-FWGS**, built natively on **Vulkan** for **Android** and **Desktop (Windows / Linux)**.

Read this file before making architectural changes or picking up the next release milestone.

---

## 1. Where to Find the Plan
- **Next Release & Deliverables:** [docs/ROADMAP.md](docs/ROADMAP.md) — always pick the next unshipped release (`v0.4.0`, `v0.5.0`, ...) and satisfy all listed deliverables and acceptance criteria before tagging.
- **Technical Architecture:** [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)

---

## 2. Strict Module Dependency Graph (Keep Acyclic!)

```text
gsr_core       (types, math, log, vfs, job_system)
   ↑
gsr_formats    (bsp30, wad3, mdl10, tga, spr, test_map_gen)
   ↑
gsr_physics    (bsp_collision, player_move)
   ↑
gsr_rhi        (rhi interface, vulkan via volk, null backend)   <-- depends ONLY on gsr_core!
   ↑
gsr_compat     (isolated GoldSrc C-ABI headers/bridge)
   ↑
gsr_runtime    (Engine orchestrator wiring core + formats + physics + rhi + compat)
   ↑
platform/      (desktop Win32/X11 launcher, android Kotlin+JNI shell, tools/, tests/)
```

**Rules:**
- Never make `gsr_formats` depend on `gsr_physics`, or `gsr_rhi` depend on `gsr_formats`.
- Keep all legacy GoldSrc C structs/function pointers strictly isolated inside `engine/compat/`.

---

## 3. Vulkan & Mobile GPU Rules
1. **Vulkan-First until `v0.9.0`:** Do not introduce DX12/Metal code before `v0.9.0`, but keep GPU calls behind `gsr::rhi::Device` so future backends remain drop-in.
2. **No LunarG SDK Dependency:** Vulkan headers and dynamic loading come from `FetchContent` (`KhronosGroup/Vulkan-Headers` `v1.3.296` + `zeux/volk` `vulkan-sdk-1.3.296.0`). Never `#include <vulkan/vulkan.h>` directly — always `#include <volk.h>`.
3. **Push Constants `<= 128 bytes`:** Android Mali/Adreno GPUs only guarantee 128 bytes of push constants. Enforce with `static_assert(sizeof(...) <= 128)`.
4. **Tile-Based Mobile GPU Hygiene:** Use `VK_ATTACHMENT_STORE_OP_DONT_CARE` for depth buffers, respect `surface_caps.currentTransform`, and check `supportedCompositeAlpha` (`OPAQUE` -> `INHERIT` fallback for Android).
5. **Shaders:** Author GLSL 450 in `shaders/world/` and register them via `gsr_compile_shader(...)` in `CMakeLists.txt`. They are compiled to SPIR-V at build time (`glslangValidator` / `glslc`) and embedded as `constexpr std::array<uint32_t, N>` headers via `cmake/EmbedSpv.cmake`.

---

## 4. Coordinate System Convention
- **GoldSrc on disk (`BSP`, `MDL`, `ClipNodes`, `PlayerMove`):** Right-handed **Z-up** (`+X` east, `+Y` north, `+Z` up).
- **Vulkan Rendering (`BspRenderVertex`, `Camera`):** Right-handed **Y-up** (`+X` right, `+Y` up, `-Z` forward).
- **Conversion (determinant `+1`, preserves triangle winding):**
  - `goldsrc_to_yup(x, y, z) = (x, z, -y)`
  - `yup_to_goldsrc(x, y, z) = (x, -z, y)`

---

## 5. Legal / Asset Rules
- **NEVER commit copyrighted Valve / Half-Life / CS 1.6 files** (`.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, `.dll`, `.so`).
- For tests and default launchable demos, extend our clean-room procedural generators (e.g. `engine/formats/src/test_map_gen.cpp`) or construct synthetic binary fixtures inside `tests/core_tests.cpp`.

---

## 6. Verification & Release Workflow
1. Always add unit tests in `tests/core_tests.cpp` for every new format parser, physics behavior, or subsystem.
2. Push to `main` and confirm all 3 CI jobs in `.github/workflows/ci.yml` pass:
   - `Linux (GCC + Vulkan + X11)`
   - `Windows (MSVC + Vulkan + Win32)`
   - `Android APK (arm64-v8a + Vulkan)`
3. Before tagging a new release (`vX.Y.Z`):
   - Bump `project(goldsrc_reborn VERSION X.Y.Z ...)` in `CMakeLists.txt`.
   - Bump `versionCode` and `versionName` in `platform/android/app/build.gradle.kts`.
   - Update release notes in `.github/workflows/release.yml` and mark the shipped release in `docs/ROADMAP.md`.
   - Push tag `git tag -a vX.Y.Z -m "..." && git push origin vX.Y.Z` — `.github/workflows/release.yml` automatically builds and publishes Windows `.zip`, Android `.apk`, Linux `.tar.gz`, and `gsr_testchamber.bsp`.

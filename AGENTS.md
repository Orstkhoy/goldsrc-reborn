# AGENTS.md — Guide for AI Agents & Contributors

Welcome to **`goldsrc-reborn`** — a modern, clean-room **C++20** successor to **Xash3D-FWGS**, built with a multi-backend RHI (**Vulkan**, **DirectX 12**, and **Metal**) for **Windows**, **Linux**, **macOS**, and **Android**.

Read this file before making architectural changes or picking up the next release milestone.

---

## 1. Where to Find the Plan
- **Next Release & Deliverables:** [docs/ROADMAP.md](docs/ROADMAP.md) — always pick the next unshipped release and satisfy all listed deliverables and acceptance criteria before tagging.
- **Playability & Compatibility:** [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md)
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
gsr_rhi        (rhi interface, vulkan via volk, dx12, metal, null backend)   <-- depends ONLY on gsr_core!
   ↑
gsr_compat     (isolated GoldSrc C-ABI headers/bridge)
   ↑
gsr_ai         (shared C++20 AI core: nav_graph, perception, human_motor, utility_ai, squad_blackboard)
   ↑
gsr_world      (world_simulation, weapons, mod_weapons, cs_match)
   ↑
gsr_runtime    (Engine orchestrator wiring core + formats + physics + rhi + compat + world + net + ui)
   ↑
platform/      (desktop Win32/X11/macOS launcher, android Kotlin+JNI shell, tools/, tests/)
```

**Rules:**
- Never make `gsr_formats` depend on `gsr_physics`, or `gsr_rhi` depend on `gsr_formats`.
- Keep all legacy GoldSrc C structs/function pointers strictly isolated inside `engine/compat/`.
- Never name any enum enumerator `None` in headers included alongside X11 (`#define None 0L`).

---

## 3. GPU & Mobile Hygiene Rules
1. **RHI Abstraction:** Keep all rendering calls behind `gsr::rhi::Device` so Vulkan, DirectX 12, Metal, and Null backends stay in parity.
2. **No LunarG SDK Dependency:** Vulkan headers and dynamic loading come from `FetchContent` (`KhronosGroup/Vulkan-Headers` `v1.3.296` + `zeux/volk` `vulkan-sdk-1.3.296.0`). Never `#include <vulkan/vulkan.h>` directly — always `#include <volk.h>`.
3. **Push Constants `<= 128 bytes`:** Android Mali/Adreno GPUs only guarantee 128 bytes of push constants. Enforce with `static_assert(sizeof(...) <= 128)`.
4. **Tile-Based Mobile GPU Hygiene:** Use `VK_ATTACHMENT_STORE_OP_DONT_CARE` for depth buffers, respect `surface_caps.currentTransform`, and check `supportedCompositeAlpha` (`OPAQUE` -> `INHERIT` fallback for Android).
5. **Shaders:** Author GLSL 450 in `shaders/world/` and register them via `gsr_compile_shader(...)` in `CMakeLists.txt`. They are compiled to SPIR-V at build time (`glslangValidator` / `glslc`) and embedded as `constexpr std::array<uint32_t, N>` headers via `cmake/EmbedSpv.cmake`.

---

## 4. Coordinate System Convention
- **GoldSrc on disk (`BSP`, `MDL`, `ClipNodes`, `PlayerMove`):** Right-handed **Z-up** (`+X` east, `+Y` north, `+Z` up).
- **Rendering (`BspRenderVertex`, `Camera`):** Right-handed **Y-up** (`+X` right, `+Y` up, `-Z` forward).
- **Conversion (determinant `+1`, preserves triangle winding):**
  - `goldsrc_to_yup(x, y, z) = (x, z, -y)`
  - `yup_to_goldsrc(x, y, z) = (x, -z, y)`

---

## 5. Legal / Asset Rules
- **NEVER commit copyrighted Valve / Half-Life / CS 1.6 files** (`.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, `.dll`, `.so`).
- For tests, extend our clean-room procedural generators (e.g. `engine/formats/src/test_map_gen.cpp`) or construct synthetic binary fixtures inside the per-domain suites in `tests/` (`test_core_formats.cpp`, `test_world_physics.cpp`, `test_multiplayer_ui.cpp`, `test_ai_bots.cpp`).

---

## 6. Versioning & Release Naming System
Every update follows a strict, predictable versioning and naming scheme:

### Version Tiers
- **Hotfix (`v0.X.Y.Z`, e.g. `v0.10.0.1`)**: Bugfixes of currently existing features only — zero new features, zero UI overhauls, zero config-breaking changes. Ship promptly whenever a crash/blocker or a batch of bug reports is resolved.
- **Feature Update (`v0.X.Y`, e.g. `v0.10.1`)**: New features within the current milestone without a full milestone goal change (e.g. map vehicles & mounted cannons).
- **Milestone Update (`v0.X.0`, e.g. `v0.10.0`, `v0.11.0`)**: Major milestone overhaul with a new primary goal (e.g. Smart Bots Overhaul, Playable Half-Life 1 Campaign).
- **Full Release (`v1.0.0`)**: Half-Life 1 Campaign, Half-Life 1 Deathmatch, Counter-Strike 1.6, and Multiplayer are all solidly playable and stable.
- **Android `versionCode`**: Always increment by `+1` on **every** release (including hotfixes), since Android requires strictly increasing integer version codes.

### Release Naming & Notes Format
- **Hotfix Title**: `v0.9.x.y — <Type> Hotfix` (e.g. `v0.9.6.1 — Gameplay Hotfix`, `v0.9.6.2 — Crash Hotfix`).
- **Feature Update Title**: `v0.9.x — <Short Theme>` (e.g. `v0.9.7 — Deathmatch & Bot Parity`).
- **GitHub Release Notes**: Structure every release with clear sections: **Fixed** (linking `#issue` numbers), **Added**, **Changed**, and **Known Issues**.

---

## 7. Verification & Release Workflow
1. **Lock Scope & Link Issues**: Confirm the exact issues/features for the release before coding. Reference `Fixes #N` in commit messages so GitHub auto-closes resolved bug reports on push.
2. **Add Unit Tests**: Add regression tests in the matching domain suite under `tests/` (`test_core_formats.cpp`, `test_world_physics.cpp`, `test_multiplayer_ui.cpp`, `test_ai_bots.cpp` via `test_harness.hpp`) for every bug fix, format parser, physics behavior, or subsystem change, and confirm local `ctest --parallel` passes 100%.
3. **Bump Version Strings**:
   - `project(goldsrc_reborn VERSION ...)` in `CMakeLists.txt` (note: CMake supports up to 4 numeric components `MAJOR.MINOR.PATCH.TWEAK`).
   - `versionCode` (+1) and `versionName` in `platform/android/app/build.gradle.kts`.
   - `GSR_VERSION_LABEL` in `platform/desktop/main.cpp` and `platform/desktop/main_macos.mm`.
   - Default `version_label` in `engine/runtime/include/gsr/runtime/engine.hpp` and `engine/ui/include/gsr/ui/hud_renderer.hpp`.
4. **Sync Docs**:
   - Update `README.md` (download filenames, What's New section, and the Early Alpha Playability Status table if any mode's status changed).
   - Sync `docs/COMPATIBILITY.md` and `docs/ROADMAP.md`.
   - Update release notes in `.github/workflows/release.yml`.
5. **Verify All 4 Platforms in CI & Release**:
   - Push to `main` and confirm all 4 CI jobs in `.github/workflows/ci.yml` pass (`Linux x64`, `Windows x64`, `macOS arm64`, `Android arm64-v8a`).
   - Push annotated tag `git tag -a vX.Y.Z[.W] -m "..." && git push origin vX.Y.Z[.W]` and verify `.github/workflows/release.yml` succeeds and publishes all 4 platform artifacts before reporting completion.

## 8. Repository Hygiene & Organization Rules
- **Keep `README.md` Short:** Only list the **latest release** (3–5 bullets) directly in `README.md` plus a compact `<details>` table for recent versions. Put full release notes in `CHANGELOG.md`.
- **Update `CHANGELOG.md` on Every Release:** Add the new version section at the top of `CHANGELOG.md` whenever tagging `v0.9.x` or `v0.9.x.y`.
- **Pre-Release Smoke Test:** Review `docs/PLAYTEST_CHECKLIST.md` before tagging any release.
- **GitHub Organization:** Assign every open issue a descriptive title, area label(s) (`multiplayer`, `cs1.6`, `hl1-dm`, `campaign`, `launcher`, `physics`, `rhi`, `friends`, `audio`, `android`), and a target Milestone (`v0.9.7`, `v0.10.0`, etc.).

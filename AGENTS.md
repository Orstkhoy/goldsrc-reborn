# AGENTS.md — Guide for AI Agents & Contributors

Welcome to **`goldsrc-reborn`** — a modern, clean-room **C++20** successor to **Xash3D-FWGS**, built with a multi-backend RHI (**Vulkan**, **DirectX 12**, **Apple Metal**, and headless **Null**) for **Windows**, **Linux**, **macOS**, and **Android**.

Read this file before making architectural changes or picking up the next release milestone.

---

## 1. Documentation Map ("One Fact, One File")

To prevent version drift across Markdown files, keep each class of information in its single authoritative location:

- **Documentation Hub:** [docs/README.md](docs/README.md) — central index of all project docs, specs, and operational runbooks.
- **Upcoming Releases & Milestones:** [docs/ROADMAP.md](docs/ROADMAP.md) — forward-first scope and acceptance criteria (`v0.10.3` → `v1.0.0`) plus a compact shipped milestone index.
- **Full Version History:** [CHANGELOG.md](CHANGELOG.md) — detailed per-release notes from `v0.1.0` onward (`README.md` carries only the single latest release summary + a compact `<details>` table).
- **Playability & Platform Matrix:** [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md)
- **Technical Architecture & Module Split:** [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and subsystem specs under [`docs/specs/`](docs/README.md#3-subsystem-design-specifications) ([`BOT_AI_DESIGN.md`](docs/specs/BOT_AI_DESIGN.md), [`SHADERS_AND_RHI.md`](docs/specs/SHADERS_AND_RHI.md), [`FRIENDS_AND_INVITES.md`](docs/specs/FRIENDS_AND_INVITES.md)).
- **Release & Playtest Operations:** [docs/operations/RELEASE_PLAYBOOK.md](docs/operations/RELEASE_PLAYBOOK.md) and [docs/operations/PLAYTEST_CHECKLIST.md](docs/operations/PLAYTEST_CHECKLIST.md).
- **Security Disclosure Policy:** [SECURITY.md](SECURITY.md)

---

## 2. Strict Module Dependency Graph (Keep Acyclic!)

```text
gsr_core       (types, math, log, vfs [loose + .pak + SAF], job_system, cvar)
   ↑
gsr_formats    (bsp30, wad3, mdl10, tga, spr, mod_manifest, test_map_gen)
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
gsr_runtime    (Engine orchestrator + gsr_engine_ffi C-ABI library)
   ↑
platform/      (desktop Win32/X11/macOS host, Windows Rust launcher, Android Kotlin+Compose+JNI shell, tools/, tests/)
```

**Rules:**
- Never make `gsr_formats` depend on `gsr_physics`, or `gsr_rhi` depend on `gsr_formats`.
- Keep all `Vk*`, `ID3D12*`, and `MTL*` symbols strictly inside `engine/rhi/src/`.
- Keep all legacy GoldSrc C structs/function pointers strictly isolated inside `engine/compat/`.
- Keep `engine/runtime/include/gsr/runtime/engine_ffi.h` and `platform/windows/launcher/src/ffi.rs` in strict ABI lockstep (`python3 tools/check_ffi_abi.py`).
- Never name any enum enumerator `None` in headers included alongside X11 (`#define None 0L`).

---

## 3. GPU & Mobile Hygiene Rules
1. **RHI Abstraction:** Keep all rendering calls behind `gsr::rhi::Device` so Vulkan, DirectX 12, Metal, and Null backends stay in parity (see [`docs/specs/SHADERS_AND_RHI.md`](docs/specs/SHADERS_AND_RHI.md)).
2. **No LunarG SDK Dependency:** Vulkan headers and dynamic loading come from `FetchContent` (`KhronosGroup/Vulkan-Headers` `v1.3.296` + `zeux/volk` `vulkan-sdk-1.3.296.0`). Never `#include <vulkan/vulkan.h>` directly — always `#include <volk.h>`.
3. **Push Constants `<= 128 bytes`:** Android Mali/Adreno GPUs only guarantee 128 bytes of push constants. Enforce with `static_assert(sizeof(...) <= 128)`.
4. **Tile-Based Mobile GPU Hygiene:** Use `VK_ATTACHMENT_STORE_OP_DONT_CARE` for transient depth buffers, keep `discard` out of opaque world pipelines so hardware Early-Z / HSR stays active, respect `surface_caps.currentTransform`, and check `supportedCompositeAlpha` (`OPAQUE` -> `INHERIT` fallback for Android).
5. **Shaders:** Author GLSL 450 in `shaders/` and register them via `gsr_compile_shader(...)` in `CMakeLists.txt`. Mirror vertex/uniform/blend/lighting changes across DX12 HLSL and Metal MSL.

---

## 4. Coordinate System Convention
- **GoldSrc on disk (`BSP`, `MDL`, `ClipNodes`, `PlayerMove`):** Right-handed **Z-up** (`+X` east, `+Y` north, `+Z` up).
- **Rendering (`BspRenderVertex`, `Camera`):** Right-handed **Y-up** (`+X` right, `+Y` up, `-Z` forward).
- **Conversion (determinant `+1`, preserves triangle winding):**
  - `goldsrc_to_yup(x, y, z) = (x, z, -y)`
  - `yup_to_goldsrc(x, y, z) = (x, -z, y)`

---

## 5. Legal / Asset Rules
- **NEVER commit copyrighted Valve / Half-Life / CS 1.6 files** (`.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, `.pak`, `.dll`, `.so`).
- For tests, extend our clean-room procedural generators (e.g. `engine/formats/src/test_map_gen.cpp`) or construct synthetic binary fixtures inside the per-domain suites under `tests/` (`test_core_formats.cpp`, `test_world_physics.cpp`, `test_multiplayer_ui.cpp`, `test_ai_bots.cpp`, and `test_game_dll.cpp`).

---

## 6. Versioning & Release Naming System

### Version Tiers
- **Hotfix (`v0.X.Y.Z`, e.g. `v0.10.2.2`, `v0.10.2.3`)**: Bugfixes, stability hardening, and performance optimizations of existing features — zero config-breaking changes. Ship promptly whenever crashes, regressions, or bug batches are resolved.
- **Feature Update (`v0.X.Y`, e.g. `v0.10.2`, `v0.10.3`)**: New gameplay or platform features within the current milestone (e.g. controllable map vehicles & mounted weapons).
- **Milestone Update (`v0.X.0`, e.g. `v0.10.0`, `v0.11.0`)**: Major milestone overhaul with a new primary goal (e.g. Smart Bots Overhaul, Playable Half-Life 1 Campaign).
- **Full Release (`v1.0.0`)**: Half-Life 1 Campaign, Half-Life 1 Deathmatch, Counter-Strike 1.6, and Multiplayer are all solidly playable and stable.
- **Android `versionCode`**: Always increment by `+1` on **every** release (including hotfixes), handled automatically by `python3 tools/bump_version.py`.

### Release Naming & Notes Format
- **Hotfix Title**: `v0.10.x.y — <Focus Areas> Hotfix` (e.g. `v0.10.2.2 — Multiplayer, Bot NavGraph, Audio & Launcher Hotfix`).
- **Feature Update Title**: `v0.10.x — <Short Theme>` (e.g. `v0.10.3 — Map Vehicles & Mounted Weapons`).
- **Changelog & Release Notes**: Add a `## vX.Y.Z[.W] — <Title>` section at the top of `CHANGELOG.md` linking resolved `#issue` numbers; `.github/workflows/release.yml` extracts that section automatically for GitHub Releases.

---

## 7. Engineering Workflow, PR Discipline & Releases

Follow the full step-by-step runbook in [**`docs/operations/RELEASE_PLAYBOOK.md`**](docs/operations/RELEASE_PLAYBOOK.md):

1. **Short PR Branches — Never Push Unverified Code Straight to `main`:**
   - Branch off `main` using a descriptive name (`fix/issue-42-corner-audio`, `feat/v0103-vehicles`, `chore/preflight`).
   - Open a PR into `main`, wait for all **5** CI checks (`Linux`, `Linux ASan/UBSan`, `Windows MSVC + Rust`, `macOS Metal`, `Android APK`) to pass, and **Squash & Merge** once green so `main` stays 100% releasable at all times.
2. **Keep PR Scope Tight (No Mega-Patches):**
   - Target **1 subsystem or 1–2 tightly related issues per PR**. Split cross-cutting work (e.g., VFS vs. RHI shaders vs. Bot AI vs. Netcode) into separate sequential PRs so regressions are easy to review and bisect.
   - Confirm target `#issue` numbers (using `Fixes #N` in PR body/commits) and never alter field `id:` keys or dropdown values in `.github/ISSUE_TEMPLATE/bug_report.yml` (coupled to `Engine::build_github_bug_url()`).
3. **Mandatory Preflight & Regression Tests:**
   - Every bugfix PR must add at least one regression test in the matching suite under `tests/` that fails without the fix.
   - Run **`python3 tools/preflight.py`** before pushing (verifies C++/Rust FFI ABI parity, RHI symbol isolation, zero proprietary assets, version lockstep, Rust launcher `cargo check`, and local `cmake --build` + `ctest` when configured).
4. **Decoupled Release PR & Tagging:**
   - Merge feature/fix PRs into `main` first.
   - Cut a small dedicated **Release PR** (`release/v<VER>`): run `python3 tools/bump_version.py <VER>`, sync `CHANGELOG.md` / `README.md` / `docs/COMPATIBILITY.md` / `docs/ROADMAP.md`, pass all 5 CI jobs, and squash-merge into `main`.
   - Only after `main` CI is 100% green, push an annotated tag (`git tag -a v<VER> -m "..." && git push origin v<VER>`) and confirm `.github/workflows/release.yml` publishes all 4 platform packages + `SHA256SUMS.txt`.

## 8. Repository Hygiene & Organization Rules
- **Keep `README.md` Focused:** Preserve the visual storefront layout; list only the **latest release** (3–5 bullets) directly in `README.md` plus the collapsible `<details>` table. Put full historical release notes in `CHANGELOG.md`.
- **Pre-Release Smoke Test:** Review [`docs/operations/PLAYTEST_CHECKLIST.md`](docs/operations/PLAYTEST_CHECKLIST.md) before tagging any release.
- **GitHub Issue Hygiene:** Assign every open issue a descriptive title, area label(s) (`multiplayer`, `cs1.6`, `hl1-dm`, `campaign`, `map-compat`, `launcher`, `physics`, `rhi`, `friends`, `audio`, `android`), and a target Milestone (`v0.10.3`, `v0.11.0`, etc.).


## For Orstkhoy's Agents
- **Always audit in the GoldSrc Reborn Notes Repository:** Ensure that all changes and future updates are audited and noted in the private repository that you can directly access.

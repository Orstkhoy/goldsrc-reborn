# GoldSrc Reborn — Development Roadmap

## `v0.1.0` — Foundation, CI & Live Vulkan Renderer (Shipped)
- [x] C++20 + CMake modular project architecture (`core`, `rhi`, `formats`, `compat`, `runtime`)
- [x] Thin `gsr::rhi` interface with **Vulkan 1.1+** (`Vulkan-Headers` + `volk`) and **Null** (headless/CI) backends
- [x] Automated GLSL -> SPIR-V shader compilation in CMake (`glslangValidator` / `glslc`) with embedded C++20 headers (`EmbedSpv.cmake`)
- [x] Native Vulkan swapchain & windowing on Desktop (Win32 + Linux X11) and Android (`ANativeWindow` / `SurfaceView`)
- [x] Automated GitHub Actions CI & Release workflows (Windows MSVC, Linux GCC + X11, Android NDK `arm64-v8a` APK)

## `v0.2.0` — GoldSrc World Renderer (`BSP v30` + `WAD3`) (Shipped)
- [x] Complete `BSP v30` geometry loader, brush submodels, and 2048x2048 RGB lightmap atlas packer (with 1px gutter padding)
- [x] `WAD3` 256-color palette-to-RGBA8 texture decoder (embedded + external `.wad` search) and `{` alpha-cutout support
- [x] Texture-batched Vulkan world rendering with authentic **Classic Overbright** lighting and fullbright toggle
- [x] Fly-camera walkthrough of real GoldSrc `.bsp` maps on Desktop & Android

## `v0.3.0` — Playable Physics, Models & Android Game Folder (Shipped)
- [x] Authentic GoldSrc `BSP v30` ClipNode hull collision (Hull 1 standing 32x32x72 & Hull 3 crouching 32x32x36)
- [x] Classic `pm_shared` player movement: gravity, ground friction, 18-unit stair climbing, wall sliding, crouching with headroom checks, 30 ups air-strafing/bunnyhopping, and Walk/Noclip toggle
- [x] Bundled original open-source `gsr_testchamber.bsp` + standalone `gsr_export_testmap` exporter + animated `!water` UV ripples
- [x] Initial `MDL v10` (`IDST`) studio model parser and `TGA` image decoder
- [x] Android Storage Access Framework (`ACTION_OPEN_DOCUMENT_TREE`) Game Folder picker, Maps dialog, dual-thumb controls, and mobile HUD

## `v0.4.0` — Skyboxes, Animated Models, Sprites, Console/CVars & BSP PVS (Current / Shipped)
- [x] **6-Sided `TGA` Skyboxes:** Full uncompressed & RLE 24/32-bit TGA decoder (including orientation/horizontal-flip bits) and depth-tested Vulkan skybox pipeline driven by `worldspawn` `skyname` (`gfx/env/<skyname>{rt,bk,lf,ft,up,dn}.tga`), with procedural gradient fallback
- [x] **Animated `MDL v10` + External `*T.mdl`:** `mstudioseqdesc_t` sequences, RLE `mstudioanim_t` bone streams, smooth 120Hz+ shortest-arc quaternion SLERP interpolation, dynamic Vulkan studio vertex buffer skinning, and automatic `*T.mdl` external texture/skin loading
- [x] **`SPR v2` (`IDSP`) Sprite Billboards:** All 4 texture formats (`Normal`, `Additive`, `IndexAlpha`, `AlphaTest`), `SPR_SINGLE` & `SPR_GROUP` frame intervals, all 5 GoldSrc orientations, and dedicated alpha-blended (depth-sorted) + additive Vulkan sprite pipelines for `env_sprite` & `env_glow`
- [x] **CVar Registry, Developer Console & `.cfg` Parser:** Case-insensitive bounded CVars (`sv_gravity`, `r_fullbright`, `r_overbright`, `cl_showpos`, `r_novis`), console commands (`echo`, `toggle`, `find`, `cvarlist`, `cmdlist`, `clear`, `exec`, `noclip`, `map`, `status`), startup `config.cfg` + `autoexec.cfg` execution with depth-8 recursion guard
- [x] **BSP v30 PVS Visibility Culling:** Lump 4 RLE PVS decompression with per-leaf `MarkSurfaces` batch merging (toggleable via `r_novis 1`)
- [x] **VFS & Physics Hardening:** Priority-layered VFS in-memory overlays, case-insensitive lookup, prefix/extension file listing, path-traversal rejection, and Hull 3 crouching backoff fix

## Milestone 5: Audio, Input & Mobile GPU Polish (`v0.5.0`)
- [ ] Low-latency spatial audio backend (Oboe on Android, MiniAudio/WASAPI on Desktop) and GoldSrc WAV/ambient sound playback
- [ ] `VkPipelineCache` disk persistence, Android display pre-rotation handling, and Swappy 90/120Hz frame pacing
- [ ] `VK_KHR_dynamic_rendering` path (with Vulkan 1.1 render-pass fallback) and GPU mipmap generation
- [ ] Unified keybinding/input system (`bind`, `+forward`, `+jump`), gamepad + gyro aim, and customizable touch HUD layout

## Milestone 6: GoldSrc Gameplay & Mod Compatibility (`v0.6.0+`)
- [ ] Full `enginefuncs_t` / `cl_enginefunc_t` / `studio_api_t` C-ABI runtime bridge (`engine/compat`)
- [ ] Brush entity simulation (doors, platforms, triggers, breakables) and dynamic lightstyles / dlights
- [ ] Networking layer (GoldSrc protocol compatibility + optional modern encrypted transport)
- [ ] Playable Half-Life 1 & Counter-Strike 1.6 singleplayer/LAN on Android, Windows, and Linux

## Future Plans (Post-Vulkan Core)
- [ ] **DirectX 12 RHI Backend** (Windows native DX12 + DXIL shader target via existing `gsr::rhi` interface)
- [ ] **Metal RHI Backend** (macOS / iOS native support)
- [ ] **Modern Enhanced Visual Mode:** Cascaded sun shadows, dynamic flashlight shadows, optional PBR material overrides
- [ ] **Built-in Launcher & Mod Manager UI** (Dear ImGui / RmlUi + visual touch HUD editor)
- [ ] **Experimental WASM Mod Sandbox** so community mods run on Android without per-ABI `.so` recompilation

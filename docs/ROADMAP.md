# GoldSrc Reborn — Development Roadmap

## Milestone 0: Foundation & CI (Current)
- [x] C++20 + CMake modular project architecture (`core`, `rhi`, `formats`, `compat`, `runtime`)
- [x] Thin RHI interface with **Vulkan** and **Null** (headless/CI) backend scaffolding
- [x] Initial GoldSrc binary format headers & parsers (`BSP v30`, `WAD3`, `MDL v10`)
- [x] Unified HLSL shader starting point (`bsp_world.hlsl`) targeting SPIR-V
- [x] Desktop launcher & Android NDK/Kotlin project skeleton
- [x] Automated GitHub Actions CI (Windows MSVC, Linux Clang, Android NDK `arm64-v8a`)

## Milestone 1: Vulkan Swapchain & First Triangle (Desktop + Android)
- [ ] Complete Vulkan instance, physical device selection (Adreno/Mali/Desktop), logical device, and queues
- [ ] `VK_KHR_dynamic_rendering` + tile-friendly render pass submission + triple-buffered swapchain
- [ ] Android `ANativeWindow` Vulkan surface + pre-rotation handling + `VkPipelineCache` disk persistence
- [ ] Automated DXC / Slang shader compilation in CMake emitting `.spv`
- [ ] Windowing integration (Desktop via SDL3 or thin native window layer; Android via `GameActivity`)

## Milestone 2: GoldSrc World Renderer (`BSP v30` + `WAD3`)
- [ ] Complete BSP v30 geometry, PVS visibility culling, and lightmap atlas packer
- [ ] WAD3 palette-to-RGBA8 texture decoder with mipmap generation & async GPU upload
- [ ] Mega-batched world rendering with authentic **Classic Overbright** lighting
- [ ] Fly-camera walkthrough of real GoldSrc maps (`c1a0`, `de_dust2`, `crossfire`) on Desktop & Android

## Milestone 3: Models, Audio & Input (`MDL v10` + `SPR`)
- [ ] Full MDL v10 studio model loader with GPU skeletal skinning and high-FPS interpolation
- [ ] Sprite (`SPR`) & skybox rendering
- [ ] Low-latency spatial audio backend (Oboe on Android, MiniAudio/WASAPI on Desktop)
- [ ] Unified input system: mouse/keyboard, customizable touch HUD, gamepad, and gyro aim

## Milestone 4: GoldSrc Gameplay & Mod Compatibility
- [ ] Full `enginefuncs_t` / `cl_enginefunc_t` / `studio_api_t` C-ABI bridge
- [ ] Physics / movement (`pm_shared` / hull tracing against BSP clipnodes)
- [ ] Networking layer (GoldSrc protocol compatibility + optional modern encrypted transport)
- [ ] Playable Half-Life 1 & Counter-Strike 1.6 singleplayer/LAN on Android, Windows, and Linux

## Future Plans (Post-Vulkan Core)
- [ ] **DirectX 12 RHI Backend** (Windows native DX12 + DXIL shader target via existing `gsr::rhi` interface)
- [ ] **Metal RHI Backend** (macOS / iOS native support)
- [ ] **Modern Enhanced Visual Mode:** Cascaded sun shadows, dynamic flashlight shadows, optional PBR material overrides
- [ ] **Built-in Android Launcher & Mod Manager UI** (Dear ImGui / RmlUi + visual touch HUD editor)
- [ ] **Experimental WASM Mod Sandbox** so community mods run on Android without per-ABI `.so` recompilation

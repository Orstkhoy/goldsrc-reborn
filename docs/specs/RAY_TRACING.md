# GoldSrc Reborn — Ray Tracing, G-Buffer & Upscaler Architecture Specification

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Paired with [**`SHADERS_AND_RHI.md`**](SHADERS_AND_RHI.md) · Applies to `engine/rhi/`, `engine/runtime/`, `engine/formats/`, and `shaders/rt/`.

This specification defines the authoritative architecture, guide-buffer contract, shader build toolchain, runtime upscaler/denoiser plugin boundary, and 5-PR integration roadmap for hardware Ray Tracing in **`goldsrc-reborn`**.

---

## 1. Locked Architectural Decisions & Invariants

1. **Hybrid Raster + Compute Inline `RayQuery`:**
   - Primary visibility is rasterized into a DLSS-RR / FSR-4-ready G-buffer, followed by compute-shader inline ray tracing (**DX12 DXR Tier 1.1 `RayQuery`**, **Vulkan 1.2+ `VK_KHR_ray_query`**, **Apple Metal `metal::raytracing::intersector`**).
   - Designed from Day 1 so full RT relighting (`r_rt_mode 2`) and future primary-ray extensions share the exact same BLAS/TLAS and bindless scene tables without Shader Binding Table (SBT / `TraceRay`) pipeline complexity across three GPU APIs.
2. **Backend Rollout Order:**
   - **DirectX 12** first (Windows default backend, RTX 5070 Ti + Streamline + FSR Ray Regeneration are DX12-first) → **Vulkan 1.2+** (Windows/Linux; Streamline uses **manual hooking** `eUseManualHooking` + `slGetFeatureRequirements` + `slSetVulkanInfo` so it never conflicts with `volk`) → **Apple Metal** (Apple Silicon M1+).
   - **Null Backend** (`engine/rhi/src/null/`) and **Android Vulkan 1.0/1.1** (`minSdk 26`) stay 100% intact and green at every PR.
3. **Strict Engine Hygiene Invariants:**
   - `gsr_rhi` depends **only** on `gsr_core` (never `gsr_formats`, `gsr_physics`, or `gsr_world`).
   - Zero `Vk*`, `vk*`, `ID3D12*`, `D3D12_*`, `MTL*`, or vendor upscaler headers/symbols outside `engine/rhi/src/`.
   - Zero proprietary `.dll` / `.so` / `.dylib` binaries or copyrighted Valve game assets committed to Git.
   - Push constants remain `<= 128 bytes` (`static_assert` enforced); larger RT per-frame uniforms use CBVs/UBOs/SSBOs.
   - All RT geometry, acceleration structures, ray origins/directions, normals, and light vectors use right-handed **Y-up** (`goldsrc_to_yup(x, y, z) = (x, z, -y)`).
4. **Untouched Classic Raster Baseline (`r_rt_mode 0`):**
   - When `r_rt_mode == 0` (the default) or hardware RT is unavailable, the engine runs the exact 6-stage classic GoldSrc raster pipeline (`SHADERS_AND_RHI.md` §2) with zero RT target allocations and full mobile TBDR Early-Z / `StoreOp::DontCare` / `MTLStorageModeMemoryless` preservation.

---

## 2. Lighting Modes (`r_rt_mode`) & Phase 1 Feature Scope

All Phase 1 RT effects trace in **Linear HDR (`RGBA16F`)** and feed the unified G-buffer / guide-buffer contract:

| `r_rt_mode` | Name | Lighting Model & Invariants |
| :---: | :--- | :--- |
| **`0`** | **Classic Raster** *(Default)* | Untouched 6-stage GoldSrc raster pipeline (baked BSP lightmaps, 6/16 dynamic `dlight_t`s, gamma-space overbright). |
| **`1`** | **Hybrid Enhancement** | Preserves baked BSP lightmaps for static world diffuse illumination (**never double-darkens static lightmaps with redundant static-light shadow rays**). Adds hardware RT **reflections** (water, glass, chrome, metal), **RTAO** contact grounding, and **RT shadows** strictly on dynamic lights (`dlight_t`, HEV flashlight, muzzle flashes, explosions). |
| **`2`** | **Full RT Relighting** | Replaces baked lightmaps with real-time linear-HDR RT illumination driven by extracted BSP `light`, `light_spot`, `light_environment` (sun + sky), dynamic lights, emissive brush surfaces (`lights.rad` / `+0~*` / `~*`), **RT Shadows**, **RT Reflections**, **RTAO**, and **1-bounce RT Diffuse GI**. Primary target for NVIDIA DLSS Ray Reconstruction (`sl.dlss_d`), AMD FSR Ray Regeneration (`1.2.1`), and optional DLSS 5 (`kFeatureDLSS_NR`). |

---

## 3. G-Buffer, Guide-Buffer & Pre-UI Contract (DLSS-RR / FSR 4 / SVGF Ready)

All guide buffers are allocated at **render resolution** (`render_w × render_h`) except display-resolution post-upscale outputs (`display_w × display_h`).

| Buffer | Format (DXGI / Vulkan / Metal) | Space & Encoding | Resolution | Producer → Consumers |
| :--- | :--- | :--- | :---: | :--- |
| **`DepthHw`** | `R32_TYPELESS` (`D32_FLOAT` DSV / `R32_FLOAT` SRV) | Standard Z `[0, 1]` (`near = 4.0u`, `far = 16384.0u`), world + opaque/alpha-test entities only (excludes viewmodel) | Render | G-buffer raster → RT compute, SVGF, DLSS-SR/RR, FSR |
| **`ViewmodelDepthHw`** | `R32_TYPELESS` (`D32_FLOAT` DSV / `R32_FLOAT` SRV) | Isolated Pass 5 first-person weapon depth so `v_*.mdl` never overwrites world depth | Render | Viewmodel pass → Viewmodel isolation composite |
| **`LinearDepth`** | `R32_FLOAT` (`RTV` + `SRV` + `UAV`) | Positive camera-space linear depth in GoldSrc units: `z_view = (near * far) / (far - d_ndc * (far - near))`; sky = `far` | Render | Depth/G-buffer pass → SVGF edge-stopping, DLSS-RR, FSR, `r_rt_debug 1` |
| **`MotionVectors`** | `R16G16_FLOAT` (`RTV` + `SRV` + `UAV`) | **Unjittered** 2D screen velocity `(prev_uv - cur_uv)` stored in **render-pixel units** (`(prev_uv - cur_uv) * vec2(render_w, render_h)`). Includes camera motion + real per-vertex dynamic motion (previous-frame skinned `.mdl` positions & moving brush submodel transforms). Adapters pass `mvecScale = (1/render_w, 1/render_h)` to Streamline or `(1, 1)` pixel units to FidelityFX. Sky uses rotational-only reprojection; viewmodel pixels are isolated (`0, 0`). | Render | G-buffer + object velocity pass → SVGF, DLSS-SR/RR/G, FSR 4/FG, `r_rt_debug 2` |
| **`WorldNormalRoughness`** | `R16G16B16A16_FLOAT` (`RTV` + `SRV` + `UAV`) | `.xyz` = unit world-space shading normal (Y-up); `.w` = perceptual linear roughness `[0.04, 1.0]` derived from `materials.txt` / texture tags / PBR overrides | Render | G-buffer raster → RT compute, SVGF, DLSS-RR, FSR-RR, `r_rt_debug 3/4` |
| **`DiffuseAlbedo`** | `R16G16B16A16_FLOAT` (`RTV` + `SRV` + `UAV`) | Linear diffuse reflectance `(1 - metallic) * srgb_to_linear(albedo)`. `.w` packs material class / emissive intensity flag | Render | G-buffer raster → RT lighting, DLSS-RR demodulation, FSR-RR, `r_rt_debug 5` |
| **`SpecularAlbedo`** | `R16G16B16A16_FLOAT` (`RTV` + `SRV` + `UAV`) | Linear Fresnel `F0 = lerp(0.04, linear_albedo, metallic)` integrated with environment BRDF approximation for DLSS-RR / FSR-RR | Render | G-buffer raster → RT reflections, DLSS-RR, FSR-RR, `r_rt_debug 6` |
| **`SpecularHitDistance`** | `R16_FLOAT` (`UAV` + `SRV`) | Primary reflection ray `CommittedRayT()` in GoldSrc world units (`0.0` on miss or non-reflective surface) | Render | RT reflection compute → DLSS-RR, FSR-RR, SVGF reflection clamp, `r_rt_debug 7` |
| **`ReactiveMask`** | `R8_UNORM` (`RTV` + `SRV` + `UAV`) | Temporal reactivity weight `[0, 1]`: `0.0` opaque static world; `0.5–0.8` `!water` warp, `rendermode 2` glass, `rendermode 5` additive; `1.0` sprites, beams, explosions, bullet decals, muzzle flash, animated `+0/+a` toggles | Render | G-buffer + translucent/FX pass → FSR 4/3.1, Streamline, SVGF history rejection, `r_rt_debug 8` |
| **`TransparencyMask`** | `R8_UNORM` (`RTV` + `SRV` + `UAV`) | Transparency & composition mask tagging alpha-blended / additive overlay coverage over opaque geometry | Render | Translucent/FX pass → FSR 4 Transparency & Composition input, Streamline |
| **`RawNoisyDiffuseRT`** & **`RawNoisySpecularRT`** | `R16G16B16A16_FLOAT` (`UAV` + `SRV`) | Pre-exposed raw 1-spp linear HDR diffuse (direct + 1-bounce GI + AO) and specular reflection radiance | Render | Inline `RayQuery` compute → SVGF **or** DLSS-RR / FSR-RR, `r_rt_debug 9` |
| **`SceneColorHDR`** | `R16G16B16A16_FLOAT` (`RTV` + `SRV` + `UAV`) | Pre-exposed linear HDR composited 3D scene radiance (input to upscaler / DLSS-RR / tonemapper) | Render | RT composite → DLSS-RR / DLSS-SR / FSR 4 / Linear Tonemapper |
| **`UpscaledColorHDR`** | `R16G16B16A16_FLOAT` (`UAV` + `SRV`) | Post-upscale / post-RR linear HDR 3D scene radiance | Display | Upscaler / DLSS-RR / FSR-RR → Tonemapper |
| **`HudlessColor`** | `R8G8B8A8_UNORM` (`RTV` + `SRV` + `UAV`) | Post-tonemap sRGB (or linear if `_SRGB` swapchain) **pre-UI** 3D frame — reserved for DLSS-G / FSR Frame Generation so 2D HUD, crosshair, radar, and console never warp under frame interpolation | Display | Tonemapper (+ Viewmodel) → DLSS-G / FSR-FG → `Hud2D` composite → Swapchain |

### Viewmodel Isolation Contract
First-person weapon viewmodels (`v_*.mdl`, `vm_fov`, separate depth clear) must **never** corrupt world temporal history or smear behind the barrel:
1. Viewmodel rasterizes against isolated `ViewmodelDepthHw` (`kDsvViewmodel`) so `DepthHw` retains exact world geometry behind the weapon.
2. Viewmodel pixels are excluded from world BLAS/TLAS shadow casting (or masked out of world bounce rays) and either composited after temporal world denoising/upscaling or tagged with isolated zero motion + high reactive mask so world disocclusions never inherit weapon motion vectors.

---

## 4. Temporal Jitter, Mip-Bias, Pre-Exposure & History Reset Contract

1. **Sub-Pixel Jitter (Halton `(2, 3)`):**
   - Computed deterministically via `gsr::rhi::halton_jitter_pixels(frame_index, phase_count)` in `[-0.5, +0.5]` render pixels.
   - Phase length: `16` at native resolution (`1.0x`), scaled as `clamp(ceil(8 * (display_w / render_w)^2), 8, 32)` when upscaling.
   - Applied only to the jittered projection matrix (`proj_jittered`); unjittered `cur_vp` and `prev_vp` are kept separately so `MotionVectors` are strictly **unjittered** (`motionVectorsJittered = false`).
   - Disabled (`0, 0`) when `r_rt_mode == 0` and no temporal upscaler is active.
2. **Texture LOD Mip-Bias:**
   - Computed via `gsr::rhi::compute_upscaler_mip_bias(render_w, display_w) = clamp(-log2(display_w / render_w), -3.0, 0.0)`.
   - Applied to world diffuse and studio samplers (`D3D12_SAMPLER_DESC::MipLODBias` / `VkSamplerCreateInfo::mipLodBias`) whenever rendering below display resolution so WAD3/MDL textures stay crisp without shimmer.
3. **Pre-Exposure (`pre_exposure`):**
   - Positive scalar (`default = 1.0f`, clamped `[1e-4, 65536.0]`) multiplied into Linear HDR buffers before RT/upscaler evaluation and passed directly to Streamline (`preExposure`) and FidelityFX (`preExposure`) to keep FP16 values centered across dark corridors and bright explosions.
4. **Mandatory Temporal History Reset (`Device::request_temporal_reset()`):**
   - Must trigger a 1-frame `reset_history = true` signal on:
     - Map load / unload / `trigger_changelevel` / `trigger_teleport`
     - Player respawn or death transition
     - Spectator camera mode/target switch or AI Studio camera toggle
     - Window resize, render-scale change, or toggling `r_rt_mode`, `r_rt_denoiser`, `r_upscaler`, `r_upscaler_quality`, or `r_frame_gen`
     - Single-frame camera discontinuity (`delta_pos > 128u` or `delta_angle > 45°`)

---

## 5. Denoising, Upscaling & Frame Generation Plugin Architecture

All runtime-loaded vendor adapters live strictly under `engine/rhi/src/upscalers/` behind the private clean-room interface `gsr::rhi::upscalers::UpscalerAdapter` (`upscaler_adapter.hpp`).

### Core Rules
- **Zero Vendor Exposure Outside `engine/rhi/src/`:** No Streamline, NGX, or FidelityFX headers or symbols may leak into `engine/rhi/include/` or `engine/runtime/`.
- **Zero Proprietary Binaries in Git:** `tools/preflight.py` enforces zero `.dll`/`.so`/`.dylib` files in tracked/working files. Users supply signed vendor DLLs locally in `<exe_dir>/streamline/` or `<exe_dir>/fidelityfx/` (or alongside the executable), loaded via `LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)`.
- **Strict Denoiser Mutual Exclusion (Never Stack Denoisers!):**
  - Built-in clean-room **SVGF** and hardware AI ray denoisers (**NVIDIA DLSS-RR `sl.dlss_d`**, **AMD FSR Ray Regeneration `1.2.1`**) are **mutually exclusive**.
  - `gsr::rhi::resolve_effective_rt_denoiser(cfg, caps)` guarantees:
    - If DLSS-RR (`sl.dlss_d`) is requested/auto-selected and supported → **active denoiser = `DlssRayReconstruction` (SVGF bypassed)**.
    - Else if FSR Ray Regeneration (`1.2.1`) is requested/auto-selected and supported → **active denoiser = `FsrRayRegeneration` (SVGF bypassed)**.
    - Else if `r_rt_denoiser != off` → **active denoiser = `Svgf`** (built-in clean-room temporal + À-Trous spatial denoiser).
    - Else → **`Off`** (raw noisy RT for debugging).

### Vendor Adapter Matrix

| Adapter | Runtime DLL Directory | Supported Features & Gating | Rollout PR |
| :--- | :--- | :--- | :---: |
| **Built-in Clean-Room** | *(Compiled in)* | Spatiotemporal **SVGF** denoiser + native resolution linear HDR tonemapping fallback (works on all RT GPUs across DX12, Vulkan, Metal) | PR 4 (DX12), PR 5 (VK/Metal) |
| **NVIDIA Streamline** | `<exe_dir>/streamline/` or `<exe_dir>/` | `sl.dlss_d` (Ray Reconstruction — replaces SVGF), `sl.dlss` (DLSS Super Resolution), `sl.dlss_g` + `sl.reflex` (Frame Gen + Low Latency using swapchain upgrade + `HudlessColor`), and capability-gated `kFeatureDLSS_NR` (**DLSS 5**, RTX 50 + approved signed SDK DLLs only — never blocks compilation when restricted binaries/headers are absent). Validates `sl.common.dll` `2.14+` compute vtable ABI parity. On Vulkan (PR 5), uses **manual hooking** (`eUseManualHooking` + `slGetFeatureRequirements` + `slSetVulkanInfo`) to coexist cleanly with `volk`. | PR 4 (DX12), PR 5 (Vulkan) |
| **AMD FidelityFX SDK 2.4** | `<exe_dir>/fidelityfx/` or `<exe_dir>/` | **FSR Upscaling 4.1.2** (DX12 + Vulkan, with automatic **3.1.6** fallback on non-RDNA4 GPUs), **FSR Frame Gen 4.0.2**, and **FSR Ray Regeneration 1.2.1** (strictly gated to **DX12 + Windows 11 + AMD RX 9000+ / RDNA 4**; replaces SVGF when active). | PR 5 |

---

## 6. PR 1 Audit of Dormant DX12 Offscreen & Streamline Scaffolding

Audit of `engine/rhi/src/dx12/` as of `v0.10.4` before modifying any RT targets:

| File & Symbol | Current State (`v0.10.4`) | Findings & Required Action (PR 3 / PR 4) |
| :--- | :--- | :--- |
| `dx12_device_internal.hpp`: `kSrvSceneDepth = 15u`, `depth_buffer_` (`R32_TYPELESS`) | **Active** — created with both `D32_FLOAT` DSV (`kDsvWorld = 0u`) and `R32_FLOAT` SRV (`kSrvSceneDepth = 15u`). | **Keep & reuse directly** as `DepthHw` for hybrid G-buffer and RT compute reads. |
| `dx12_device_internal.hpp`: `kSrvVmDepth = 16u`, `kDsvViewmodel = 1u`, `vm_depth_buffer_` | **Dormant** behind `if constexpr (kUseDlss5)`. | **Promote in PR 3** whenever `r_rt_mode > 0` (or upscaler active) to guarantee clean viewmodel depth isolation. |
| `dx12_device_internal.hpp`: `kRtvSceneColor (3)`, `kRtvMvec (4)`, `kRtvDlssDepth (5)` + `scene_color_`, `scene_uplift_out_`, `mvec_buffer_`, `dlss_depth_buffer_` | **Dormant** behind `static constexpr bool kUseDlss5 = false`. | **Defect 1 (Format):** `scene_color_` / `scene_uplift_out_` are `R8G8B8A8_UNORM` (8-bit LDR) — must become `R16G16B16A16_FLOAT` linear HDR for RT/DLSS-RR/FSR 4.<br>**Defect 2 (Flags/SRVs):** `mvec_buffer_` and `dlss_depth_buffer_` lack `ALLOW_UNORDERED_ACCESS` and have no SRV descriptors in `srv_heap_`.<br>**Action (PR 3):** Expand `kRtvHeapCapacity` and allocate dedicated RT SRV/UAV descriptor partition (preserving existing `0..4095` texture slots or using unused `17..63` + extended heap capacity `8192` for bindless RT scene buffers) lazily when `r_rt_mode > 0`. |
| `dx12_pipelines.cpp` / `dx12_shaders.hpp`: `pso_mvec_` (`kMvecHlslSource`) | **Dormant** camera-only depth-reprojection pass (`clipToPrevClip`), SM 5.0 via `D3DCompile`. | **Defect:** Only captures static camera reprojection (misses moving brush submodels and skinned `.mdl` entities). Replace/extend in PR 2 + PR 3 with real per-vertex object motion vectors + viewmodel isolation. |
| `dx12_frame_record.cpp:591-696`: `if (use_dlss5)` | **Dormant** pre-UI copy/composite boundary before Pass 4 (`Hud2D`). | Confirms clean **HUD-less pre-UI composition hook** already exists right before `Hud2D`; replace with unified RT + Upscaler/FG + Tonemap + `Hud2D` composite in PR 3/4. |
| `engine/rhi/src/dx12/streamline_dx12.hpp/.cpp` | **Uncompiled legacy file** (omitted from `CMakeLists.txt`; directly `#include`s absent `sl_core_api.h` / `sl_dlss_nr.h`). | Contains valuable reference logic (manual hooking flags, `to_sl_matrix` transpose convention, `sl.common.dll` 2.14+ vtable version check, Authenticode log diagnostics). Supersede with compile-safe `engine/rhi/src/upscalers/streamline_adapter.*` in PR 4 and remove dead legacy file once migrated. |

---

## 7. Shader Compilation & CI Runner Matrix

| Pipeline | Source Directory | Compiler & Target | Output Format | CI Runner Coverage |
| :--- | :--- | :--- | :--- | :--- |
| **Vulkan Raster** | `shaders/world/`, `shaders/ui/` | `glslangValidator -V --target-env vulkan1.0` (or `glslc`) | Embedded C++ `std::array<uint32_t, N>` (`cmake/EmbedSpv.cmake`) | `linux-vulkan`, `windows-msvc-vulkan`, `android-apk-vulkan` |
| **Vulkan RT Compute** | `shaders/rt/*.comp` | `glslangValidator -V --target-env vulkan1.2` (SPIR-V 1.4+, `GL_EXT_ray_query`) | Embedded C++ `std::array<uint32_t, N>` (`cmake/EmbedSpv.cmake`) | `linux-vulkan` (`glslang-tools`), `windows-msvc-vulkan` (`glslang 16.7.0`), `android-apk-vulkan` (`glslang-tools`) |
| **DX12 Raster** | `engine/rhi/src/dx12/dx12_shaders.hpp` | Runtime `D3DCompile` (SM 5.0) | `ID3DBlob` | `windows-msvc-vulkan` |
| **DX12 RT Compute** | `shaders/rt/*.hlsl` | Offline Windows SDK `dxc.exe -T cs_6_5` (DXR Tier 1.1 `RayQuery`) | Embedded C++ `std::array<uint8_t, N>` (`cmake/EmbedDxil.cmake`) — **zero runtime `dxcompiler.dll` shipping** | `windows-msvc-vulkan` (Windows SDK `10.0.22621+` / `10.0.26100`) |
| **Metal RT Compute** | `engine/rhi/src/metal/` | Runtime/embedded MSL (`metal::raytracing::intersector`) | `MTLLibrary` | `macos-metal` (PR 5) |

---

## 8. Console Variables (`CVars`) & Debug Views

All RT CVars register in `Engine::register_default_cvars_and_commands()` (`engine_commands.cpp`), default to classic raster untouched (`r_rt_mode 0`), and trigger `device_->request_temporal_reset()` on mode/pipeline changes:

| CVar | Default | Range / Values | Purpose |
| :--- | :---: | :--- | :--- |
| `r_rt_mode` | `0` | `0` Off, `1` Hybrid, `2` Full Relight | Master ray tracing lighting mode |
| `r_rt_debug` | `0` | `0` Off, `1` LinearDepth, `2` MotionVectors, `3` WorldNormals, `4` Roughness, `5` DiffuseAlbedo, `6` SpecularAlbedo, `7` SpecularHitDist, `8` ReactiveMask, `9` RawNoisyRT, `10` DenoisedRT | Live guide-buffer & RT stage visualizer |
| `r_rt_shadows` | `1` | `0 / 1` | Hardware RT shadows (dynamic-only in mode `1`; sun + point/spot + dynamic in mode `2`) |
| `r_rt_reflections` | `1` | `0 / 1` | Hardware RT reflections (water, glass, chrome, metal, glossy surfaces) |
| `r_rt_ao` | `1` | `0 / 1` | Hardware Ray-Traced Ambient Occlusion |
| `r_rt_gi` | `1` | `0 / 1` | 1-bounce RT Diffuse Global Illumination (active in mode `2`) |
| `r_rt_emissive` | `1` | `0 / 1` | Emissive brush surface lighting (`lights.rad` / `+0~*` / `~*`) |
| `r_rt_denoiser` | `auto` | `auto \| off \| svgf \| dlss_rr \| fsr_rr` | Active RT denoiser (mutually exclusive: never stacks SVGF with DLSS-RR / FSR-RR) |
| `r_upscaler` | `off` | `off \| auto \| dlss \| fsr \| dlss5` | Runtime upscaler / neural-render adapter selection |
| `r_upscaler_quality` | `quality` | `native \| quality \| balanced \| performance \| ultra_performance` | Internal render scale preset (`1.0x`, `0.667x`, `0.58x`, `0.50x`, `0.333x`) |
| `r_frame_gen` | `off` | `off \| auto \| dlss_g \| fsr_fg` | Optical-flow / AI frame generation mode (uses `HudlessColor` + swapchain hook) |
| `r_reflex` | `off` | `off \| on \| boost` | NVIDIA Reflex low-latency pacing (required for DLSS-G) |

---

## 9. Sequential 5-PR Rollout Plan

1. **PR 1 — Spec & Build/RHI Foundation *(Current)*:**
   - Author `docs/specs/RAY_TRACING.md` (with dormant DX12 scaffolding audit) and link from `docs/README.md`, `SHADERS_AND_RHI.md`, `shaders/README.md`.
   - Upgrade `CMakeLists.txt` with `gsr_compile_vk_rt_shader` (`--target-env vulkan1.2`), Windows SDK `dxc.exe` SM 6.5 discovery + `cmake/EmbedDxil.cmake`, and canary `RayQuery` compute shaders (`shaders/rt/rt_canary.comp`, `shaders/rt/rt_canary.hlsl`).
   - Add `RayTracingCaps`, `RayTracingConfig`, `RayTracingStatus`, mutual-exclusion denoiser resolver, Halton jitter + mip-bias helpers in `gsr_rhi`, private `engine/rhi/src/upscalers/upscaler_adapter.hpp`, non-invasive hardware RT capability probing across DX12 (`ID3D12Device5` / `RaytracingTier`), Vulkan (`1.2+` negotiation + `VK_KHR_ray_query` probe), Metal (`supportsRaytracing`), and Null stubs.
   - Register RT/denoiser/upscaler/FG CVars in `Engine` and add clean-room unit tests.
2. **PR 2 — Scene, Lights, Materials & Motion Vectors Data Pipeline:**
   - Separate static world (`model_index == 0`, full non-PVS mesh for BLAS) from dynamic brush submodels (`model_index > 0`).
   - Extract BSP `light`, `light_spot`, `light_environment`, and emissive surfaces (`lights.rad` / texture heuristics) + `materials.txt` PBR classification.
   - Track previous-frame skinned `.mdl` vertex positions and brush submodel transforms for true object motion vectors, reactive/transparency mask classification, and viewmodel isolation.
3. **PR 3 — DX12 BLAS/TLAS & Full G-Buffer Debug Views:**
   - Implement DX12 `ALLOW_COMPACTION` static BLAS, dynamic refit/rebuild BLAS, per-frame scratch rings, explicit UAV barriers, full MRT G-buffer, and all `r_rt_debug 1..9` guide-buffer visualizations.
4. **PR 4 — Core DX12 Inline RT Lighting, Built-in SVGF, Streamline (DLSS-SR/RR + DLSS 5 Slot) & Linear HDR Composite:**
   - Implement compute `RayQuery` passes (shadows, reflections, RTAO, 1-bounce GI, emissives), built-in SVGF denoiser, runtime Streamline DX12 adapter (`sl.dlss_d`, `sl.dlss`, `sl.dlss_g`/`sl.reflex` hooks, capability-gated `kFeatureDLSS_NR`), and linear HDR tonemapping + `HudlessColor` → `Hud2D` composite. Verify with DX12 Debug Layer + NVIDIA Nsight Graphics.
5. **PR 5 — AMD FidelityFX SDK 2.4 Adapter, Frame Gen Hooks, Vulkan 1.2+ RT, Metal RT & Launcher UI:**
   - Implement FidelityFX SDK 2.4 runtime adapter (FSR 4.1.2 / 3.1.6 fallback, Frame Gen 4.0.2, DX12 Win11 RX 9000+ Ray Regeneration 1.2.1), Vulkan 1.2+ inline `VK_KHR_ray_query` + Streamline manual hooking (`volk`-safe), Apple Metal `intersector` RT, and VGUI2 Options + Windows Rust / Android Compose UI controls.

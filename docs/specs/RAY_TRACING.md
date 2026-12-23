# GoldSrc Reborn — Ray Tracing, Mobile TBDR G-Buffer & Upscaler Architecture Specification

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Paired with [**`SHADERS_AND_RHI.md`**](SHADERS_AND_RHI.md) · Status: **Shipped (`v0.11.0`–`v0.11.4`)** across **DirectX 12**, **Vulkan 1.2+ (Desktop & Android Mobile TBDR)**, and **Apple Metal**.

This specification defines the shipped Hybrid Raster + Compute Inline `RayQuery` architecture, guide-buffer contract, shader build toolchain, mobile TBDR adaptations, and runtime upscaler/denoiser plugin boundary in **`goldsrc-reborn`**.

---

## 1. Locked Architectural Decisions & Shipped Backends

1. **Hybrid Raster + Compute Inline `RayQuery` (Zero SBT Complexity):**
   - Primary visibility rasterizes into a DLSS-RR / FSR-4 / SVGF guide G-buffer, followed by compute-shader inline ray tracing:
     - **DirectX 12 (`engine/rhi/src/dx12/`):** DXR Tier 1.1 `RayQuery` compiled offline to SM 6.5 DXIL (`cmake/EmbedDxil.cmake`, zero runtime `dxcompiler.dll` dependency).
     - **Vulkan 1.2+ (`engine/rhi/src/vulkan/`):** `VK_KHR_ray_query` (`GL_EXT_ray_query` SPIR-V 1.4 compute) on Windows, Linux, and Android (`arm64-v8a` Adreno/Mali/Xclipse GPUs), paired with two Table-50-compliant `<= 4`-MRT SPIR-V 1.0 G-buffer RenderPasses (`vk_rt_gbuffer_pass.cpp`) and `volk`-safe Streamline manual hooking.
     - **Apple Metal (`engine/rhi/src/metal/metal_rt_context.mm`):** `MTLAccelerationStructure` + `metal::raytracing::intersector` on Apple Silicon (`arm64`).
   - **Null Backend** (`engine/rhi/src/null/`) and older **Android Vulkan 1.0/1.1** devices remain 100% intact and fall back automatically to classic raster.
2. **Strict Engine Hygiene Invariants:**
   - `gsr_rhi` depends **only** on `gsr_core` (never `gsr_formats`, `gsr_physics`, or `gsr_world`).
   - Zero `Vk*`, `vk*`, `ID3D12*`, `D3D12_*`, `MTL*`, or vendor upscaler headers/symbols outside `engine/rhi/src/`.
   - Zero proprietary `.dll` / `.so` / `.dylib` binaries or copyrighted Valve game assets committed to Git.
   - Push constants remain `<= 128 bytes` (`static_assert` enforced); larger RT per-frame uniforms use CBVs/UBOs/SSBOs.
   - All RT geometry, acceleration structures (`ALLOW_COMPACTION` static BLAS + dynamic brush/MDL BLAS), ray origins/directions, normals, and light vectors use right-handed **Y-up** (`goldsrc_to_yup(x, y, z) = (x, z, -y)`), with contiguous opaque Geometry 0 aligned `1:1` with `g_tri_surfaces[prim_id]` and translucent Geometry 1 for architectural glass/water.
3. **Untouched Classic Raster Baseline (`r_rt_mode 0`):**
   - When `r_rt_mode == 0` (the default) or hardware RT is unavailable, the engine runs the exact 6-stage classic GoldSrc raster pipeline (`SHADERS_AND_RHI.md` §2) with zero RT VRAM allocation and full mobile TBDR Early-Z / `StoreOp::DontCare` / `MTLStorageModeMemoryless` preservation.

---

## 2. Lighting Modes (`r_rt_mode`)

All RT effects trace in **Linear HDR (`RGBA16F`)** and feed the unified guide-buffer contract:

| `r_rt_mode` | Name | Lighting Model & Invariants |
| :---: | :--- | :--- |
| **`0`** | **Classic Raster** *(Default)* | Untouched 6-stage GoldSrc raster pipeline (baked BSP 64-lightstyle lightmaps, 16 dynamic `dlight_t`s, gamma-space overbright). |
| **`1`** | **Hybrid Enhancement** | Preserves baked BSP lightmaps for static world diffuse illumination (**never double-darkens static lightmaps with redundant static-light shadow rays**). Adds hardware RT **reflections** (water, glass Fresnel panes, chrome, metal), **RTAO** contact grounding, and **RT shadows** strictly on dynamic lights (`dlight_t`, HEV flashlight, muzzle flashes, explosions). |
| **`2`** | **Full RT Relighting** | Replaces baked lightmaps with real-time linear-HDR RT illumination driven by extracted BSP `light`, `light_spot`, `light_environment` (sun + sky), dynamic lights, recessed-aperture-offset `AreaEmissive` brush clusters (`lights.rad` / `+0~*` / `~*` including static `func_wall`/`func_illusionary` fixtures), **RT Shadows**, **GGX + Fresnel Glass RT Reflections**, **RTAO**, **1-bounce NEE RT Diffuse GI**, volumetrics, and ACES Filmic HDR + `O(1)` 8-tap bloom. |

---

## 3. G-Buffer, Mobile TBDR Split & Pre-UI Composition Contract

To guarantee universal Vulkan Table 50 compliance (`maxColorAttachments == 4` on mobile TBDR GPUs) without desktop-only narrow storage-image writes in fragment shaders, Vulkan populates its guide targets via **two `<= 4`-MRT RenderPasses** (`Pass 1`: `ClassicSceneColor`, `WorldNormalRoughness`, `DiffuseAlbedo`, `SpecularAlbedo` + `D32_SFLOAT` depth with `independentBlend` masking Attachments 1–2 on translucent/decal/sprite draws; `Pass 2`: `rt_gbuffer_finalize` writing `LinearDepth`, `MotionVectors`, `ReactiveMask`, and `TransparencyMask`):

| Buffer | Format (DX12 / Vulkan / Metal) | Space & Encoding | Resolution | Producer → Consumers |
| :--- | :--- | :--- | :---: | :--- |
| **`DepthHw`** | `D32_FLOAT` / `D32_SFLOAT` | Standard Z `[0, 1]` (`near = 4.0u`, `far = 16384.0u`), world + entities (excludes viewmodel) | Render | G-buffer Pass 1 → Finalize, RT compute, SVGF, DLSS, FSR |
| **`ViewmodelDepthHw`** | `D32_FLOAT` / Swapchain depth | Isolated Pass 5 first-person weapon depth so `v_*.mdl` never corrupts world depth | Display | Viewmodel pass |
| **`LinearDepth`** | `R32_FLOAT` / `R32_SFLOAT` | Positive camera-space linear depth in GoldSrc units (bound with `clamp_point_sampler_` on mobile GPUs where `R32_SFLOAT` lacks linear filtering) | Render | G-buffer / Finalize → SVGF, DLSS-RR, FSR, `r_rt_debug 1` |
| **`MotionVectors`** | `R16G16_FLOAT` | **Unjittered** 2D screen velocity `(prev_uv - cur_uv) * vec2(render_w, render_h)` including camera + real per-vertex skinned `.mdl` and moving brush submodel motion | Render | G-buffer / Finalize → SVGF, DLSS-SR/RR/G, FSR 4/FG, `r_rt_debug 2` |
| **`WorldNormalRoughness`** | `R16G16B16A16_FLOAT` | `.xyz` = unit world-space shading normal (Y-up); `.w` = perceptual linear roughness `[0.04, 1.0]` | Render | G-buffer Pass 1 → RT compute, SVGF, DLSS-RR, FSR-RR, `r_rt_debug 3/4` |
| **`DiffuseAlbedo`** | `R16G16B16A16_FLOAT` | Linear diffuse reflectance `(1 - metallic) * srgb_to_linear(albedo)` (`.w` = material / emissive class) | Render | G-buffer Pass 1 → RT lighting, DLSS-RR, FSR-RR, `r_rt_debug 5` |
| **`SpecularAlbedo`** | `R16G16B16A16_FLOAT` | Linear Fresnel `F0` environment BRDF approximation | Render | G-buffer Pass 1 → RT reflections, DLSS-RR, FSR-RR, `r_rt_debug 6` |
| **`SpecularHitDistance`** | `R32_SFLOAT` (VK) / `R16_FLOAT` (DX12) | Primary reflection ray `CommittedRayT()` in GoldSrc units (`R32_SFLOAT` on Vulkan for universal mobile storage-image support, sampled via `clamp_point_sampler_`) | Render | RT reflection compute → DLSS-RR, FSR-RR, SVGF, `r_rt_debug 7` |
| **`ReactiveMask`** & **`TransparencyMask`** | `R8_UNORM` | Temporal reactivity & alpha/additive overlay coverage `[0, 1]` | Render | G-buffer / Finalize → FSR 4/3.1, Streamline, SVGF, `r_rt_debug 8` |
| **`RawNoisyDiffuseRT`** & **`RawNoisySpecularRT`** | `R16G16B16A16_FLOAT` | Pre-exposed 1-spp linear HDR diffuse (direct + GI + AO) and specular reflection radiance | Render | Inline `RayQuery` compute → SVGF **or** DLSS-RR / FSR-RR, `r_rt_debug 9` |
| **`SceneColorHDR`** / **`UpscaledColorHDR`** | `R16G16B16A16_FLOAT` | Pre-exposed linear HDR composited / upscaled 3D scene radiance (`r_rt_debug 10`) | Render / Display | RT composite → Built-in Spatial Scaler / DLSS / FSR → Tonemapper |
| **`HudlessColor`** | `R8G8B8A8_UNORM` | Post-tonemap sRGB **pre-UI** 3D frame composited (with Android `ROTATE_90`/`270`/`180` pre-rotation) *before* native-resolution 3D `v_*.mdl` viewmodels, PiP Bot Cameras, and `Hud2D` | Display | Tonemapper → DLSS-G / FSR-FG / Swapchain pre-UI composite → Viewmodel3D → `Hud2D` |

---

## 4. Temporal Jitter, Built-In Spatial Scaling & History Reset Contract

1. **Halton `(2, 3)` Sub-Pixel Jitter & Mip-Bias:** `halton_jitter_pixels(frame_index, phase_count)` and `compute_upscaler_mip_bias(render_w, display_w)` apply automatically whenever temporal upscaling/denoising is active.
2. **Built-In Spatial RT Scaling:** On Vulkan / mobile TBDR and systems without external vendor upscaler DLLs, `r_upscaler_quality` (`native`, `quality`, `balanced`, `performance`, `ultra_performance`) scales internal RT & G-buffer render resolution cleanly while keeping 3D weapon viewmodels and the 1:1 `640x480` GoldSrc 2D HUD at crisp native display resolution.
3. **Mandatory Temporal History Reset (`Device::request_temporal_reset()`):** Triggered on map load/transition/teleport, death/respawn, spectator or AI Studio camera switches, resize/CVar changes, and camera discontinuities (`> 128u` or `> 45°`).

---

## 5. Denoising, Upscaling & Frame Generation Plugin Architecture (`engine/rhi/src/upscalers/`)

- **Strict Mutual Exclusion (`resolve_effective_rt_denoiser`):** Built-in clean-room **SVGF** never stacks with **NVIDIA DLSS Ray Reconstruction (`sl.dlss_d`)** or **AMD FSR Ray Regeneration (`1.2.1`)**.
- **Built-In Clean-Room SVGF:** Cross-platform temporal reprojection + 3-iteration À-Trous spatial wavelet denoiser + ACES HDR tonemapper & `O(1)` 8-tap bloom (active out of the box across DX12, Desktop/Android Vulkan, and Apple Metal).
- **Runtime-Loaded NVIDIA Streamline 2.14 (`StreamlineAdapter`):** Loads user-supplied signed DLLs from `<exe_dir>/streamline/` on DX12 and Vulkan (`eUseManualHooking` + `volk`-safe) for `DLSS-RR`, `DLSS-SR`, `DLSS-G` + `Reflex`/`PCL`, and capability-gated `DLSS 5` (`kFeatureDLSS_NR`).
- **Runtime-Loaded AMD FidelityFX SDK 2.4 (`FidelityFxAdapter`):** Loads user-supplied DLLs from `<exe_dir>/fidelityfx/` on DX12 and Vulkan for **FSR Upscaling 4.1.2** (`3.1.6` fallback), **FSR Frame Generation 4.0.2**, and **FSR Ray Regeneration 1.2.1** (DX12 + Win11 + RX 9000+).

---

## 6. Shader Compilation & Console Variables (`CVars`)

- **Vulkan:** `shaders/rt/rt_gbuffer_*.vert/.frag` (SPIR-V 1.0) + `shaders/rt/*.comp` (SPIR-V 1.4, `--target-env vulkan1.2`).
- **DirectX 12:** `dx12_shaders.hpp` (SM 5.0 G-buffer) + `shaders/rt/*.hlsl` (offline `dxc.exe -T cs_6_5` embedded DXIL).
- **Apple Metal:** `metal_shaders.hpp` + `metal_rt_shaders.hpp` (`metal::raytracing::intersector`).
- **CVars (`engine_commands.cpp`):** `r_rt_mode 0..2`, `r_rt_debug 0..10`, `r_rt_shadows 0/1`, `r_rt_reflections 0/1`, `r_rt_ao 0/1`, `r_rt_gi 0/1`, `r_rt_emissive 0/1`, `r_rt_denoiser auto|off|svgf|dlss_rr|fsr_rr`, `r_upscaler off|auto|dlss|fsr|dlss5`, `r_upscaler_quality native|quality|balanced|performance|ultra_performance`, `r_frame_gen off|auto|dlss_g|fsr_fg`, `r_reflex off|on|boost`, and `r_hd_textures 0/1` (`hd_pack <zip>`).

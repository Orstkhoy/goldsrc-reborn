# GoldSrc Reborn — Technical Architecture

## 1. Why Rewrite Instead of Patching Xash3D-FWGS?

Xash3D-FWGS is an extraordinary preservation project, but its core inherits a 1990s single-threaded C architecture with global mutable state and OpenGL/GLES2-centric rendering abstractions. Modern GPUs — especially **mobile tile-based GPUs (Adreno, Mali, Xclipse)** — reward a fundamentally different design:

| Area | Classic Xash3D-FWGS | GoldSrc Reborn |
| --- | --- | --- |
| **Graphics API** | OpenGL / GLES2 / GL4ES | Native **Vulkan 1.3** via thin RHI |
| **Shaders** | Fixed-function / GLSL per renderer | Unified **HLSL / Slang** compiled to **SPIR-V** |
| **Threading** | Mostly single-threaded main loop | Lock-free / worker-pool **Job System** |
| **BSP Drawing** | Per-texture/lightmap CPU state sorting | **Bindless / mega-batched** GPU indirect draws |
| **Android** | GLES wrapper + legacy JNI glue | Native **Vulkan + Swappy 120Hz + SAF VFS** |
| **Game DLLs** | Tightly coupled global pointers | Strictly isolated **C-ABI Compatibility Layer** |

---

## 2. Why Vulkan-First (With Future Backends Planned)?

Shipping **one** rock-solid modern graphics backend first avoids doubling implementation effort while covering **Android, Windows, and Linux** simultaneously.

At the same time, keeping all GPU calls behind a thin `gsr::rhi` interface (and authoring shaders in HLSL/Slang) means adding **DirectX 12** (for Windows-native tooling/driver parity) or **Metal** (macOS/iOS) later is cleanly isolated inside `engine/rhi/src/` with zero rewrites to world rendering, formats, or gameplay code.

### Key `gsr::rhi` Design Principles
- **Explicit Render Passes (`RenderPassDesc`)**: Every color and depth attachment declares explicit `LoadOp` (`Load`, `Clear`, `DontCare`) and `StoreOp` (`Store`, `DontCare`). On Android tile-based GPUs, setting depth `StoreOp::DontCare` keeps the depth buffer entirely in on-chip tile memory, cutting DRAM bandwidth dramatically.
- **Dynamic Rendering (`VK_KHR_dynamic_rendering`)**: Clean, low-boilerplate pass recording with Vulkan 1.1+ fallback where needed on older Android GPUs.
- **Bindless / Descriptor-Indexed Resources**: WAD3 diffuse textures, packed lightmap atlases, and optional PBR maps are indexed via descriptor arrays so an entire BSP level draws in just a few calls.
- **Null Backend (`BackendType::Null`)**: Enables headless automated testing in CI and dedicated server builds without requiring a GPU.

---

## 3. Android-First Performance Strategy

Running Half-Life 1 / Counter-Strike 1.6 smoothly on Android requires more than just compiling for `arm64-v8a`:

1. **Vulkan 1.1+ Baseline (minSdk 26):** Targets hardware-accelerated Vulkan directly, skipping GLES driver translation layers.
2. **Pre-Rotation Awareness:** Passes display rotation matrices cleanly in the projection matrix to avoid expensive Android compositor rotation blits.
3. **Pipeline Cache Persistence:** Saves `VkPipelineCache` to disk to eliminate gameplay shader-compilation stutter.
4. **Thermal & Frame Pacing:** Integrates with Android Frame Pacing (Swappy) for rock-solid 60/90/120Hz delivery without thermal throttling.
5. **Storage Access Framework (SAF):** Mounts user-selected `valve/` or mod directories/ZIPs asynchronously through `gsr::core::Vfs`.

---

## 4. GoldSrc Compatibility Boundary (`engine/compat`)

Classic GoldSrc mods expect C function pointer tables (`enginefuncs_t`, `cl_enginefunc_t`, `studio_api_t`). In `goldsrc-reborn`, those legacy structs live **exclusively** inside `engine/compat` and translate calls into the modern C++20 engine core (`gsr::core`, `gsr::rhi`, `gsr::formats`).

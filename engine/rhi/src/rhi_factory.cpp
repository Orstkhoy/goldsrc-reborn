#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include "gsr/rhi/rhi_device.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "vulkan/vk_device.hpp"
#include "dx12/dx12_device.hpp"
#include "metal/metal_device.hpp"

namespace gsr::rhi {

bool is_vulkan_compiled_in() noexcept {
#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
    return true;
#else
    return false;
#endif
}

bool is_dx12_compiled_in() noexcept {
#if defined(GSR_HAS_DX12) && GSR_HAS_DX12
    return true;
#else
    return false;
#endif
}

bool is_metal_compiled_in() noexcept {
#if defined(GSR_HAS_METAL) && GSR_HAS_METAL
    return true;
#else
    return false;
#endif
}

Result<std::unique_ptr<Device>> create_device(const DeviceCreateDesc& desc) {
    if (desc.backend == BackendType::Null) {
        return create_null_device(desc);
    }
    if (desc.backend == BackendType::Vulkan) {
        return create_vulkan_device(desc);
    }
    if (desc.backend == BackendType::DirectX12) {
        return create_dx12_device(desc);
    }
    if (desc.backend == BackendType::Metal) {
        return create_metal_device(desc);
    }

    // BackendType::Auto -> Prefer native platform GPU backend (Metal on macOS, Vulkan then DX12 on Windows/Linux/Android)
    if (is_metal_compiled_in()) {
        auto mtl_res = create_metal_device(desc);
        if (mtl_res) {
            return mtl_res;
        }
        core::log_warn("RHI", "Metal initialization failed (" + mtl_res.error().message + "); trying fallback RHI.");
    }
    if (is_vulkan_compiled_in()) {
        auto vk_res = create_vulkan_device(desc);
        if (vk_res) {
            return vk_res;
        }
        core::log_warn("RHI", "Vulkan initialization failed (" + vk_res.error().message + "); trying fallback RHI.");
    }
    if (is_dx12_compiled_in()) {
        auto dx_res = create_dx12_device(desc);
        if (dx_res) {
            return dx_res;
        }
        core::log_warn("RHI", "DirectX 12 initialization failed (" + dx_res.error().message + "); falling back to Null RHI.");
    }

    return create_null_device(desc);
}

TranslucentDrawOrder sort_translucent_back_to_front(
    Vec3 camera_yup,
    std::span<const WorldBatchData> batches,
    u8 view_mask_filter
) {
    TranslucentDrawOrder out{};
    struct AlphaEntry {
        std::size_t idx = 0;
        f32 dist_sq = 0.0f;
    };
    thread_local std::vector<AlphaEntry> alphas;
    alphas.clear();
    for (std::size_t i = 0; i < batches.size(); ++i) {
        const auto& b = batches[i];
        if ((b.view_mask & view_mask_filter) == 0u) {
            continue;
        }
        if (b.blend_mode == 1u) {
            const f32 dx = b.center_yup.x - camera_yup.x;
            const f32 dy = b.center_yup.y - camera_yup.y;
            const f32 dz = b.center_yup.z - camera_yup.z;
            alphas.push_back({i, dx * dx + dy * dy + dz * dz});
        } else if (b.blend_mode == 2u) {
            out.additive_indices.push_back(i);
        }
    }
    std::sort(alphas.begin(), alphas.end(), [](const AlphaEntry& a, const AlphaEntry& b) {
        return a.dist_sq > b.dist_sq;
    });
    out.alpha_indices.reserve(alphas.size());
    for (const auto& a : alphas) {
        out.alpha_indices.push_back(a.idx);
    }
    return out;
}

SceneFxUniforms build_scene_fx_uniforms(const FrameInput& input, bool is_viewmodel) noexcept {
    SceneFxUniforms fx{};
    const u32 count = std::min(input.dynamic_light_count, kMaxDynamicPointLights);
    for (u32 i = 0u; i < count; ++i) {
        const auto& dl = input.dynamic_lights[i];
        fx.dlight_pos_radius[i][0] = dl.position_yup.x;
        fx.dlight_pos_radius[i][1] = dl.position_yup.y;
        fx.dlight_pos_radius[i][2] = dl.position_yup.z;
        fx.dlight_pos_radius[i][3] = std::max(dl.radius, 0.0f);
        fx.dlight_color_min[i][0] = std::max(dl.color.x, 0.0f);
        fx.dlight_color_min[i][1] = std::max(dl.color.y, 0.0f);
        fx.dlight_color_min[i][2] = std::max(dl.color.z, 0.0f);
        fx.dlight_color_min[i][3] = std::clamp(dl.min_light, 0.0f, 1.0f);
    }

    if (is_viewmodel) {
        fx.fog_color_density[0] = std::clamp(input.viewmodel_ambient_rgb.x, 0.05f, 2.0f);
        fx.fog_color_density[1] = std::clamp(input.viewmodel_ambient_rgb.y, 0.05f, 2.0f);
        fx.fog_color_density[2] = std::clamp(input.viewmodel_ambient_rgb.z, 0.05f, 2.0f);
        fx.fog_color_density[3] = 0.0f;
    } else {
        fx.fog_color_density[0] = std::clamp(input.fog.color.x, 0.0f, 1.0f);
        fx.fog_color_density[1] = std::clamp(input.fog.color.y, 0.0f, 1.0f);
        fx.fog_color_density[2] = std::clamp(input.fog.color.z, 0.0f, 1.0f);
        fx.fog_color_density[3] = !input.fog.enabled
            ? 0.0f
            : ((input.fog.density > 1e-6f) ? input.fog.density : -1.0f);
    }

    const f32 fog_start = std::max(input.fog.start_dist, 0.0f);
    const f32 fog_end = std::max(input.fog.end_dist, fog_start + 1.0f);
    fx.fog_range_gamma[0] = fog_start;
    fx.fog_range_gamma[1] = fog_end;
    fx.fog_range_gamma[2] = 2.5f / std::clamp(input.gamma, 1.8f, 3.2f);
    fx.fog_range_gamma[3] = std::clamp(input.brightness, 0.0f, 2.0f) * 0.12f;

    fx.camera_nvg[0] = input.camera_position.x;
    fx.camera_nvg[1] = input.camera_position.y;
    fx.camera_nvg[2] = input.camera_position.z;
    fx.camera_nvg[3] = input.nightvision_on ? 1.0f : 0.0f;

    fx.fx_params[0] = static_cast<f32>(count);
    fx.fx_params[1] = is_viewmodel ? 1.0f : 0.0f;
    fx.fx_params[2] = input.underwater_warp ? 1.0f : 0.0f;
    fx.fx_params[3] = input.time_seconds;
    return fx;
}

Vec2 pack_studio_ambient_rgb(Vec3 rgb) noexcept {
    const f32 rq = std::floor(std::clamp(rgb.x * 0.5f, 0.0f, 1.0f) * 254.0f + 0.5f);
    const f32 gq = std::floor(std::clamp(rgb.y * 0.5f, 0.0f, 1.0f) * 254.0f + 0.5f);
    const f32 bq = std::floor(std::clamp(rgb.z * 0.5f, 0.0f, 1.0f) * 254.0f + 0.5f);
    return Vec2{1.0f + rq * 256.0f + gq, bq};
}

Vec3 unpack_studio_ambient_rgb(Vec2 lm_uv) noexcept {
    if (lm_uv.x < 0.5f) {
        return Vec3{1.0f, 1.0f, 1.0f};
    }
    const f32 packed_rg = std::floor(lm_uv.x - 1.0f + 0.5f);
    const f32 rq = std::floor(packed_rg / 256.0f);
    const f32 gq = packed_rg - rq * 256.0f;
    const f32 bq = std::floor(lm_uv.y + 0.5f);
    constexpr f32 kScale = 2.0f / 254.0f;
    return Vec3{rq * kScale, gq * kScale, bq * kScale};
}

f32 evaluate_goldsrc_renderfx_alpha(
    u8 render_fx,
    f32 base_alpha,
    f32 time_seconds,
    Vec3 pos_yup,
    Vec3 camera_yup
) noexcept {
    const f32 base = std::clamp(base_alpha, 0.0f, 1.0f);
    const f32 t = time_seconds;
    switch (render_fx) {
        case 0u: // kRenderFxNone
        case 14u: // kRenderFxNoDissipation
        case 17u: // kRenderFxDeadPlayer
            return base;
        case 1u: // kRenderFxPulseSlow
            return std::clamp(base + (16.0f / 255.0f) * std::sin(t * 2.0f), 0.0f, 1.0f);
        case 2u: // kRenderFxPulseFast
            return std::clamp(base + (16.0f / 255.0f) * std::sin(t * 8.0f), 0.0f, 1.0f);
        case 3u: // kRenderFxPulseSlowWide
            return std::clamp(base + (64.0f / 255.0f) * std::sin(t * 2.0f), 0.0f, 1.0f);
        case 4u: // kRenderFxPulseFastWide
            return std::clamp(base + (64.0f / 255.0f) * std::sin(t * 8.0f), 0.0f, 1.0f);
        case 5u: // kRenderFxFadeSlow
            return std::clamp(base - 0.15f * std::fmod(std::max(t, 0.0f), 6.0f), 0.0f, 1.0f);
        case 6u: // kRenderFxFadeFast
            return std::clamp(base - 0.60f * std::fmod(std::max(t, 0.0f), 2.0f), 0.0f, 1.0f);
        case 7u: // kRenderFxSolidSlow
            return std::clamp(base + 0.15f * std::fmod(std::max(t, 0.0f), 6.0f), 0.0f, 1.0f);
        case 8u: // kRenderFxSolidFast
            return std::clamp(base + 0.60f * std::fmod(std::max(t, 0.0f), 2.0f), 0.0f, 1.0f);
        case 9u: // kRenderFxStrobeSlow
            return (std::sin(t * 4.0f) >= 0.0f) ? base : 0.0f;
        case 10u: // kRenderFxStrobeFast
            return (std::sin(t * 16.0f) >= 0.0f) ? base : 0.0f;
        case 11u: // kRenderFxStrobeFaster
            return (std::sin(t * 36.0f) >= 0.0f) ? base : 0.0f;
        case 12u: // kRenderFxFlickerSlow
            return std::clamp(base * (0.78f + 0.22f * 0.5f * (std::sin(t * 17.0f) + std::sin(t * 4.3f))), 0.0f, 1.0f);
        case 13u: // kRenderFxFlickerFast
            return std::clamp(base * (0.72f + 0.28f * 0.5f * (std::sin(t * 31.0f) + std::sin(t * 11.7f))), 0.0f, 1.0f);
        case 15u: // kRenderFxDistort
        case 16u: { // kRenderFxHologram
            const f32 dx = pos_yup.x - camera_yup.x;
            const f32 dy = pos_yup.y - camera_yup.y;
            const f32 dz = pos_yup.z - camera_yup.z;
            const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const f32 dist_fade = (render_fx == 16u)
                ? std::clamp(1.0f - (dist - 360.0f) / 900.0f, 0.15f, 1.0f)
                : 1.0f;
            const f32 scan = 0.44f + 0.42f * std::abs(std::sin(t * 11.0f + pos_yup.y * 0.14f));
            return std::clamp(std::max(base, 0.55f) * dist_fade * scan, 0.05f, 1.0f);
        }
        case 18u: // kRenderFxExplode
            return std::clamp(base * (0.75f + 0.25f * std::sin(t * 28.0f)), 0.0f, 1.0f);
        case 19u: // kRenderFxGlowShell
            return std::clamp(std::max(base, 0.35f) * (0.80f + 0.20f * std::sin(t * 6.0f)), 0.05f, 1.0f);
        default:
            return base;
    }
}

Vec3 compute_camera_up_with_roll(
    Vec3 forward,
    f32 roll_radians,
    bool underwater_warp,
    f32 time_seconds
) noexcept {
    const f32 total_roll = roll_radians + (underwater_warp ? (0.015f * std::sin(time_seconds * 1.7f)) : 0.0f);
    if (std::abs(total_roll) < 1e-5f) {
        return Vec3{0.0f, 1.0f, 0.0f};
    }
    const Vec3 fwd = math::normalize(forward);
    Vec3 right = math::cross(fwd, Vec3{0.0f, 1.0f, 0.0f});
    if (math::length(right) < 1e-4f) {
        return Vec3{0.0f, 1.0f, 0.0f};
    }
    right = math::normalize(right);
    const Vec3 base_up = math::normalize(math::cross(right, fwd));
    const f32 c = std::cos(total_roll);
    const f32 s = std::sin(total_roll);
    return math::normalize(Vec3{
        base_up.x * c + right.x * s,
        base_up.y * c + right.y * s,
        base_up.z * c + right.z * s
    });
}

std::vector<u8> build_procedural_decal_atlas_rgba8(u32& out_width, u32& out_height) {
    constexpr u32 kHalf = 32u;
    constexpr u32 kFull = 64u;
    out_width = kFull;
    out_height = kFull;
    std::vector<u8> rgba(kFull * kFull * 4u, 0u);

    for (u32 qy = 0u; qy < 2u; ++qy) {
        for (u32 qx = 0u; qx < 2u; ++qx) {
            const u32 quad = qy * 2u + qx;
            for (u32 ly = 0u; ly < kHalf; ++ly) {
                for (u32 lx = 0u; lx < kHalf; ++lx) {
                    const f32 nx = (static_cast<f32>(lx) + 0.5f) / static_cast<f32>(kHalf) * 2.0f - 1.0f;
                    const f32 ny = (static_cast<f32>(ly) + 0.5f) / static_cast<f32>(kHalf) * 2.0f - 1.0f;
                    const f32 r = std::sqrt(nx * nx + ny * ny);
                    const f32 ang = std::atan2(ny, nx);
                    const u32 gx = qx * kHalf + lx;
                    const u32 gy = qy * kHalf + ly;
                    const std::size_t o = (static_cast<std::size_t>(gy) * kFull + gx) * 4u;

                    if (quad == 0u) {
                        // Q0 (Concrete/Stone): dark crater core + dusty chipped spall ring
                        const f32 chip = 0.08f * std::sin(ang * 7.0f) + 0.05f * std::cos(ang * 11.0f);
                        const f32 re = r + chip;
                        if (re < 0.34f) {
                            rgba[o + 0] = 20u; rgba[o + 1] = 19u; rgba[o + 2] = 18u; rgba[o + 3] = 242u;
                        } else if (re < 0.86f) {
                            const f32 t = (re - 0.34f) / 0.52f;
                            const f32 shade = 64.0f + 58.0f * t;
                            const f32 a = (1.0f - t) * (1.0f - t) * 215.0f;
                            rgba[o + 0] = static_cast<u8>(shade);
                            rgba[o + 1] = static_cast<u8>(shade * 0.97f);
                            rgba[o + 2] = static_cast<u8>(shade * 0.93f);
                            rgba[o + 3] = static_cast<u8>(std::clamp(a, 0.0f, 255.0f));
                        }
                    } else if (quad == 1u) {
                        // Q1 (Metal/Grate): sharp punch hole + bright metallic rim highlight
                        if (r < 0.28f) {
                            rgba[o + 0] = 10u; rgba[o + 1] = 12u; rgba[o + 2] = 16u; rgba[o + 3] = 248u;
                        } else if (r < 0.48f) {
                            const f32 rim = 165.0f + 55.0f * std::cos(ang - 0.8f);
                            rgba[o + 0] = static_cast<u8>(std::clamp(rim * 0.92f, 0.0f, 255.0f));
                            rgba[o + 1] = static_cast<u8>(std::clamp(rim * 0.96f, 0.0f, 255.0f));
                            rgba[o + 2] = static_cast<u8>(std::clamp(rim, 0.0f, 255.0f));
                            rgba[o + 3] = 225u;
                        } else if (r < 0.78f) {
                            const f32 t = (r - 0.48f) / 0.30f;
                            rgba[o + 0] = 52u; rgba[o + 1] = 58u; rgba[o + 2] = 66u;
                            rgba[o + 3] = static_cast<u8>(std::clamp((1.0f - t) * 140.0f, 0.0f, 255.0f));
                        }
                    } else if (quad == 2u) {
                        // Q2 (Wood/Tile): elongated splinter streaks + warm dark bark core
                        const f32 streak = 0.14f * std::abs(std::cos(ang * 2.0f));
                        const f32 rw = r - streak;
                        if (rw < 0.30f) {
                            rgba[o + 0] = 30u; rgba[o + 1] = 18u; rgba[o + 2] = 10u; rgba[o + 3] = 238u;
                        } else if (rw < 0.82f) {
                            const f32 t = (rw - 0.30f) / 0.52f;
                            rgba[o + 0] = static_cast<u8>(88.0f + 44.0f * t);
                            rgba[o + 1] = static_cast<u8>(58.0f + 30.0f * t);
                            rgba[o + 2] = static_cast<u8>(32.0f + 16.0f * t);
                            rgba[o + 3] = static_cast<u8>(std::clamp((1.0f - t) * (1.0f - t) * 210.0f, 0.0f, 255.0f));
                        }
                    } else {
                        // Q3 (Explosion Scorch): radial soot starburst crater
                        const f32 rays = 0.12f * std::sin(ang * 9.0f) + 0.07f * std::cos(ang * 15.0f);
                        const f32 rs = r + rays;
                        if (rs < 0.92f) {
                            const f32 t = std::clamp(rs / 0.92f, 0.0f, 1.0f);
                            const f32 soot = 10.0f + 28.0f * t;
                            const f32 a = std::pow(1.0f - t, 1.45f) * 245.0f;
                            rgba[o + 0] = static_cast<u8>(soot * 1.08f);
                            rgba[o + 1] = static_cast<u8>(soot * 0.95f);
                            rgba[o + 2] = static_cast<u8>(soot * 0.84f);
                            rgba[o + 3] = static_cast<u8>(std::clamp(a, 0.0f, 255.0f));
                        }
                    }
                }
            }
        }
    }
    return rgba;
}

std::vector<u8> load_pipeline_cache_bytes(const std::string& path) {
    if (path.empty()) return {};
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return {};
    const std::streamoff sz = in.tellg();
    if (sz <= 0 || sz > 32 * 1024 * 1024) return {};
    in.seekg(0, std::ios::beg);
    std::vector<u8> bytes(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return {};
    }
    return bytes;
}

bool save_pipeline_cache_bytes(const std::string& path, std::span<const u8> data) {
    if (path.empty() || data.empty()) return false;
    const std::filesystem::path target_path(path);
    const std::filesystem::path tmp_path(path + ".tmp");
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, target_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        return false;
    }
    return true;
}

} // namespace gsr::rhi

#include "gsr/formats/bsp30.hpp"
#include "bsp30_internal.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
namespace gsr::formats {
namespace bsp_detail {
void write_padded_lightmap_block(
    std::vector<u8>& atlas_rgba8,
    u32 atlas_width,
    u32 atlas_height,
    u32 interior_x,
    u32 interior_y,
    u32 block_w,
    u32 block_h,
    const u8* rgb_src
) noexcept {
    if (block_w == 0u || block_h == 0u || rgb_src == nullptr || interior_x == 0u || interior_y == 0u) {
        return;
    }
    const u32 px = interior_x - 1u;
    const u32 py = interior_y - 1u;
    const u32 padded_w = block_w + 2u;
    const u32 padded_h = block_h + 2u;
    if (px + padded_w > atlas_width || py + padded_h > atlas_height) {
        return;
    }
    if (atlas_rgba8.size() < static_cast<std::size_t>(atlas_width) * atlas_height * 4u) {
        return;
    }

    for (u32 y = 0; y < padded_h; ++y) {
        const u32 sy = std::clamp<u32>(y > 0u ? y - 1u : 0u, 0u, block_h - 1u);
        for (u32 x = 0; x < padded_w; ++x) {
            const u32 sx = std::clamp<u32>(x > 0u ? x - 1u : 0u, 0u, block_w - 1u);
            const std::size_t s_idx = (static_cast<std::size_t>(sy) * block_w + sx) * 3u;
            const std::size_t d_idx = (static_cast<std::size_t>(py + y) * atlas_width + (px + x)) * 4u;
            atlas_rgba8[d_idx + 0] = rgb_src[s_idx + 0];
            atlas_rgba8[d_idx + 1] = rgb_src[s_idx + 1];
            atlas_rgba8[d_idx + 2] = rgb_src[s_idx + 2];
            atlas_rgba8[d_idx + 3] = 255u;
        }
    }
}

} // namespace bsp_detail
using namespace bsp_detail;
namespace {
bool point_in_face_xy(const BspWorldMesh& world, u32 first_v, u16 count_v, f32 px, f32 py) noexcept {
    if (count_v < 3u || static_cast<std::size_t>(first_v) + count_v > world.vertices.size()) {
        return false;
    }
    bool inside = false;
    for (u16 i = 0u, j = count_v - 1u; i < count_v; j = i++) {
        const auto& vi = world.vertices[first_v + i];
        const auto& vj = world.vertices[first_v + j];
        const f32 xi = vi.pos[0];
        const f32 yi = -vi.pos[2];
        const f32 xj = vj.pos[0];
        const f32 yj = -vj.pos[2];

        const f32 ex = xj - xi;
        const f32 ey = yj - yi;
        const f32 len2 = ex * ex + ey * ey;
        if (len2 > 1e-8f) {
            const f32 t = std::clamp(((px - xi) * ex + (py - yi) * ey) / len2, 0.0f, 1.0f);
            const f32 dx = px - (xi + t * ex);
            const f32 dy = py - (yi + t * ey);
            if (dx * dx + dy * dy <= 0.0625f) {
                return true;
            }
        }
        if (((yi > py) != (yj > py)) &&
            (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
            inside = !inside;
        }
    }
    return inside;
}

} // namespace

std::string_view default_goldsrc_lightstyle_pattern(u32 style_index) noexcept {
    static constexpr std::array<std::string_view, 12> kValveDefaultLightstyles = {
        "m",                                                    // 0: normal
        "mmnmmommommnonmmonqnmmo",                              // 1: FLICKER (first variety)
        "abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba",  // 2: SLOW STRONG PULSE
        "mmmmmaaaaammmmmaaaaaabcdefgabcdefg",                   // 3: CANDLE (first variety)
        "mamamamamama",                                         // 4: FAST STROBE
        "jklmnopqrstuvwxyzyxwvutsrqponmlkj",                    // 5: GENTLE PULSE 1
        "nmonqnmomnmomomno",                                    // 6: FLICKER (second variety)
        "mmmaaaabcdefgmmmmaaaammmaamm",                         // 7: CANDLE (second variety)
        "mmmaaammmaaammmabcdefaaaammmmabcdefmmmaaaa",           // 8: CANDLE (third variety)
        "aaaaaaaazzzzzzzz",                                     // 9: SLOW STROBE (fourth variety)
        "mmamammmmammamamaaamammma",                            // 10: FLUORESCENT FLICKER
        "abcdefghijklmnopqrrqponmlkjihgfedcba"                  // 11: SLOW PULSE NOT FADE TO BLACK
    };
    if (style_index < kValveDefaultLightstyles.size()) {
        return kValveDefaultLightstyles[style_index];
    }
    return "m";
}

f32 evaluate_goldsrc_lightstyle_scale(std::string_view pattern, f32 time_seconds) noexcept {
    if (pattern.empty()) {
        return 1.0f;
    }
    const f32 safe_t = std::isfinite(time_seconds) ? std::max(0.0f, time_seconds) : 0.0f;
    const std::size_t frame = static_cast<std::size_t>(safe_t * 10.0f) % pattern.size();
    char ch = pattern[frame];
    if (ch >= 'A' && ch <= 'Z') {
        ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (ch < 'a' || ch > 'z') {
        return 1.0f;
    }
    return static_cast<f32>(ch - 'a') / 12.0f;
}

u32 resolve_bsp30_animated_texture(
    std::span<const BspTextureAnimGroup> anims,
    u32 base_texture_index,
    f32 time_seconds,
    u8 entity_frame_toggle,
    u32 random_tile_seed
) noexcept {
    if (base_texture_index >= anims.size()) {
        return base_texture_index;
    }
    const BspTextureAnimGroup& grp = anims[base_texture_index];
    if (grp.is_random_tiled) {
        if (!grp.primary_frames.empty()) {
            return grp.primary_frames[random_tile_seed % grp.primary_frames.size()];
        }
        return base_texture_index;
    }
    const f32 safe_t = std::isfinite(time_seconds) ? std::max(0.0f, time_seconds) : 0.0f;
    const std::size_t tick = static_cast<std::size_t>(safe_t * 5.0f); // GoldSrc 5 Hz brush texture clock
    if ((entity_frame_toggle & 1u) != 0u && !grp.alt_frames.empty()) {
        return grp.alt_frames[tick % grp.alt_frames.size()];
    }
    if (!grp.primary_frames.empty()) {
        return grp.primary_frames[tick % grp.primary_frames.size()];
    }
    return base_texture_index;
}

u32 restage_bsp30_dynamic_lightmaps(
    BspWorldMesh& world,
    std::span<const f32> style_scales_64,
    bool force_all_faces
) {
    if (world.lightmap_rgba8.empty() || world.raw_lighting_lump.empty() ||
        world.lightmap_width == 0u || world.lightmap_height == 0u) {
        return 0u;
    }

    auto style_scale = [&](u8 style) noexcept -> f32 {
        if (style == 255u) return 0.0f;
        if (style < style_scales_64.size()) {
            const f32 s = style_scales_64[style];
            return std::isfinite(s) ? std::max(0.0f, s) : 1.0f;
        }
        return 1.0f;
    };

    const bool style0_modified = (!style_scales_64.empty() && std::abs(style_scale(0u) - 1.0f) > 1e-4f);
    std::vector<u8> scratch_rgb;
    u32 updated_count = 0u;

    for (const BspFaceLightRecord& rec : world.face_light_records) {
        if (rec.active_layers == 0u || rec.lm_w == 0u || rec.lm_h == 0u || rec.is_special) {
            continue;
        }
        if (!force_all_faces && !style0_modified && !rec.has_dynamic_style) {
            continue;
        }

        const std::size_t lm_bytes = static_cast<std::size_t>(rec.lm_w) * static_cast<std::size_t>(rec.lm_h) * 3u;
        const std::size_t total_needed = static_cast<std::size_t>(rec.raw_light_ofs)
                                         + static_cast<std::size_t>(rec.active_layers) * lm_bytes;
        if (total_needed > world.raw_lighting_lump.size()) {
            continue;
        }

        scratch_rgb.assign(lm_bytes, 0u);
        for (std::size_t px = 0; px < lm_bytes; ++px) {
            f32 acc = 0.0f;
            for (u8 layer = 0; layer < rec.active_layers; ++layer) {
                const u8 raw_val = world.raw_lighting_lump[static_cast<std::size_t>(rec.raw_light_ofs)
                                                           + static_cast<std::size_t>(layer) * lm_bytes + px];
                acc += static_cast<f32>(raw_val) * style_scale(rec.styles[layer]);
            }
            scratch_rgb[px] = static_cast<u8>(std::clamp(std::lround(acc), 0l, 255l));
        }

        write_padded_lightmap_block(
            world.lightmap_rgba8,
            world.lightmap_width,
            world.lightmap_height,
            rec.atlas_x,
            rec.atlas_y,
            rec.lm_w,
            rec.lm_h,
            scratch_rgb.data()
        );
        ++updated_count;
    }
    return updated_count;
}

BspLightPointSample sample_bsp30_light_point_goldsrc(
    const BspWorldMesh& world,
    Vec3 point_goldsrc,
    std::span<const f32> style_scales_64
) noexcept {
    BspLightPointSample result{};
    if (!std::isfinite(point_goldsrc.x) || !std::isfinite(point_goldsrc.y) || !std::isfinite(point_goldsrc.z)) {
        return result;
    }

    auto style_scale = [&](u8 style) noexcept -> f32 {
        if (style == 255u) return 0.0f;
        if (style < style_scales_64.size()) {
            const f32 s = style_scales_64[style];
            return std::isfinite(s) ? std::max(0.0f, s) : 1.0f;
        }
        return 1.0f;
    };

    const f32 px = point_goldsrc.x;
    const f32 py = point_goldsrc.y;
    const f32 z_top = point_goldsrc.z + 8.0f;
    const f32 z_bot = point_goldsrc.z - 2048.0f;
    f32 best_z = z_bot - 1.0f;
    const BspFaceLightRecord* best_rec = nullptr;

    for (const BspFaceLightRecord& rec : world.face_light_records) {
        if (rec.submodel_index != 0u || rec.vertex_count < 3u) {
            continue;
        }
        if (rec.plane_normal_goldsrc.z <= 0.05f) {
            continue;
        }
        if (px < rec.mins_goldsrc.x - 0.5f || px > rec.maxs_goldsrc.x + 0.5f ||
            py < rec.mins_goldsrc.y - 0.5f || py > rec.maxs_goldsrc.y + 0.5f ||
            rec.mins_goldsrc.z > z_top) {
            continue;
        }
        const f32 pz = (rec.plane_dist_goldsrc
                        - rec.plane_normal_goldsrc.x * px
                        - rec.plane_normal_goldsrc.y * py) / rec.plane_normal_goldsrc.z;
        if (!std::isfinite(pz) || pz > z_top || pz < z_bot || pz <= best_z) {
            continue;
        }
        if (!point_in_face_xy(world, rec.first_vertex, rec.vertex_count, px, py)) {
            continue;
        }
        best_z = pz;
        best_rec = &rec;
    }

    if (best_rec == nullptr) {
        if (world.has_lighting_data) {
            result.ambient_rgb = {0.35f, 0.35f, 0.35f};
        }
        return result;
    }

    result.hit_floor = true;
    result.floor_z_goldsrc = best_z;
    result.floor_normal_goldsrc = best_rec->plane_normal_goldsrc;
    result.hit_face_index = static_cast<i32>(best_rec->face_index);

    if (best_rec->is_special) {
        result.ambient_rgb = {1.0f, 1.0f, 1.0f};
        return result;
    }
    if (best_rec->active_layers == 0u || best_rec->lm_w == 0u || best_rec->lm_h == 0u ||
        world.raw_lighting_lump.empty()) {
        result.ambient_rgb = world.has_lighting_data ? Vec3{0.02f, 0.02f, 0.02f} : Vec3{1.0f, 1.0f, 1.0f};
        return result;
    }

    const std::size_t lm_w = best_rec->lm_w;
    const std::size_t lm_h = best_rec->lm_h;
    const std::size_t lm_bytes = lm_w * lm_h * 3u;
    if (static_cast<std::size_t>(best_rec->raw_light_ofs)
        + static_cast<std::size_t>(best_rec->active_layers) * lm_bytes > world.raw_lighting_lump.size()) {
        return result;
    }

    const f32 s = px * best_rec->s_vec[0] + py * best_rec->s_vec[1] + best_z * best_rec->s_vec[2] + best_rec->s_vec[3];
    const f32 t = px * best_rec->t_vec[0] + py * best_rec->t_vec[1] + best_z * best_rec->t_vec[2] + best_rec->t_vec[3];
    const f32 ls = std::clamp((s / 16.0f) - static_cast<f32>(best_rec->bmin_s), 0.0f, static_cast<f32>(lm_w - 1u));
    const f32 lt = std::clamp((t / 16.0f) - static_cast<f32>(best_rec->bmin_t), 0.0f, static_cast<f32>(lm_h - 1u));

    const std::size_t x0 = static_cast<std::size_t>(std::floor(ls));
    const std::size_t y0 = static_cast<std::size_t>(std::floor(lt));
    const std::size_t x1 = std::min(x0 + 1u, lm_w - 1u);
    const std::size_t y1 = std::min(y0 + 1u, lm_h - 1u);
    const f32 fx = std::clamp(ls - static_cast<f32>(x0), 0.0f, 1.0f);
    const f32 fy = std::clamp(lt - static_cast<f32>(y0), 0.0f, 1.0f);
    const f32 w00 = (1.0f - fx) * (1.0f - fy);
    const f32 w10 = fx * (1.0f - fy);
    const f32 w01 = (1.0f - fx) * fy;
    const f32 w11 = fx * fy;

    Vec3 rgb{0.0f, 0.0f, 0.0f};
    for (u8 layer = 0; layer < best_rec->active_layers; ++layer) {
        const f32 sc = style_scale(best_rec->styles[layer]) / 255.0f;
        if (sc <= 0.0f) continue;
        const u8* base = world.raw_lighting_lump.data()
                         + static_cast<std::size_t>(best_rec->raw_light_ofs)
                         + static_cast<std::size_t>(layer) * lm_bytes;
        const u8* p00 = base + (y0 * lm_w + x0) * 3u;
        const u8* p10 = base + (y0 * lm_w + x1) * 3u;
        const u8* p01 = base + (y1 * lm_w + x0) * 3u;
        const u8* p11 = base + (y1 * lm_w + x1) * 3u;

        rgb.x += (w00 * p00[0] + w10 * p10[0] + w01 * p01[0] + w11 * p11[0]) * sc;
        rgb.y += (w00 * p00[1] + w10 * p10[1] + w01 * p01[1] + w11 * p11[1]) * sc;
        rgb.z += (w00 * p00[2] + w10 * p10[2] + w01 * p01[2] + w11 * p11[2]) * sc;
    }

    result.ambient_rgb = {
        std::clamp(rgb.x, 0.0f, 2.0f),
        std::clamp(rgb.y, 0.0f, 2.0f),
        std::clamp(rgb.z, 0.0f, 2.0f)
    };
    return result;
}

} // namespace gsr::formats

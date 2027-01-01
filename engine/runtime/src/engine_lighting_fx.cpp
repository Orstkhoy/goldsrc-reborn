#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/goldsrc_aux.hpp"
#include "gsr/formats/spr.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

inline Vec3 safe_norm3(Vec3 v, Vec3 fallback) noexcept {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
        return fallback;
    }
    const f32 lsq = v.x * v.x + v.y * v.y + v.z * v.z;
    if (lsq < 1e-8f) {
        return fallback;
    }
    const f32 inv = 1.0f / std::sqrt(lsq);
    return {v.x * inv, v.y * inv, v.z * inv};
}

} // namespace

Vec3 Engine::sample_entity_ambient_rgb(Vec3 pos_goldsrc) const noexcept {
    if (!has_world_ || !active_world_light_mesh_.has_lighting_data ||
        active_world_light_mesh_.raw_lighting_lump.empty()) {
        return {1.0f, 1.0f, 1.0f};
    }
    const Vec3 probe_g{pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z + 16.0f};
    const auto sample = formats::sample_bsp30_light_point_goldsrc(
        active_world_light_mesh_,
        probe_g,
        active_lightstyles_64_
    );
    if (!sample.hit_floor) {
        return {0.82f, 0.82f, 0.82f};
    }
    // Enforce subtle GoldSrc `r_lightmap` ambient floor so entities in shadowed corners keep readable form
    return {
        std::clamp(std::max(sample.ambient_rgb.x, 0.10f), 0.0f, 1.0f),
        std::clamp(std::max(sample.ambient_rgb.y, 0.10f), 0.0f, 1.0f),
        std::clamp(std::max(sample.ambient_rgb.z, 0.10f), 0.0f, 1.0f)
    };
}

Vec2 Engine::sample_entity_ambient_packed(Vec3 pos_goldsrc) const noexcept {
    return rhi::pack_studio_ambient_rgb(sample_entity_ambient_rgb(pos_goldsrc));
}

u32 Engine::load_and_upload_sprites(
    const std::vector<formats::BspSpritePlacement>& placements,
    const std::vector<std::filesystem::path>& dirs,
    bool is_testchamber
) {
    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        mem_assets = registered_assets_;
    }

    struct PackedSprAtlasEntry {
        u32 tex_idx = 0u;
        formats::SprModel model{};
        u32 cell_w = 1u;
        u32 cell_h = 1u;
        u32 strip_frames = 1u;
    };

    std::vector<formats::DecodedTexture> sprite_textures;
    std::vector<rhi::SpriteVertexData> sprite_base_verts;
    std::vector<rhi::SpriteBatchData> sprite_batches;
    std::vector<i32> placement_to_quad(placements.size(), -1);
    std::vector<u8> quad_active;
    std::vector<WorldSpriteInstance> instances;
    std::unordered_map<std::string, PackedSprAtlasEntry> spr_cache;

    auto emit_world_quad = [&](Vec3 center, Vec3 r_axis, Vec3 u_axis, f32 half_w, f32 half_h,
                               f32 u0, f32 v0, f32 u1, f32 v1, Vec3 col, f32 alpha) {
        const f32 c[4] = {col.x, col.y, col.z, alpha};
        const Vec3 rx{r_axis.x * half_w, r_axis.y * half_w, r_axis.z * half_w};
        const Vec3 uy{u_axis.x * half_h, u_axis.y * half_h, u_axis.z * half_h};
        const Vec3 p0{center.x - rx.x - uy.x, center.y - rx.y - uy.y, center.z - rx.z - uy.z};
        const Vec3 p1{center.x + rx.x - uy.x, center.y + rx.y - uy.y, center.z + rx.z - uy.z};
        const Vec3 p2{center.x + rx.x + uy.x, center.y + rx.y + uy.y, center.z + rx.z + uy.z};
        const Vec3 p3{center.x - rx.x + uy.x, center.y - rx.y + uy.y, center.z - rx.z + uy.z};
        const rhi::SpriteVertexData sv0{{p0.x, p0.y, p0.z}, {0.0f, 0.0f}, {u0, v1}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData sv1{{p1.x, p1.y, p1.z}, {0.0f, 0.0f}, {u1, v1}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData sv2{{p2.x, p2.y, p2.z}, {0.0f, 0.0f}, {u1, v0}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData sv3{{p3.x, p3.y, p3.z}, {0.0f, 0.0f}, {u0, v0}, {c[0], c[1], c[2], c[3]}};
        sprite_base_verts.push_back(sv0);
        sprite_base_verts.push_back(sv1);
        sprite_base_verts.push_back(sv2);
        sprite_base_verts.push_back(sv0);
        sprite_base_verts.push_back(sv2);
        sprite_base_verts.push_back(sv3);
    };

    u32 count = 0u;
    for (std::size_t pi = 0; pi < placements.size(); ++pi) {
        const auto& sp = placements[pi];
        const std::string key = normalize_rel_key(sp.sprite_path);
        auto it = spr_cache.find(key);
        if (it == spr_cache.end()) {
            auto raw = load_asset_bytes(key, dirs, mem_assets, &vfs_);
            if (!raw) continue;
            auto parsed = formats::parse_spr2(raw.value());
            if (!parsed || parsed.value().frames.empty()) continue;

            formats::SprModel mdl = std::move(parsed).value();
            const u32 num_frames = static_cast<u32>(std::min<std::size_t>(mdl.frames.size(), 32u));
            u32 cell_w = 1u;
            u32 cell_h = 1u;
            for (u32 fi = 0u; fi < num_frames; ++fi) {
                cell_w = std::max(cell_w, mdl.frames[fi].width);
                cell_h = std::max(cell_h, mdl.frames[fi].height);
            }
            // Cap strip width to 4096 texels for mobile GPU safety
            const u32 packed_frames = std::max<u32>(1u, std::min<u32>(num_frames, 4096u / std::max<u32>(1u, cell_w)));
            formats::DecodedTexture dt{};
            dt.name = key;
            dt.width = cell_w * packed_frames;
            dt.height = cell_h;
            dt.rgba8.assign(static_cast<std::size_t>(dt.width) * dt.height * 4u, 0u);
            for (u32 fi = 0u; fi < packed_frames; ++fi) {
                const auto& fr = mdl.frames[fi];
                for (u32 y = 0u; y < fr.height && y < cell_h; ++y) {
                    const std::size_t src_off = static_cast<std::size_t>(y) * fr.width * 4u;
                    const std::size_t dst_off = (static_cast<std::size_t>(y) * dt.width + static_cast<std::size_t>(fi) * cell_w) * 4u;
                    const std::size_t row_bytes = static_cast<std::size_t>(std::min(fr.width, cell_w)) * 4u;
                    if (src_off + row_bytes <= fr.rgba8.size() && dst_off + row_bytes <= dt.rgba8.size()) {
                        std::memcpy(dt.rgba8.data() + dst_off, fr.rgba8.data() + src_off, row_bytes);
                    }
                }
            }

            PackedSprAtlasEntry entry{};
            entry.tex_idx = static_cast<u32>(sprite_textures.size());
            entry.model = std::move(mdl);
            entry.cell_w = cell_w;
            entry.cell_h = cell_h;
            entry.strip_frames = packed_frames;
            sprite_textures.push_back(std::move(dt));
            it = spr_cache.emplace(key, std::move(entry)).first;
        }

        const auto& entry = it->second;
        const auto& f0 = entry.model.frames[0];
        const f32 hw = static_cast<f32>(f0.width) * 0.5f * sp.scale;
        const f32 hh = static_cast<f32>(f0.height) * 0.5f * sp.scale;
        const u32 first_v = static_cast<u32>(sprite_base_verts.size());
        const Vec3 tint = (sp.color_rgb.x <= 0.0f && sp.color_rgb.y <= 0.0f && sp.color_rgb.z <= 0.0f)
                              ? Vec3{1.0f, 1.0f, 1.0f}
                              : sp.color_rgb;
        const f32 alpha = std::isfinite(sp.alpha) ? std::clamp(sp.alpha, 0.0f, 1.0f) : 1.0f;
        const i32 quad_idx = static_cast<i32>(quad_active.size());
        const f32 strip_w = static_cast<f32>(std::max<u32>(1u, entry.cell_w * entry.strip_frames));
        const f32 strip_h = static_cast<f32>(std::max<u32>(1u, entry.cell_h));
        const f32 u0 = (entry.strip_frames > 1u) ? (0.5f / strip_w) : 0.0f;
        const f32 u1 = (entry.strip_frames > 1u)
            ? (std::max(1.0f, static_cast<f32>(f0.width) - 0.5f) / strip_w)
            : 1.0f;
        const f32 v0 = 0.0f;
        const f32 v1 = (f0.height < entry.cell_h)
            ? (static_cast<f32>(f0.height) / strip_h)
            : 1.0f;

        Vec3 r_ax{1.0f, 0.0f, 0.0f};
        Vec3 u_ax{0.0f, 1.0f, 0.0f};
        formats::compute_spr2_orientation_axes_yup(
            static_cast<formats::SprOrientation>(std::clamp(entry.model.sprite_type, 0, 4)),
            sp.origin_yup,
            sp.angles_goldsrc,
            world_info_.spawn_position,
            {1.0f, 0.0f, 0.0f},
            {0.0f, 1.0f, 0.0f},
            r_ax,
            u_ax
        );
        emit_world_quad(sp.origin_yup, r_ax, u_ax, hw, hh, u0, v0, u1, v1, tint, sp.start_on ? alpha : 0.0f);
        placement_to_quad[pi] = quad_idx;
        quad_active.push_back(sp.start_on ? u8{1} : u8{0});
        const bool additive = sp.additive || (entry.model.tex_format == formats::SprTexFormat::Additive);
        sprite_batches.push_back(rhi::SpriteBatchData{entry.tex_idx, first_v, 6u, additive});

        WorldSpriteInstance inst{};
        inst.model = entry.model;
        inst.placement = sp;
        inst.placement.color_rgb = tint;
        inst.placement.alpha = alpha;
        inst.placement.additive = additive;
        inst.tex_index = entry.tex_idx;
        inst.cell_w = entry.cell_w;
        inst.cell_h = entry.cell_h;
        inst.strip_frames = entry.strip_frames;
        inst.quad_index = static_cast<u32>(quad_idx);
        inst.active = sp.start_on;
        instances.push_back(std::move(inst));
        ++count;
    }

    // Add warm overhead Black Mesa ceiling beacon halo sprites inside our bundled testchamber
    if (is_testchamber && count == 0u) {
        const u32 glow_tex_idx = static_cast<u32>(sprite_textures.size());
        sprite_textures.push_back(generate_glow_sprite_texture());
        const u32 first_v = static_cast<u32>(sprite_base_verts.size());

        auto add_beacon = [&](Vec3 pos_y, f32 half_sz, Vec3 col, f32 alpha) {
            const u32 q_idx = static_cast<u32>(quad_active.size());
            emit_world_quad(pos_y, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, half_sz, half_sz, 0.0f, 0.0f, 1.0f, 1.0f, col, alpha);
            quad_active.push_back(1u);
            WorldSpriteInstance inst{};
            inst.model.sprite_type = static_cast<i32>(formats::SprOrientation::VpParallel);
            inst.model.tex_format = formats::SprTexFormat::Additive;
            inst.model.frames.push_back(formats::SprFrame{0, 0, static_cast<u32>(half_sz * 2.0f), static_cast<u32>(half_sz * 2.0f), {}});
            inst.placement.origin_yup = pos_y;
            inst.placement.scale = 1.0f;
            inst.placement.additive = true;
            inst.placement.start_on = true;
            inst.placement.color_rgb = col;
            inst.placement.alpha = alpha;
            inst.placement.render_mode = 3u; // kRenderGlow
            inst.tex_index = glow_tex_idx;
            inst.cell_w = 64u;
            inst.cell_h = 64u;
            inst.strip_frames = 1u;
            inst.quad_index = q_idx;
            inst.active = true;
            instances.push_back(std::move(inst));
        };

        add_beacon({0.0f, 128.0f, 0.0f}, 42.0f, {1.0f, 0.72f, 0.28f}, 0.85f);
        add_beacon({350.0f, 165.0f, -150.0f}, 36.0f, {0.45f, 0.85f, 1.0f}, 0.80f);
        sprite_batches.push_back(rhi::SpriteBatchData{glow_tex_idx, first_v, 12u, true});
        count = 2u;
    }

    world_sprite_textures_ = std::move(sprite_textures);
    world_sprite_base_verts_ = std::move(sprite_base_verts);
    world_sprite_batches_ = std::move(sprite_batches);
    world_sprite_placement_to_quad_ = std::move(placement_to_quad);
    world_sprite_quad_active_ = std::move(quad_active);
    world_sprite_instances_ = std::move(instances);

    rhi::SpriteUploadData up{};
    up.vertices = world_sprite_base_verts_;
    up.batches = world_sprite_batches_;
    up.textures.reserve(world_sprite_textures_.size());
    for (const auto& t : world_sprite_textures_) {
        up.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
    }
    (void)device_->upload_sprites(up);
    return count;
}

void Engine::apply_world_sim_visual_events() {
    if (!device_) return;

    // 1. Apply GoldSrc toggleable +0 <-> +a submodel texture frame swaps (#45, #48)
    const auto tex_events = world_sim_.take_submodel_tex_frame_events();
    if (!tex_events.empty()) {
        bool batch_changed = false;
        for (const auto& ev : tex_events) {
            world_pvs_.submodel_tex_frames[ev.submodel_index] = ev.frame;
            for (std::size_t bi = 0; bi < full_world_batches_.size() && bi < full_world_batch_submodels_.size(); ++bi) {
                if (full_world_batch_submodels_[bi] != ev.submodel_index) continue;
                const u32 base_t = full_world_batch_base_tex_[bi];
                u32 desired_t = base_t;
                if ((ev.frame & 1u) != 0u) {
                    if (base_t < world_alt_textures_.size() && world_alt_textures_[base_t] >= 0) {
                        desired_t = static_cast<u32>(world_alt_textures_[base_t]);
                    }
                } else if (base_t < world_frame0_textures_.size() && world_frame0_textures_[base_t] >= 0) {
                    desired_t = static_cast<u32>(world_frame0_textures_[base_t]);
                }
                if (full_world_batches_[bi].texture_index != desired_t) {
                    full_world_batches_[bi].texture_index = desired_t;
                    batch_changed = true;
                }
            }
        }
        if (world_pvs_.valid() && last_pvs_enabled_ && last_pvs_leaf_ > 0) {
            last_pvs_leaf_ = -999999;
        } else if (batch_changed) {
            device_->update_world_indices(full_world_indices_, full_world_batches_);
        }
    }

    // 2. Apply named env_sprite / env_glow visibility toggles (#45, #48)
    const auto spr_events = world_sim_.take_sprite_toggle_events();
    if (!spr_events.empty()) {
        for (const auto& ev : spr_events) {
            if (ev.sprite_index >= world_sprite_placement_to_quad_.size()) continue;
            const i32 qi = world_sprite_placement_to_quad_[ev.sprite_index];
            if (qi < 0 || static_cast<std::size_t>(qi) >= world_sprite_quad_active_.size()) continue;
            const u8 want = ev.active ? u8{1} : u8{0};
            world_sprite_quad_active_[static_cast<std::size_t>(qi)] = want;
            if (static_cast<std::size_t>(qi) < world_sprite_instances_.size()) {
                world_sprite_instances_[static_cast<std::size_t>(qi)].active = ev.active;
            }
        }
    }
}

void Engine::update_world_sprites_and_lightmaps(const rhi::FrameInput& cam) {
    if (!has_world_ || !device_) {
        return;
    }

    // 1. Live 64-style GoldSrc multi-lightstyle & switchable light (`style 32..63`) lightmap restaging
    if (active_world_light_mesh_.has_lighting_data && !active_world_light_mesh_.face_light_records.empty()) {
        bool styles_dirty = !lightstyles_initialized_;
        for (std::size_t s = 1u; !styles_dirty && s < active_lightstyles_64_.size(); ++s) {
            if (std::abs(active_lightstyles_64_[s] - prev_lightstyles_64_[s]) > 0.008f) {
                styles_dirty = true;
            }
        }
        if (styles_dirty) {
            prev_lightstyles_64_ = active_lightstyles_64_;
            lightstyles_initialized_ = true;
            const u32 updated = formats::restage_bsp30_dynamic_lightmaps(
                active_world_light_mesh_,
                active_lightstyles_64_,
                false
            );
            if (updated > 0u) {
                device_->update_world_lightmap(rhi::WorldTextureData{
                    active_world_light_mesh_.lightmap_width,
                    active_world_light_mesh_.lightmap_height,
                    active_world_light_mesh_.lightmap_rgba8
                });
            }
        }
    }

    // 2. Rebuild 3D world sprites for all 5 GoldSrc orientations, SPR_GROUP / SPR_ANGLED frames,
    //    `renderfx` pulse/strobe/flicker/hologram modulation, and `kRenderGlow` LOS fade
    if (world_sprite_instances_.empty() || world_sprite_base_verts_.empty()) {
        return;
    }

    const f32 cy = std::cos(cam.camera_yaw);
    const f32 sy = std::sin(cam.camera_yaw);
    const f32 cp = std::cos(cam.camera_pitch);
    const f32 sp_sin = std::sin(cam.camera_pitch);
    const Vec3 cam_fwd{sy * cp, sp_sin, -cy * cp};
    const Vec3 cam_up = rhi::compute_camera_up_with_roll(
        cam_fwd,
        cam.camera_roll,
        cam.underwater_warp,
        cam.time_seconds
    );
    const Vec3 cam_right = safe_norm3(math::cross(cam_fwd, cam_up), {cy, 0.0f, sy});
    const Vec3 cam_g = physics::BspCollisionWorld::yup_to_goldsrc(cam.camera_position);

    scratch_world_sprite_verts_.resize(world_sprite_instances_.size() * 6u);
    for (std::size_t i = 0; i < world_sprite_instances_.size(); ++i) {
        const auto& inst = world_sprite_instances_[i];
        const bool is_on = inst.active &&
                           (inst.quad_index < world_sprite_quad_active_.size()
                                ? (world_sprite_quad_active_[inst.quad_index] != 0u)
                                : true);
        rhi::SpriteVertexData* dst = &scratch_world_sprite_verts_[i * 6u];
        if (!is_on || inst.model.frames.empty()) {
            for (int k = 0; k < 6; ++k) {
                dst[k] = rhi::SpriteVertexData{{0.0f, -99999.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}};
            }
            continue;
        }

        // Compute viewer azimuth relative to sprite yaw for SPR_ANGLED 8-way sprites
        const Vec3 spr_g = physics::BspCollisionWorld::yup_to_goldsrc(inst.placement.origin_yup);
        const f32 viewer_az_deg = std::atan2(cam_g.y - spr_g.y, cam_g.x - spr_g.x) * math::kRadToDeg;
        const f32 rel_yaw_deg = viewer_az_deg - inst.placement.angles_goldsrc.y;
        const f32 anim_t = cam.time_seconds * std::max(0.1f, inst.placement.framerate / 10.0f);

        u32 frame_idx = 0u;
        if (!inst.model.groups.empty()) {
            frame_idx = formats::select_spr2_frame(inst.model, 0u, anim_t, rel_yaw_deg);
        } else if (inst.model.frames.size() > 1u) {
            const u32 cyc = static_cast<u32>(std::floor(std::max(0.0f, cam.time_seconds) * std::max(1.0f, inst.placement.framerate)));
            frame_idx = cyc % static_cast<u32>(inst.model.frames.size());
        }
        frame_idx = std::min<u32>(frame_idx, inst.strip_frames > 0u ? (inst.strip_frames - 1u) : 0u);
        const auto& fr = inst.model.frames[std::min<std::size_t>(frame_idx, inst.model.frames.size() - 1u)];

        f32 alpha = rhi::evaluate_goldsrc_renderfx_alpha(
            inst.placement.render_fx,
            inst.placement.alpha,
            cam.time_seconds,
            inst.placement.origin_yup,
            cam.camera_position
        );

        f32 glow_scale = 1.0f;
        if (inst.placement.render_mode == 3u) { // GoldSrc `kRenderGlow` (`CL_GlowBlend`)
            const f32 dist = math::length(math::sub(inst.placement.origin_yup, cam.camera_position));
            glow_scale = std::clamp(dist / 220.0f, 0.45f, 3.25f);
            if (collision_.valid() && dist > 8.0f) {
                const auto tr = collision_.trace_hull(cam_g, spr_g, 0u);
                if (tr.fraction < 0.96f) {
                    alpha = 0.0f; // Glow corona occluded behind world geometry
                }
            }
            if (dist < 48.0f) {
                alpha *= std::clamp(dist / 48.0f, 0.15f, 1.0f);
            }
        }
        if (alpha <= 0.002f) {
            for (int k = 0; k < 6; ++k) {
                dst[k] = rhi::SpriteVertexData{{0.0f, -99999.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}};
            }
            continue;
        }

        Vec3 r_ax{1.0f, 0.0f, 0.0f};
        Vec3 u_ax{0.0f, 1.0f, 0.0f};
        formats::compute_spr2_orientation_axes_yup(
            static_cast<formats::SprOrientation>(std::clamp(inst.model.sprite_type, 0, 4)),
            inst.placement.origin_yup,
            inst.placement.angles_goldsrc,
            cam.camera_position,
            cam_right,
            cam_up,
            r_ax,
            u_ax
        );

        const f32 hw = static_cast<f32>(std::max<u32>(1u, fr.width)) * 0.5f * inst.placement.scale * glow_scale;
        const f32 hh = static_cast<f32>(std::max<u32>(1u, fr.height)) * 0.5f * inst.placement.scale * glow_scale;
        const f32 strip_w = static_cast<f32>(std::max<u32>(1u, inst.cell_w * inst.strip_frames));
        const f32 strip_h = static_cast<f32>(std::max<u32>(1u, inst.cell_h));
        const f32 u0 = (inst.strip_frames > 1u)
            ? ((static_cast<f32>(frame_idx * inst.cell_w) + 0.5f) / strip_w)
            : 0.0f;
        const f32 u1 = (inst.strip_frames > 1u)
            ? ((static_cast<f32>(frame_idx * inst.cell_w) + std::max(1.0f, static_cast<f32>(fr.width) - 0.5f)) / strip_w)
            : 1.0f;
        const f32 v0 = 0.0f;
        const f32 v1 = (fr.height < inst.cell_h)
            ? (static_cast<f32>(fr.height) / strip_h)
            : 1.0f;

        const Vec3 c_pos = inst.placement.origin_yup;
        const Vec3 rx{r_ax.x * hw, r_ax.y * hw, r_ax.z * hw};
        const Vec3 uy{u_ax.x * hh, u_ax.y * hh, u_ax.z * hh};
        const Vec3 p0{c_pos.x - rx.x - uy.x, c_pos.y - rx.y - uy.y, c_pos.z - rx.z - uy.z};
        const Vec3 p1{c_pos.x + rx.x - uy.x, c_pos.y + rx.y - uy.y, c_pos.z + rx.z - uy.z};
        const Vec3 p2{c_pos.x + rx.x + uy.x, c_pos.y + rx.y + uy.y, c_pos.z + rx.z + uy.z};
        const Vec3 p3{c_pos.x - rx.x + uy.x, c_pos.y - rx.y + uy.y, c_pos.z - rx.z + uy.z};
        const Vec3 col = inst.placement.color_rgb;

        const rhi::SpriteVertexData sv0{{p0.x, p0.y, p0.z}, {0.0f, 0.0f}, {u0, v1}, {col.x, col.y, col.z, alpha}};
        const rhi::SpriteVertexData sv1{{p1.x, p1.y, p1.z}, {0.0f, 0.0f}, {u1, v1}, {col.x, col.y, col.z, alpha}};
        const rhi::SpriteVertexData sv2{{p2.x, p2.y, p2.z}, {0.0f, 0.0f}, {u1, v0}, {col.x, col.y, col.z, alpha}};
        const rhi::SpriteVertexData sv3{{p3.x, p3.y, p3.z}, {0.0f, 0.0f}, {u0, v0}, {col.x, col.y, col.z, alpha}};
        dst[0] = sv0;
        dst[1] = sv1;
        dst[2] = sv2;
        dst[3] = sv0;
        dst[4] = sv2;
        dst[5] = sv3;
    }

    device_->update_sprite_vertices(scratch_world_sprite_verts_);
}

void Engine::populate_frame_lighting_and_fx(rhi::FrameInput& effective) {
    // 1. Evaluate 64 GoldSrc lightstyles (including switchable `light` entities on styles 32..63)
    world_sim_.evaluate_lightstyle_scales_64(effective.time_seconds, active_lightstyles_64_);
    for (std::size_t i = 0; i < effective.lightstyles.size(); ++i) {
        effective.lightstyles[i] = active_lightstyles_64_[i];
    }

    // 2. GoldSrc `gamma` & `brightness`, NightVision green amplification, underwater view warp
    effective.gamma = std::clamp(console_.get_float("gamma", 2.5f), 1.8f, 3.2f);
    effective.brightness = std::clamp(console_.get_float("brightness", 0.0f), 0.0f, 2.0f);
    effective.nightvision_on = (cs_nightvision_on_ && cs_has_nightvision_ && !player_dead_);
    effective.underwater_warp = (has_world_ && !effective.use_free_camera && player_.water_level() >= 3);

    // 3. Camera roll (`V_CalcRoll` strafe banking + `ScreenShake` trauma roll/pitch)
    f32 total_roll_rad = std::isfinite(effective.camera_roll) ? effective.camera_roll : 0.0f;
    if (has_world_ && !effective.use_free_camera && !player_dead_) {
        const f32 roll_angle_deg = std::clamp(console_.get_float("sv_rollangle", 2.0f), 0.0f, 15.0f);
        const f32 roll_speed = std::max(10.0f, console_.get_float("sv_rollspeed", 200.0f));
        if (roll_angle_deg > 1e-3f) {
            const Vec3 vel_y = physics::BspCollisionWorld::goldsrc_to_yup(player_.velocity_goldsrc());
            const Vec3 right_y{std::cos(effective.camera_yaw), 0.0f, std::sin(effective.camera_yaw)};
            const f32 side = math::dot(vel_y, right_y);
            const f32 sign = (side < 0.0f) ? -1.0f : 1.0f;
            const f32 abs_side = std::abs(side);
            const f32 roll_deg = (abs_side < roll_speed)
                ? (abs_side * roll_angle_deg / roll_speed)
                : roll_angle_deg;
            total_roll_rad += sign * roll_deg * math::kDegToRad;
        }
        if (shake_timer_ > 0.0f && shake_amplitude_ > 0.0f) {
            const f32 env = std::clamp(shake_timer_, 0.0f, 1.5f);
            const f32 t = effective.time_seconds;
            const f32 shake_rad = std::clamp(shake_amplitude_ * 0.18f * env, 0.0f, 6.0f) * math::kDegToRad;
            total_roll_rad += std::sin(t * 37.0f) * shake_rad;
            effective.camera_pitch = std::clamp(
                effective.camera_pitch + std::cos(t * 43.0f) * shake_rad * 0.45f,
                -1.52f,
                1.52f
            );
        }
    }
    effective.camera_roll = total_roll_rad;

    // 4. `env_fog` distance/density fog (gated by `gl_fog` CVar)
    if (!effective.fog.enabled && has_world_ && console_.get_bool("gl_fog", true)) {
        const auto& mf = world_sim_.map_fog();
        if (mf.present && mf.active && !mf.killed) {
            effective.fog.enabled = true;
            effective.fog.color = mf.color;
            effective.fog.density = mf.density;
            effective.fog.start_dist = mf.start_dist;
            effective.fog.end_dist = mf.end_dist;
        }
    }

    // 5. First-person viewmodel ambient lighting (`R_LightPoint` at local player position)
    if (has_world_) {
        effective.viewmodel_ambient_rgb = sample_entity_ambient_rgb(player_.origin_goldsrc());
    }

    // 6. Prioritized 3D Dynamic Point Lights (`dlight_t` / `elight_t`, gated by `r_dynamic`)
    if (!console_.get_bool("r_dynamic", true)) {
        effective.dynamic_light_count = 0u;
        return;
    }

    u32 dl_count = std::min<u32>(effective.dynamic_light_count, rhi::kMaxDynamicPointLights);
    auto push_dlight = [&](Vec3 pos_yup, f32 radius, Vec3 color, f32 min_light = 0.0f) {
        if (dl_count >= rhi::kMaxDynamicPointLights || radius <= 1.0f) return;
        rhi::DynamicPointLight dl{};
        dl.position_yup = pos_yup;
        dl.radius = radius;
        dl.color = color;
        dl.min_light = min_light;
        effective.dynamic_lights[dl_count++] = dl;
    };

    const f32 cy = std::cos(effective.camera_yaw);
    const f32 sy = std::sin(effective.camera_yaw);
    const f32 cp = std::cos(effective.camera_pitch);
    const f32 sp = std::sin(effective.camera_pitch);
    const Vec3 cam_fwd{sy * cp, sp, -cy * cp};

    // 6a. HEV Flashlight 3D world-raycast spotlight (`CL_AllocDlight` at surface hit)
    if (effective.flashlight_on && has_world_) {
        const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(effective.camera_position);
        const Vec3 fwd_g = physics::BspCollisionWorld::yup_to_goldsrc(cam_fwd);
        const Vec3 end_g{
            eye_g.x + fwd_g.x * 768.0f,
            eye_g.y + fwd_g.y * 768.0f,
            eye_g.z + fwd_g.z * 768.0f
        };
        Vec3 spot_y{
            effective.camera_position.x + cam_fwd.x * 220.0f,
            effective.camera_position.y + cam_fwd.y * 220.0f,
            effective.camera_position.z + cam_fwd.z * 220.0f
        };
        f32 spot_rad = 190.0f;
        if (collision_.valid()) {
            const auto tr = collision_.trace_hull(eye_g, end_g, 0u);
            const Vec3 pull_g{
                tr.end_pos.x - fwd_g.x * 18.0f + tr.plane_normal.x * 12.0f,
                tr.end_pos.y - fwd_g.y * 18.0f + tr.plane_normal.y * 12.0f,
                tr.end_pos.z - fwd_g.z * 18.0f + tr.plane_normal.z * 12.0f
            };
            spot_y = physics::BspCollisionWorld::goldsrc_to_yup(pull_g);
            const f32 hit_dist = tr.fraction * 768.0f;
            spot_rad = std::clamp(115.0f + hit_dist * 0.16f, 115.0f, 240.0f);
        }
        const f32 bat_scale = std::clamp(flashlight_battery_ / 25.0f, 0.35f, 1.0f);
        push_dlight(spot_y, spot_rad, {1.20f * bat_scale, 1.16f * bat_scale, 1.04f * bat_scale});
    }

    // 6b. Local player muzzle flash / Gauss & Egon energy glow
    if (effective.muzzle_flash && has_world_) {
        const Vec3 muz_y{
            effective.camera_position.x + cam_fwd.x * 28.0f,
            effective.camera_position.y + cam_fwd.y * 28.0f - 4.0f,
            effective.camera_position.z + cam_fwd.z * 28.0f
        };
        Vec3 mcol{1.35f, 0.96f, 0.44f};
        if (!mod_arsenal_.is_active() && weapons_.active_weapon() == world::WeaponId::Egon) {
            mcol = {0.48f, 0.88f, 1.45f};
        } else if (!mod_arsenal_.is_active() && weapons_.active_weapon() == world::WeaponId::Gauss) {
            mcol = {1.40f, 1.12f, 0.42f};
        }
        push_dlight(muz_y, 230.0f, mcol);
    }

    // 6c. Active 3D Explosions (RPG, M203, Hand Grenade, HE Grenade, C4)
    for (const auto& ex : explosions_) {
        if (dl_count >= rhi::kMaxDynamicPointLights) break;
        const f32 t = std::clamp(ex.age / std::max(ex.duration, 1e-3f), 0.0f, 1.0f);
        const f32 fade = std::clamp(1.0f - t * 1.15f, 0.0f, 1.0f);
        if (fade <= 0.05f) continue;
        const f32 rad = ex.max_radius * (1.85f + 0.55f * (1.0f - fade)) * fade;
        push_dlight(
            {ex.pos_yup.x, ex.pos_yup.y + 18.0f, ex.pos_yup.z},
            rad,
            {1.55f * fade, 0.92f * fade, 0.32f * fade}
        );
    }

    // 6d. Flying RPG Rocket thruster plume dlights
    for (const auto& pr : projectiles_) {
        if (dl_count >= rhi::kMaxDynamicPointLights) break;
        if (pr.kind == world::ProjectileKind::RpgRocket) {
            push_dlight(
                physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g),
                185.0f,
                {1.25f, 0.78f, 0.28f}
            );
        }
    }

    // 6e. Active energy beams & mounted turret tracers
    for (const auto& bt : beam_trails_) {
        if (dl_count >= rhi::kMaxDynamicPointLights) break;
        const f32 frac = std::clamp(bt.life / std::max(bt.max_life, 1e-3f), 0.0f, 1.0f);
        if (frac > 0.1f) {
            push_dlight(bt.end_yup, 135.0f * frac, {bt.r * 1.15f, bt.g * 1.15f, bt.b * 1.15f});
        }
    }

    // 6f. Firing CS / DM Bots muzzle flash dlights
    for (const auto& bot : cs_match_.bots()) {
        if (dl_count >= rhi::kMaxDynamicPointLights) break;
        if (bot.alive && bot.shoot_pose_hold_s > 0.16f) {
            const Vec3 by = physics::BspCollisionWorld::goldsrc_to_yup(
                {bot.pos_g.x + std::cos(bot.yaw_rad) * 24.0f,
                 bot.pos_g.y + std::sin(bot.yaw_rad) * 24.0f,
                 bot.pos_g.z + 20.0f}
            );
            push_dlight(by, 195.0f, {1.25f, 0.90f, 0.40f});
        }
    }

    for (const auto& npc : world_sim_.npcs()) {
        if (dl_count >= rhi::kMaxDynamicPointLights) break;
        const auto& mind = npc.soldier;
        if (!npc.alive || mind.task != world::SoldierMind::Task::Shoot || mind.done == 0 || mind.elapsed > 0.1f * static_cast<f32>(mind.done)) continue;
        push_dlight(physics::BspCollisionWorld::goldsrc_to_yup({npc.origin_goldsrc.x + std::cos(npc.yaw_radians) * 28.0f,
                                                                npc.origin_goldsrc.y + std::sin(npc.yaw_radians) * 28.0f, npc.origin_goldsrc.z + 52.0f}),
                    195.0f, {1.25f, 0.90f, 0.40f});
    }

    for (const auto& other : other_players()) {
        if (dl_count >= rhi::kMaxDynamicPointLights) break;
        if (!other.alive || remote_anim_trackers_[other.slot % net::kMaxPlayers].shoot_hold_s <= 0.08f) continue;
        const f32 yaw = other.view_yaw();
        push_dlight({other.origin_yup.x + std::sin(yaw) * 24.0f, other.origin_yup.y + 20.0f, other.origin_yup.z - std::cos(yaw) * 24.0f},
                    195.0f, {1.25f, 0.90f, 0.40f});
    }

    effective.dynamic_light_count = dl_count;
}

void Engine::spawn_surface_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, char mat_char, bool is_scorch) {
    const int max_cfg = std::clamp(static_cast<int>(console_.get_float("r_decals", 256.0f)), 0, static_cast<int>(kMaxBulletDecalsCap));
    keep_newest_marks(static_cast<std::size_t>(max_cfg));
    if (max_cfg <= 0) return;

    Vec3 n_g = normal_goldsrc;
    const f32 nlen = std::sqrt(n_g.x * n_g.x + n_g.y * n_g.y + n_g.z * n_g.z);
    if (nlen < 1e-4f) return;
    n_g = {n_g.x / nlen, n_g.y / nlen, n_g.z / nlen};

    SurfaceMark mark{};
    if (collision_.valid()) { // On a door, a lift or a crate?
        const auto behind = collision_.trace_hull(math::add(hit_pos_goldsrc, math::scale(n_g, 3.0f)), math::add(hit_pos_goldsrc, math::scale(n_g, -6.0f)), 0u);
        if (behind.fraction < 1.0f && behind.hit_entity_id > 0) mark.entity_id = behind.hit_entity_id;
    }
    const auto pose = world_sim_.entity_pose(mark.entity_id);
    if (mark.entity_id > 0 && !pose) return; // The shot has just broken it

    const Vec3 center_g{
        hit_pos_goldsrc.x + n_g.x * 0.12f,
        hit_pos_goldsrc.y + n_g.y * 0.12f,
        hit_pos_goldsrc.z + n_g.z * 0.12f
    };
    const Vec3 c_y = physics::BspCollisionWorld::goldsrc_to_yup(center_g);
    const Vec3 n_y = safe_norm3(physics::BspCollisionWorld::goldsrc_to_yup(n_g), {0.0f, 1.0f, 0.0f});

    const Vec3 ref_up = (std::abs(n_y.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 u = safe_norm3(math::cross(ref_up, n_y), {1.0f, 0.0f, 0.0f});
    const Vec3 v = math::cross(n_y, u);

    // Select 4x4 procedural decal atlas tile (128x128, 32x32 per tile):
    // Row 0 (v 0.00..0.25): Col 0 Concrete, Col 1 Metal/Glass, Col 2 Blood, Col 3 Heavy Blood
    // Row 1 (v 0.25..0.50): Col 0 Wood/Tile, Col 1 Explosion Scorch, Col 2 Blood2, Col 3 Heavy Blood2
    // Row 2 (v 0.50..0.75): Col 0..3 Classic GoldSrc Spraypaint Stencils (cl_logo 0..3)
    constexpr f32 kInsetU = 0.75f / 128.0f;
    constexpr f32 kInsetV = 0.75f / 128.0f;
    u32 col = 0u, row = 0u;
    f32 half_ext = 3.5f;
    if (mat_char >= '0' && mat_char <= '3') {
        col = static_cast<u32>(mat_char - '0') & 3u;
        row = 2u;
        half_ext = 18.0f;
    } else if (is_scorch) {
        col = 1u; row = 1u;
        half_ext = 19.0f;
    } else if (mat_char == 'B' || mat_char == 'H') {
        const u32 variant = marks_made_ & 1u;
        col = (mat_char == 'H') ? 3u : 2u;
        row = variant;
        half_ext = (mat_char == 'H') ? 13.5f : 9.2f;
    } else if (mat_char == formats::kCharTexMetal || mat_char == formats::kCharTexGrate ||
               mat_char == formats::kCharTexComputer || mat_char == formats::kCharTexVent ||
               mat_char == formats::kCharTexGlass) {
        col = 1u; row = 0u;
        half_ext = 2.9f;
    } else if (mat_char == formats::kCharTexWood || mat_char == formats::kCharTexTile) {
        col = 0u; row = 1u;
        half_ext = 3.7f;
    }
    const f32 u0 = static_cast<f32>(col) * 0.25f + kInsetU;
    const f32 u1 = static_cast<f32>(col + 1u) * 0.25f - kInsetU;
    const f32 v0 = static_cast<f32>(row) * 0.25f + kInsetV;
    const f32 v1 = static_cast<f32>(row + 1u) * 0.25f - kInsetV;

    // Sample local GoldSrc lightmap ambient so decals sit naturally inside dark corridors AND light up under flashlight/dlights
    const Vec2 lm_packed = sample_entity_ambient_packed({
        hit_pos_goldsrc.x + n_g.x * 4.0f,
        hit_pos_goldsrc.y + n_g.y * 4.0f,
        hit_pos_goldsrc.z + n_g.z * 4.0f
    });

    auto make_vert = [&](f32 sx, f32 sy, f32 tu, f32 tv) -> rhi::WorldVertexData {
        return rhi::WorldVertexData{
            {
                c_y.x + (u.x * sx + v.x * sy) * half_ext,
                c_y.y + (u.y * sx + v.y * sy) * half_ext,
                c_y.z + (u.z * sx + v.z * sy) * half_ext
            },
            {n_y.x, n_y.y, n_y.z},
            {tu, tv},
            {lm_packed.x, lm_packed.y},
            6.0f // Surface-lit decal flag (receives local ambient + dynamic point lights + fog)
        };
    };

    const rhi::WorldVertexData q0 = make_vert(-1.0f, -1.0f, u0, v1);
    const rhi::WorldVertexData q1 = make_vert( 1.0f, -1.0f, u1, v1);
    const rhi::WorldVertexData q2 = make_vert( 1.0f,  1.0f, u1, v0);
    const rhi::WorldVertexData q3 = make_vert(-1.0f,  1.0f, u0, v0);
    mark.quad = {q0, q1, q2, q0, q2, q3};
    mark.at_home = mark.quad;
    mark.is_logo = mat_char >= '0' && mat_char <= '3';
    if (pose) {
        for (auto& vert : mark.at_home) {
            const auto turned_back = [&](Vec3 d) { return Vec3{math::dot(d, pose->x), math::dot(d, pose->y), math::dot(d, pose->z)}; };
            const Vec3 at = turned_back(math::sub({vert.pos[0], vert.pos[1], vert.pos[2]}, pose->origin));
            const Vec3 normal = turned_back({vert.normal[0], vert.normal[1], vert.normal[2]});
            vert = {{at.x, at.y, at.z}, {normal.x, normal.y, normal.z}, {vert.uv[0], vert.uv[1]}, {vert.lm_uv[0], vert.lm_uv[1]}, vert.flags};
        }
    }
    keep_newest_marks(static_cast<std::size_t>(max_cfg) - 1u);
    surface_marks_.push_back(mark);
    ++marks_made_;
    decals_dirty_ = true;
}

std::vector<Vec3> Engine::marks_yup() const {
    std::vector<Vec3> out;
    for (const auto& mark : surface_marks_) { // Two corners that are opposite to each other
        const auto& a = mark.quad[0].pos;
        const auto& b = mark.quad[2].pos;
        out.push_back({(a[0] + b[0]) * 0.5f, (a[1] + b[1]) * 0.5f, (a[2] + b[2]) * 0.5f});
    }
    return out;
}

void Engine::keep_newest_marks(std::size_t count) {
    if (surface_marks_.size() <= count) return;
    surface_marks_.erase(surface_marks_.begin(), surface_marks_.end() - static_cast<std::ptrdiff_t>(count));
    decals_dirty_ = true;
}

// A hole in a door goes along when the door opens, and one in a window is gone with the glass
void Engine::move_marks_with_things() {
    i32 last_id = 0; // Marks on the same thing often follow each other
    std::optional<world::WorldSimulation::EntityPose> pose;
    const auto is_gone = [&](SurfaceMark& mark) {
        if (mark.entity_id <= 0) return false;
        if (mark.entity_id != last_id) {
            last_id = mark.entity_id;
            pose = world_sim_.entity_pose(last_id);
        }
        if (!pose) return true;
        const auto turned = [&](const f32 (&v)[3]) {
            return Vec3{pose->x.x * v[0] + pose->y.x * v[1] + pose->z.x * v[2], pose->x.y * v[0] + pose->y.y * v[1] + pose->z.y * v[2],
                        pose->x.z * v[0] + pose->y.z * v[1] + pose->z.z * v[2]};
        };
        for (std::size_t i = 0; i < mark.quad.size(); ++i) {
            auto& vert = mark.quad[i];
            const Vec3 at = math::add(pose->origin, turned(mark.at_home[i].pos));
            if (math::length_sq(math::sub(at, {vert.pos[0], vert.pos[1], vert.pos[2]})) < 1e-6f) continue;
            const Vec3 normal = turned(mark.at_home[i].normal);
            vert = {{at.x, at.y, at.z}, {normal.x, normal.y, normal.z}, {vert.uv[0], vert.uv[1]}, {vert.lm_uv[0], vert.lm_uv[1]}, vert.flags};
            decals_dirty_ = true;
        }
        return false;
    };
    if (std::erase_if(surface_marks_, is_gone) > 0) decals_dirty_ = true;
}

// What a fight leaves behind. The logos of the players stay.
void Engine::clear_traces_of_fight() {
    sparks_.clear();
    beam_trails_.clear();
    explosions_.clear();
    projectiles_.clear();
    shake_timer_ = 0.0f;
    shake_amplitude_ = 0.0f;
    if (std::erase_if(surface_marks_, [](const SurfaceMark& mark) { return !mark.is_logo; }) > 0) decals_dirty_ = true;
}


void Engine::spawn_blood_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, bool heavy_splatter) {
    spawn_surface_decal(hit_pos_goldsrc, normal_goldsrc, heavy_splatter ? 'H' : 'B', false);
}

void Engine::spawn_spray_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, u8 logo_id) {
    spawn_surface_decal(hit_pos_goldsrc, normal_goldsrc, static_cast<char>('0' + (logo_id & 3u)), false);
}

void Engine::spawn_blood_fx(Vec3 hit_pos_goldsrc, Vec3 shot_dir_goldsrc, bool headshot, bool killed) {
    const Vec3 pos_y = physics::BspCollisionWorld::goldsrc_to_yup(hit_pos_goldsrc);
    const Vec3 dir_g = safe_norm3(shot_dir_goldsrc, {1.0f, 0.0f, 0.0f});
    const Vec3 dir_y = safe_norm3(physics::BspCollisionWorld::goldsrc_to_yup(dir_g), {0.0f, 0.0f, -1.0f});

    auto next_rand = [&]() -> f32 {
        spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
        return (static_cast<f32>((spread_rng_ >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
    };

    // 1. Immediate crimson blood mist + arterial droplet spray (GoldSrc TE_BLOODSPRITE / TE_BLOODSTREAM style)
    const int droplet_count = headshot ? 18 : (killed ? 14 : 10);
    for (int i = 0; i < droplet_count; ++i) {
        if (sparks_.size() >= 256u) {
            sparks_.erase(sparks_.begin());
        }
        const bool is_mist = (i < (headshot ? 4 : 2));
        const f32 speed = is_mist
            ? (18.0f + std::abs(next_rand()) * 32.0f)
            : (65.0f + std::abs(next_rand()) * (headshot ? 175.0f : 125.0f));
        const f32 dir_sign = (i % 3 == 0) ? -0.45f : 0.85f; // entry puff + exit spray
        SparkParticle sp{};
        sp.pos_yup = {
            pos_y.x + next_rand() * 2.2f,
            pos_y.y + next_rand() * 2.2f,
            pos_y.z + next_rand() * 2.2f
        };
        sp.vel_yup = {
            (dir_y.x * dir_sign + next_rand() * 0.72f) * speed,
            (dir_y.y * dir_sign + 0.30f + std::abs(next_rand()) * 0.60f) * speed,
            (dir_y.z * dir_sign + next_rand() * 0.72f) * speed
        };
        const f32 life = is_mist ? (0.24f + std::abs(next_rand()) * 0.14f)
                                 : (0.34f + std::abs(next_rand()) * 0.28f);
        sp.life = life;
        sp.max_life = life;
        const f32 bright = 0.72f + std::abs(next_rand()) * 0.28f;
        sp.r = (headshot ? 0.86f : 0.74f) * bright;
        sp.g = 0.04f * bright;
        sp.b = 0.04f * bright;
        sp.base_size = is_mist ? (headshot ? 8.5f : 6.2f) : (2.6f + std::abs(next_rand()) * (headshot ? 3.2f : 2.2f));
        sp.custom_color = true;
        sparks_.push_back(sp);
    }

    // 2. Project blood splatter decal onto wall behind target & floor beneath target (GoldSrc TraceBleed)
    if (collision_.valid()) {
        const f32 bleed_dist = headshot ? 172.0f : 128.0f;
        const Vec3 behind_end{
            hit_pos_goldsrc.x + dir_g.x * bleed_dist,
            hit_pos_goldsrc.y + dir_g.y * bleed_dist,
            hit_pos_goldsrc.z + dir_g.z * bleed_dist - 22.0f
        };
        const auto tr_back = collision_.trace_hull(hit_pos_goldsrc, behind_end, 0u);
        if (!tr_back.start_solid && !tr_back.all_solid && tr_back.fraction < 1.0f) {
            spawn_blood_decal(tr_back.end_pos, tr_back.plane_normal, headshot || killed);
        }
        if (headshot || killed || ((spread_rng_ & 1u) != 0u)) {
            const Vec3 floor_end{
                hit_pos_goldsrc.x + dir_g.x * 24.0f,
                hit_pos_goldsrc.y + dir_g.y * 24.0f,
                hit_pos_goldsrc.z - 96.0f
            };
            const auto tr_floor = collision_.trace_hull(hit_pos_goldsrc, floor_end, 0u);
            if (!tr_floor.start_solid && !tr_floor.all_solid && tr_floor.fraction < 1.0f) {
                spawn_blood_decal(tr_floor.end_pos, tr_floor.plane_normal, killed);
            }
        }
    }
}

void Engine::append_beam_ribbon_quads(
    std::vector<rhi::SpriteVertexData>& out_verts,
    Vec3 start_yup,
    Vec3 end_yup,
    Vec3 cam_pos_yup,
    f32 half_width,
    f32 r,
    f32 g,
    f32 b,
    f32 alpha,
    f32 time_seconds,
    f32 noise_amp
) {
    const Vec3 delta = math::sub(end_yup, start_yup);
    const f32 len = math::length(delta);
    if (!std::isfinite(len) || len < 0.25f || half_width <= 0.05f || alpha <= 0.002f) {
        return;
    }

    const Vec3 beam_dir{delta.x / len, delta.y / len, delta.z / len};
    const Vec3 mid{
        (start_yup.x + end_yup.x) * 0.5f,
        (start_yup.y + end_yup.y) * 0.5f,
        (start_yup.z + end_yup.z) * 0.5f
    };
    Vec3 to_cam = math::sub(cam_pos_yup, mid);
    if (math::length_sq(to_cam) < 1e-4f) {
        to_cam = {0.0f, 1.0f, 0.0f};
    }
    Vec3 side = math::cross(beam_dir, to_cam);
    if (math::length_sq(side) < 1e-6f) {
        const Vec3 fallback_up = (std::abs(beam_dir.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        side = math::cross(beam_dir, fallback_up);
    }
    side = safe_norm3(side, {0.0f, 1.0f, 0.0f});
    const Vec3 ortho = safe_norm3(math::cross(beam_dir, side), {1.0f, 0.0f, 0.0f});

    const int segs = (noise_amp > 0.05f) ? std::clamp(static_cast<int>(len / 48.0f), 4, 14) : 1;
    Vec3 prev_p = start_yup;
    for (int s = 1; s <= segs; ++s) {
        const f32 t = static_cast<f32>(s) / static_cast<f32>(segs);
        Vec3 cur_p{
            start_yup.x + delta.x * t,
            start_yup.y + delta.y * t,
            start_yup.z + delta.z * t
        };
        if (noise_amp > 0.05f && s < segs) {
            const f32 env = std::sin(t * math::kPi);
            const f32 j1 = std::sin(time_seconds * 41.0f + static_cast<f32>(s) * 2.7f) * noise_amp * env;
            const f32 j2 = std::cos(time_seconds * 53.0f + static_cast<f32>(s) * 3.9f) * noise_amp * env;
            cur_p.x += side.x * j1 + ortho.x * j2;
            cur_p.y += side.y * j1 + ortho.y * j2;
            cur_p.z += side.z * j1 + ortho.z * j2;
        }

        Vec3 seg_side = math::cross(math::sub(cur_p, prev_p), math::sub(cam_pos_yup, cur_p));
        seg_side = safe_norm3(seg_side, side);
        const Vec3 off{seg_side.x * half_width, seg_side.y * half_width, seg_side.z * half_width};

        const Vec3 p0{prev_p.x - off.x, prev_p.y - off.y, prev_p.z - off.z};
        const Vec3 p1{cur_p.x  - off.x, cur_p.y  - off.y, cur_p.z  - off.z};
        const Vec3 p2{cur_p.x  + off.x, cur_p.y  + off.y, cur_p.z  + off.z};
        const Vec3 p3{prev_p.x + off.x, prev_p.y + off.y, prev_p.z + off.z};

        // Sample across the radial glow sprite center (u=0.5 along beam, v=0..1 across width) for soft glowing edges!
        const rhi::SpriteVertexData v0{{p0.x, p0.y, p0.z}, {0.0f, 0.0f}, {0.5f, 1.0f}, {r, g, b, alpha}};
        const rhi::SpriteVertexData v1{{p1.x, p1.y, p1.z}, {0.0f, 0.0f}, {0.5f, 1.0f}, {r, g, b, alpha}};
        const rhi::SpriteVertexData v2{{p2.x, p2.y, p2.z}, {0.0f, 0.0f}, {0.5f, 0.0f}, {r, g, b, alpha}};
        const rhi::SpriteVertexData v3{{p3.x, p3.y, p3.z}, {0.0f, 0.0f}, {0.5f, 0.0f}, {r, g, b, alpha}};
        out_verts.push_back(v0);
        out_verts.push_back(v1);
        out_verts.push_back(v2);
        out_verts.push_back(v0);
        out_verts.push_back(v2);
        out_verts.push_back(v3);

        prev_p = cur_p;
    }
}

} // namespace gsr::runtime

#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/rt_scene_extract.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

[[nodiscard]] constexpr u32 pack_rgba8(u8 r, u8 g, u8 b, u8 a) noexcept {
    return static_cast<u32>(r) |
           (static_cast<u32>(g) << 8u) |
           (static_cast<u32>(b) << 16u) |
           (static_cast<u32>(a) << 24u);
}

[[nodiscard]] u32 encode_oct_normal(Vec3 n) noexcept {
    float inv_l1 = 1.0f / (std::abs(n.x) + std::abs(n.y) + std::abs(n.z) + 1e-8f);
    float ox = n.x * inv_l1, oy = n.y * inv_l1;
    if (n.z < 0.0f) {
        float nx = (1.0f - std::abs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
        float ny = (1.0f - std::abs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
        ox = nx; oy = ny;
    }
    int16_t ix = static_cast<int16_t>(std::round(std::clamp(ox, -1.0f, 1.0f) * 32767.0f));
    int16_t iy = static_cast<int16_t>(std::round(std::clamp(oy, -1.0f, 1.0f) * 32767.0f));
    u32 packed = (static_cast<u32>(static_cast<uint16_t>(ix))) | (static_cast<u32>(static_cast<uint16_t>(iy)) << 16u);
    return packed;
}

[[nodiscard]] f32 wrap_angle_delta_rad(f32 a, f32 b) noexcept {
    f32 d = a - b;
    constexpr f32 kTwoPi = 2.0f * math::kPi;
    while (d > math::kPi) d -= kTwoPi;
    while (d < -math::kPi) d += kTwoPi;
    return std::abs(d);
}

[[nodiscard]] Vec3 camera_forward_yup(f32 yaw_rad, f32 pitch_rad) noexcept {
    const f32 cp = std::cos(pitch_rad);
    return {
        std::sin(yaw_rad) * cp,
        std::sin(pitch_rad),
        -std::cos(yaw_rad) * cp
    };
}

} // namespace

void Engine::build_and_upload_rt_world_scene(
    const formats::BspWorldMesh& mesh,
    const std::vector<std::filesystem::path>& wad_search_dirs,
    std::string_view map_label
) {
    if (!device_) {
        return;
    }

    // 1. Load GoldSrc lights.rad + optional <map_stem>.rad for authentic emissive surfaces
    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        mem_assets = registered_assets_;
    }

    formats::LightsRadTable rad_table;
    auto try_load_rad = [&](const std::string& rel_path) {
        if (auto raw = load_asset_bytes(rel_path, wad_search_dirs, mem_assets, &vfs_); raw && !raw->empty()) {
            (void)rad_table.parse(std::string_view(reinterpret_cast<const char*>(raw->data()), raw->size()));
        }
    };
    try_load_rad("lights.rad");
    if (!map_label.empty()) {
        std::string stem = formats::to_lower_ascii(std::filesystem::path(map_label).stem().string());
        if (!stem.empty()) {
            try_load_rad("maps/" + stem + ".rad");
            try_load_rad(stem + ".rad");
        }
    }

    // 2. Collect per-texture batch usage flags (sky, alpha-masked, blend/rendermode)
    const std::size_t tex_cnt = mesh.textures.size();
    std::vector<bool> tex_is_sky(tex_cnt, false);
    std::vector<bool> tex_alpha_masked(tex_cnt, false);
    std::vector<u8> tex_blend_mode(tex_cnt, 0u);
    std::vector<u8> tex_render_mode(tex_cnt, 0u);
    rt_translucent_world_batch_count_ = 0u;

    for (const auto& b : mesh.batches) {
        if (b.blend_mode != 0u) {
            ++rt_translucent_world_batch_count_;
        }
        if (b.texture_index >= tex_cnt) {
            continue;
        }
        tex_is_sky[b.texture_index] = tex_is_sky[b.texture_index] || b.is_sky;
        tex_alpha_masked[b.texture_index] = tex_alpha_masked[b.texture_index] || b.alpha_masked;
        tex_blend_mode[b.texture_index] = std::max(tex_blend_mode[b.texture_index], b.blend_mode);
        if (b.render_mode != 0u) {
            tex_render_mode[b.texture_index] = b.render_mode;
        }
    }

    // 3. Classify every world texture into PBR + Emissive + Reactive/Transparency material table
    std::vector<formats::PbrMaterialProfile> pbr_profiles(tex_cnt);
    rt_materials_.resize(tex_cnt);
    for (std::size_t ti = 0u; ti < tex_cnt; ++ti) {
        const auto& tex = mesh.textures[ti];
        const bool anim = (ti < mesh.texture_anims.size()) &&
                          !mesh.texture_anims[ti].is_random_tiled &&
                          (mesh.texture_anims[ti].primary_frames.size() > 1u ||
                           mesh.texture_anims[ti].alt_frames.size() > 1u);
        const bool scroll = (ti < mesh.texture_anims.size()) && mesh.texture_anims[ti].is_scrolling;
        const bool water = (!tex.name.empty() && (tex.name[0] == '!' || tex.name[0] == '*'));

        formats::PbrClassifyInput ci{};
        ci.texture_name = tex.name;
        ci.material_char = surface_materials_.classify(tex.name);
        ci.is_sky = tex_is_sky[ti];
        ci.is_water = water;
        ci.alpha_masked = tex_alpha_masked[ti] || tex.alpha_masked;
        ci.blend_mode = tex_blend_mode[ti];
        ci.render_mode = tex_render_mode[ti];
        ci.is_animated = anim;
        ci.is_scrolling = scroll;

        const auto prof = formats::classify_goldsrc_pbr_material(ci, &rad_table);
        pbr_profiles[ti] = prof;

        rhi::RtMaterialData m{};
        m.roughness = prof.roughness;
        m.metallic = prof.metallic;
        m.reactive_weight = prof.reactive_weight;
        m.transparency_weight = prof.transparency_weight;
        m.emissive_rgb[0] = prof.emissive_rgb.x;
        m.emissive_rgb[1] = prof.emissive_rgb.y;
        m.emissive_rgb[2] = prof.emissive_rgb.z;
        m.emissive_strength = prof.emissive_strength;
        m.f0_rgb[0] = prof.f0_rgb.x;
        m.f0_rgb[1] = prof.f0_rgb.y;
        m.f0_rgb[2] = prof.f0_rgb.z;
        m.surface_flags = prof.surface_flags;
        m.material_class = static_cast<u32>(prof.material_class);
        rt_materials_[ti] = m;
    }

    // 4. Partition full non-PVS static worldspawn (model_index == 0) vs dynamic brush submodels (> 0)
    const auto geom_part = formats::partition_bsp_rt_geometry(mesh);
    rt_static_world_indices_ = geom_part.static_world_indices;
    rt_static_world_batches_.clear();
    rt_static_world_batches_.reserve(geom_part.static_world_batches.size());
    for (const auto& sb : geom_part.static_world_batches) {
        rt_static_world_batches_.push_back(rhi::WorldBatchData{
            sb.texture_index, sb.first_index, sb.index_count, sb.is_sky,
            sb.blend_mode, sb.alpha, sb.center_yup, sb.alpha_masked,
            sb.render_mode, sb.render_fx, sb.render_color
        });
    }

    // 4b. Precompute per-texture average sRGB RGBA8 albedo and build per-triangle RT surface metadata
    struct AvgRgba8 {
        u8 r = 180u;
        u8 g = 180u;
        u8 b = 180u;
        u8 a = 255u;
    };
    std::vector<AvgRgba8> tex_avg_albedo(tex_cnt);
    for (std::size_t ti = 0u; ti < tex_cnt; ++ti) {
        const auto& tex = mesh.textures[ti];
        const bool alpha_masked = tex_alpha_masked[ti] || tex.alpha_masked;
        const std::size_t pixel_count = tex.rgba8.size() / 4u;
        AvgRgba8 avg{};
        if (pixel_count > 0u) {
            const std::size_t stride = std::max<std::size_t>(1u, pixel_count / 1024u);
            u64 sum_r = 0u;
            u64 sum_g = 0u;
            u64 sum_b = 0u;
            u64 sample_cnt = 0u;
            for (std::size_t p = 0u; p < pixel_count; p += stride) {
                const std::size_t off = p * 4u;
                const u8 pa = tex.rgba8[off + 3u];
                if (alpha_masked && pa < 128u) {
                    continue;
                }
                sum_r += tex.rgba8[off + 0u];
                sum_g += tex.rgba8[off + 1u];
                sum_b += tex.rgba8[off + 2u];
                ++sample_cnt;
            }
            if (sample_cnt == 0u && stride > 1u && alpha_masked) {
                for (std::size_t p = 0u; p < pixel_count; ++p) {
                    const std::size_t off = p * 4u;
                    if (tex.rgba8[off + 3u] < 128u) {
                        continue;
                    }
                    sum_r += tex.rgba8[off + 0u];
                    sum_g += tex.rgba8[off + 1u];
                    sum_b += tex.rgba8[off + 2u];
                    ++sample_cnt;
                }
            }
            if (sample_cnt > 0u) {
                avg.r = static_cast<u8>((sum_r + (sample_cnt / 2u)) / sample_cnt);
                avg.g = static_cast<u8>((sum_g + (sample_cnt / 2u)) / sample_cnt);
                avg.b = static_cast<u8>((sum_b + (sample_cnt / 2u)) / sample_cnt);
                avg.a = 255u;
            }
        }
        tex_avg_albedo[ti] = avg;
    }

    const std::size_t static_idx_count = rt_static_world_indices_.size();
    const std::size_t static_tri_count = static_idx_count / 3u;
    const std::size_t mesh_vert_count = mesh.vertices.size();
    rt_static_triangle_surfaces_.assign(
        static_tri_count,
        rhi::RtTriangleSurface{0u, 0xFFB8B8B8u, 0u, 0u}
    );

    for (const auto& batch : rt_static_world_batches_) {
        AvgRgba8 albedo{};
        if (batch.texture_index < tex_avg_albedo.size()) {
            albedo = tex_avg_albedo[batch.texture_index];
        }
        const Vec3 rc = batch.render_color;
        const bool rc_nonzero = (rc.x > 1e-4f) || (rc.y > 1e-4f) || (rc.z > 1e-4f);
        const bool rc_nonwhite = (std::abs(rc.x - 1.0f) > 1e-3f) ||
                                 (std::abs(rc.y - 1.0f) > 1e-3f) ||
                                 (std::abs(rc.z - 1.0f) > 1e-3f);
        if (rc_nonzero && rc_nonwhite) {
            albedo.r = static_cast<u8>(std::round(std::clamp(static_cast<f32>(albedo.r) * rc.x, 0.0f, 255.0f)));
            albedo.g = static_cast<u8>(std::round(std::clamp(static_cast<f32>(albedo.g) * rc.y, 0.0f, 255.0f)));
            albedo.b = static_cast<u8>(std::round(std::clamp(static_cast<f32>(albedo.b) * rc.z, 0.0f, 255.0f)));
        }
        const u32 batch_packed_albedo = pack_rgba8(albedo.r, albedo.g, albedo.b, 255u);

        u32 batch_packed_emissive = 0u;
        if (batch.texture_index < rt_materials_.size()) {
            const auto& mat = rt_materials_[batch.texture_index];
            const u8 er = static_cast<u8>(std::round(std::clamp(mat.emissive_rgb[0], 0.0f, 1.0f) * 255.0f));
            const u8 eg = static_cast<u8>(std::round(std::clamp(mat.emissive_rgb[1], 0.0f, 1.0f) * 255.0f));
            const u8 eb = static_cast<u8>(std::round(std::clamp(mat.emissive_rgb[2], 0.0f, 1.0f) * 255.0f));
            const u8 ea = static_cast<u8>(std::round(std::clamp(mat.emissive_strength / 16.0f, 0.0f, 1.0f) * 255.0f));
            batch_packed_emissive = pack_rgba8(er, eg, eb, ea);
        }

        const u32 batch_material_index = batch.texture_index;

        for (u32 k = 0u; k + 2u < batch.index_count; k += 3u) {
            const std::size_t base_idx = static_cast<std::size_t>(batch.first_index) + static_cast<std::size_t>(k);
            if (base_idx + 2u >= static_idx_count) {
                break;
            }
            const std::size_t tri_idx = base_idx / 3u;
            if (tri_idx >= static_tri_count) {
                break;
            }

            const u32 i0 = rt_static_world_indices_[base_idx + 0u];
            const u32 i1 = rt_static_world_indices_[base_idx + 1u];
            const u32 i2 = rt_static_world_indices_[base_idx + 2u];

            Vec3 face_n{0.0f, 1.0f, 0.0f};
            if (i0 < mesh_vert_count && i1 < mesh_vert_count && i2 < mesh_vert_count) {
                const auto& v0 = mesh.vertices[i0];
                const auto& v1 = mesh.vertices[i1];
                const auto& v2 = mesh.vertices[i2];

                const f32 e1x = v1.pos[0] - v0.pos[0];
                const f32 e1y = v1.pos[1] - v0.pos[1];
                const f32 e1z = v1.pos[2] - v0.pos[2];

                const f32 e2x = v2.pos[0] - v0.pos[0];
                const f32 e2y = v2.pos[1] - v0.pos[1];
                const f32 e2z = v2.pos[2] - v0.pos[2];

                const f32 cx = e1y * e2z - e1z * e2y;
                const f32 cy = e1z * e2x - e1x * e2z;
                const f32 cz = e1x * e2y - e1y * e2x;
                const f32 clen_sq = cx * cx + cy * cy + cz * cz;

                if (clen_sq > 1e-12f) {
                    const f32 inv_len = 1.0f / std::sqrt(clen_sq);
                    face_n = {cx * inv_len, cy * inv_len, cz * inv_len};
                } else {
                    const f32 sx = v0.normal[0] + v1.normal[0] + v2.normal[0];
                    const f32 sy = v0.normal[1] + v1.normal[1] + v2.normal[1];
                    const f32 sz = v0.normal[2] + v1.normal[2] + v2.normal[2];
                    const f32 slen_sq = sx * sx + sy * sy + sz * sz;
                    if (slen_sq > 1e-12f) {
                        const f32 inv_len = 1.0f / std::sqrt(slen_sq);
                        face_n = {sx * inv_len, sy * inv_len, sz * inv_len};
                    }
                }
            }

            rhi::RtTriangleSurface surf{};
            surf.packed_normal_oct = encode_oct_normal(face_n);
            surf.packed_albedo_rgba8 = batch_packed_albedo;
            surf.packed_emissive_rgba8 = batch_packed_emissive;
            surf.material_index = batch_material_index;
            rt_static_triangle_surfaces_[tri_idx] = surf;
        }
    }

    rt_dynamic_submodel_indices_ = geom_part.dynamic_submodel_indices;
    rt_dynamic_submodels_.clear();
    rt_dynamic_submodels_.reserve(geom_part.dynamic_submodels.size());
    for (const auto& ds : geom_part.dynamic_submodels) {
        rhi::RtDynamicSubmodelSpan span{};
        span.model_index = ds.model_index;
        span.first_vertex = ds.first_vertex;
        span.vertex_count = ds.vertex_count;
        span.first_index = ds.first_index;
        span.index_count = ds.index_count;
        span.texture_index = ds.texture_index;
        span.alpha_masked = ds.alpha_masked;
        span.blend_mode = ds.blend_mode;
        if (ds.texture_index < rt_materials_.size()) {
            span.reactive_weight = rt_materials_[ds.texture_index].reactive_weight;
            span.transparency_weight = rt_materials_[ds.texture_index].transparency_weight;
        }
        rt_dynamic_submodels_.push_back(span);
    }

    // 5. Extract BSP light, light_spot, light_environment, and clustered emissive area lights
    const auto extracted = formats::extract_bsp_rt_lighting(mesh, pbr_profiles, rhi::kRtMaxFrameLights);
    rt_sky_ambient_linear_ = extracted.sky_ambient_linear;
    rt_sun_direction_yup_ = extracted.sun_direction_yup;
    rt_sun_color_linear_ = extracted.sun_color_linear;
    rt_has_sun_light_ = extracted.has_sun_light;

    rt_static_lights_.clear();
    rt_static_lights_.reserve(extracted.lights.size());
    for (const auto& el : extracted.lights) {
        rhi::RtLightData rl{};
        rl.position_yup[0] = el.position_yup.x;
        rl.position_yup[1] = el.position_yup.y;
        rl.position_yup[2] = el.position_yup.z;
        rl.radius = el.radius;
        rl.direction_yup[0] = el.direction_yup.x;
        rl.direction_yup[1] = el.direction_yup.y;
        rl.direction_yup[2] = el.direction_yup.z;
        rl.range = el.range;
        rl.color_linear[0] = el.color_linear.x;
        rl.color_linear[1] = el.color_linear.y;
        rl.color_linear[2] = el.color_linear.z;
        rl.intensity = el.intensity;
        rl.cos_inner_cone = el.cos_inner_cone;
        rl.cos_outer_cone = el.cos_outer_cone;
        rl.light_type = static_cast<u32>(el.kind);
        rl.lightstyle_index = el.lightstyle_index;
        rt_static_lights_.push_back(rl);
    }

    // 6. Reset per-frame motion history & snapshot initial world positions for dynamic submodels + animated studios
    rt_tracked_world_slices_.clear();
    rt_dirty_world_slice_index_.clear();
    rt_dirty_world_slices_.clear();
    rt_dirty_world_prev_pos_.clear();
    rt_prev_dyn_entity_verts_.clear();
    rt_cur_dyn_entity_verts_.clear();
    rt_frame_dyn_prev_pos_.clear();
    rt_has_prev_camera_ = false;

    auto snapshot_world_slice = [&](u32 first_v, u32 count) {
        if (count == 0u || static_cast<std::size_t>(first_v) + count > mesh.vertices.size()) {
            return;
        }
        std::vector<Vec3> pos;
        pos.reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            const auto& v = mesh.vertices[first_v + i];
            pos.push_back({v.pos[0], v.pos[1], v.pos[2]});
        }
        rt_tracked_world_slices_[first_v] = std::move(pos);
    };
    for (const auto& sm : mesh.submodels) {
        snapshot_world_slice(sm.first_vertex, sm.vertex_count);
    }
    for (const auto& st : animated_studios_) {
        const u32 cnt = !st.model->vertices.empty()
            ? static_cast<u32>(st.model->vertices.size())
            : static_cast<u32>(st.fallback_local_verts.size());
        snapshot_world_slice(st.vertex_offset, cnt);
    }

    rhi::RtWorldSceneUpload upload{};
    upload.static_world_indices = rt_static_world_indices_;
    upload.static_world_batches = rt_static_world_batches_;
    upload.static_triangle_surfaces = rt_static_triangle_surfaces_;
    upload.dynamic_submodel_indices = rt_dynamic_submodel_indices_;
    upload.dynamic_submodels = rt_dynamic_submodels_;
    upload.materials = rt_materials_;
    upload.static_lights = rt_static_lights_;
    upload.sky_ambient_linear = rt_sky_ambient_linear_;
    upload.sun_direction_yup = rt_sun_direction_yup_;
    upload.sun_color_linear = rt_sun_color_linear_;
    upload.has_sun_light = rt_has_sun_light_;
    device_->upload_rt_world_scene(upload);

    core::log_info(
        "RT/Scene",
        "Prepared RT scene: static=" + std::to_string(rt_static_world_indices_.size() / 3u) +
        " tris (" + std::to_string(rt_static_world_batches_.size()) + " batches), dynamic_submodels=" +
        std::to_string(rt_dynamic_submodels_.size()) + " (" +
        std::to_string(rt_dynamic_submodel_indices_.size() / 3u) + " tris), materials=" +
        std::to_string(rt_materials_.size()) + ", lights=" + std::to_string(rt_static_lights_.size()) +
        (rt_has_sun_light_ ? " [SUN]" : "")
    );
}

void Engine::upload_world_vertex_slice_tracked(
    u32 first_vertex,
    std::span<const rhi::WorldVertexData> vertices
) {
    if (!device_ || vertices.empty()) {
        return;
    }

    const u32 vcnt = static_cast<u32>(vertices.size());
    auto& tracked = rt_tracked_world_slices_[first_vertex];

    // Record start-of-frame previous positions once per frame per slice (if updated multiple times in 1 frame,
    // keep the original start-of-frame prev positions so motion vectors span the full frame delta cleanly).
    if (rt_dirty_world_slice_index_.find(first_vertex) == rt_dirty_world_slice_index_.end()) {
        const u32 prev_ofs = static_cast<u32>(rt_dirty_world_prev_pos_.size());
        rt_dirty_world_prev_pos_.reserve(rt_dirty_world_prev_pos_.size() + vcnt);
        if (tracked.size() == vcnt) {
            rt_dirty_world_prev_pos_.insert(rt_dirty_world_prev_pos_.end(), tracked.begin(), tracked.end());
        } else {
            for (const auto& v : vertices) {
                rt_dirty_world_prev_pos_.push_back({v.pos[0], v.pos[1], v.pos[2]});
            }
        }
        rt_dirty_world_slice_index_[first_vertex] = rt_dirty_world_slices_.size();
        rt_dirty_world_slices_.push_back(rhi::RtVertexMotionSlice{first_vertex, vcnt, prev_ofs});
    }

    tracked.resize(vcnt);
    for (u32 i = 0u; i < vcnt; ++i) {
        tracked[i] = {vertices[i].pos[0], vertices[i].pos[1], vertices[i].pos[2]};
    }

    device_->update_world_vertex_slice(first_vertex, vertices);
}

void Engine::resolve_dynamic_entity_prev_positions(u64 entity_key, u32 first_vertex, u32 end_vertex) {
    if (end_vertex <= first_vertex || end_vertex > scratch_remote_verts_.size()) {
        return;
    }
    const u32 count = end_vertex - first_vertex;
    if (scratch_remote_prev_pos_.size() < end_vertex) {
        scratch_remote_prev_pos_.resize(end_vertex);
    }

    std::vector<Vec3> cur_pos;
    cur_pos.reserve(count);
    Vec3 cur_centroid{0.0f, 0.0f, 0.0f};
    for (u32 i = first_vertex; i < end_vertex; ++i) {
        const auto& v = scratch_remote_verts_[i];
        const Vec3 p{v.pos[0], v.pos[1], v.pos[2]};
        cur_pos.push_back(p);
        cur_centroid.x += p.x;
        cur_centroid.y += p.y;
        cur_centroid.z += p.z;
    }
    const f32 inv_n = 1.0f / static_cast<f32>(count);
    cur_centroid.x *= inv_n;
    cur_centroid.y *= inv_n;
    cur_centroid.z *= inv_n;

    bool reused_prev = false;
    if (const auto it = rt_prev_dyn_entity_verts_.find(entity_key);
        it != rt_prev_dyn_entity_verts_.end() && it->second.size() == count) {
        Vec3 prev_centroid{0.0f, 0.0f, 0.0f};
        for (const Vec3& p : it->second) {
            prev_centroid.x += p.x;
            prev_centroid.y += p.y;
            prev_centroid.z += p.z;
        }
        prev_centroid.x *= inv_n;
        prev_centroid.y *= inv_n;
        prev_centroid.z *= inv_n;
        const f32 dx = cur_centroid.x - prev_centroid.x;
        const f32 dy = cur_centroid.y - prev_centroid.y;
        const f32 dz = cur_centroid.z - prev_centroid.z;
        // Reject teleport spikes (> 128 GoldSrc units in a single frame) to prevent temporal ghosting
        if (dx * dx + dy * dy + dz * dz <= 128.0f * 128.0f) {
            for (u32 i = 0u; i < count; ++i) {
                scratch_remote_prev_pos_[first_vertex + i] = it->second[i];
            }
            reused_prev = true;
        }
    }

    if (!reused_prev) {
        for (u32 i = 0u; i < count; ++i) {
            scratch_remote_prev_pos_[first_vertex + i] = cur_pos[i];
        }
    }

    rt_cur_dyn_entity_verts_[entity_key] = std::move(cur_pos);
}

void Engine::submit_rt_frame_motion(const rhi::FrameInput& effective) {
    if (!device_) {
        return;
    }

    // 1. Detect single-frame camera discontinuity (> 128u translation or > 45 deg rotation -> mandatory temporal reset)
    bool cam_discontinuity = false;
    if (rt_has_prev_camera_) {
        const f32 dx = effective.camera_position.x - rt_prev_cam_pos_yup_.x;
        const f32 dy = effective.camera_position.y - rt_prev_cam_pos_yup_.y;
        const f32 dz = effective.camera_position.z - rt_prev_cam_pos_yup_.z;
        const f32 dist_sq = dx * dx + dy * dy + dz * dz;
        const f32 dyaw = wrap_angle_delta_rad(effective.camera_yaw, rt_prev_cam_yaw_);
        const f32 dpitch = std::abs(effective.camera_pitch - rt_prev_cam_pitch_);
        constexpr f32 kMaxAngleRad = 45.0f * math::kPi / 180.0f;
        if (dist_sq > 128.0f * 128.0f || dyaw > kMaxAngleRad || dpitch > kMaxAngleRad) {
            cam_discontinuity = true;
            device_->request_temporal_reset();
        }
    }
    rt_prev_cam_pos_yup_ = effective.camera_position;
    rt_prev_cam_yaw_ = effective.camera_yaw;
    rt_prev_cam_pitch_ = effective.camera_pitch;
    rt_has_prev_camera_ = true;

    // 2. Build live modulated frame light list (static BSP lights * lightstyles + dynamic dlights + flashlight + muzzle)
    rt_frame_lights_.clear();
    rt_frame_lights_.reserve(std::min<std::size_t>(rt_static_lights_.size() + 12u, rhi::kRtMaxFrameLights));

    for (const auto& sl : rt_static_lights_) {
        if (rt_frame_lights_.size() >= rhi::kRtMaxFrameLights) {
            break;
        }
        f32 style_scale = 1.0f;
        if (sl.lightstyle_index < active_lightstyles_64_.size()) {
            style_scale = lightstyles_initialized_ ? active_lightstyles_64_[sl.lightstyle_index] : 1.0f;
        }
        const f32 eff_intensity = sl.intensity * style_scale;
        if (eff_intensity <= 0.001f) {
            continue;
        }
        rhi::RtLightData out = sl;
        out.intensity = eff_intensity;
        rt_frame_lights_.push_back(out);
    }

    // Dynamic point lights (explosions, projectiles, muzzle flash, elights, Gauss/Egon beams).
    // When the HEV flashlight is active, populate_frame_lighting_and_fx() places the classic raster
    // wall-hit proxy dlight at slot 0; skip that proxy here and emit a true shadowed FlashlightSpot instead!
    const u32 dyn_cnt = std::min<u32>(effective.dynamic_light_count, rhi::kMaxDynamicPointLights);
    const u32 dyn_start = (effective.flashlight_on && has_world_ && dyn_cnt > 0u) ? 1u : 0u;
    for (u32 i = dyn_start; i < dyn_cnt && rt_frame_lights_.size() < rhi::kRtMaxFrameLights; ++i) {
        const auto& dl = effective.dynamic_lights[i];
        if (dl.radius <= 1.0f) {
            continue;
        }
        rhi::RtLightData rl{};
        rl.position_yup[0] = dl.position_yup.x;
        rl.position_yup[1] = dl.position_yup.y;
        rl.position_yup[2] = dl.position_yup.z;
        rl.radius = 6.0f;
        rl.range = dl.radius;
        rl.color_linear[0] = dl.color.x * dl.color.x;
        rl.color_linear[1] = dl.color.y * dl.color.y;
        rl.color_linear[2] = dl.color.z * dl.color.z;
        rl.intensity = 2.5f;
        rl.light_type = static_cast<u32>(rhi::RtLightType::DynamicPoint);
        rl.lightstyle_index = rhi::kRtLightStyleDynamic;
        rt_frame_lights_.push_back(rl);
    }

    // HEV Flashlight true volumetric/shadowed spotlight from camera eye
    if (effective.flashlight_on && rt_frame_lights_.size() < rhi::kRtMaxFrameLights) {
        const Vec3 fwd = camera_forward_yup(effective.camera_yaw, effective.camera_pitch);
        const f32 bat_scale = std::clamp(flashlight_battery_ / 25.0f, 0.35f, 1.0f);
        rhi::RtLightData fl{};
        fl.position_yup[0] = effective.camera_position.x + fwd.x * 6.0f;
        fl.position_yup[1] = effective.camera_position.y + fwd.y * 6.0f - 2.0f;
        fl.position_yup[2] = effective.camera_position.z + fwd.z * 6.0f;
        fl.radius = 3.0f;
        fl.direction_yup[0] = fwd.x;
        fl.direction_yup[1] = fwd.y;
        fl.direction_yup[2] = fwd.z;
        fl.range = 768.0f;
        fl.color_linear[0] = 1.0f;
        fl.color_linear[1] = 0.96f;
        fl.color_linear[2] = 0.88f;
        fl.intensity = 6.0f * bat_scale;
        constexpr f32 kDeg2Rad = math::kPi / 180.0f;
        fl.cos_inner_cone = std::cos(14.0f * kDeg2Rad);
        fl.cos_outer_cone = std::cos(24.0f * kDeg2Rad);
        fl.light_type = static_cast<u32>(rhi::RtLightType::FlashlightSpot);
        fl.lightstyle_index = rhi::kRtLightStyleDynamic;
        rt_frame_lights_.push_back(fl);
    }

    // 3. Submit motion slices, dynamic skinned prev-positions, reactive summary & viewmodel isolation contract
    rhi::RtFrameMotionData motion{};
    motion.world_motion_slices = rt_dirty_world_slices_;
    motion.prev_world_slice_positions = rt_dirty_world_prev_pos_;
    motion.prev_dynamic_entity_positions = rt_frame_dyn_prev_pos_;
    motion.frame_lights = rt_frame_lights_;
    motion.viewmodel_isolation.active_this_frame = effective.draw_viewmodel;
    motion.viewmodel_isolation.isolate_from_world_tlas = true;
    motion.viewmodel_isolation.isolate_depth_buffer = true;
    motion.viewmodel_isolation.zero_world_motion_vectors = true;
    motion.viewmodel_isolation.reactive_mask_value = 1.0f;
    motion.fx_reactive.active_dynamic_sprite_verts = static_cast<u32>(scratch_spark_verts_.size());
    motion.fx_reactive.active_decal_verts = static_cast<u32>(scratch_decal_verts_.size());
    motion.fx_reactive.active_translucent_world_batches = rt_translucent_world_batch_count_;
    motion.camera_discontinuity_reset = cam_discontinuity;

    device_->update_rt_frame_motion(motion);

    // Clear dirty world slice staging for next frame
    rt_dirty_world_slice_index_.clear();
    rt_dirty_world_slices_.clear();
    rt_dirty_world_prev_pos_.clear();
}

} // namespace gsr::runtime

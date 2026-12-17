#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

Result<LoadedWorldInfo> Engine::load_bundled_testchamber() {
    const auto bsp_bytes = formats::generate_testchamber_bsp30();
    return load_bsp_memory(bsp_bytes, {}, "gsr_testchamber.bsp");
}

u32 Engine::set_game_folder(const std::filesystem::path& folder_path) {
    std::error_code ec;
    std::filesystem::path resolved = folder_path;
    if (std::filesystem::is_directory(folder_path / "valve", ec) && !ec &&
        !std::filesystem::is_directory(folder_path / "maps", ec)) {
        resolved = folder_path / "valve";
    }
    if (!std::filesystem::is_directory(resolved, ec) || ec) {
        return 0;
    }

    // v0.10.2.1 (#32/#34): Always clear bots, SquadBlackboard, death memory, coalition, scores & kill log on mod switch!
    cs_match_.clear();
    cs_round_.reset();
    console_.set_cvar("bot_quota", "0");
    local_cs_kills_ = 0;
    local_cs_deaths_ = 0;
    local_kill_streak_ = 0;
    clear_kill_feed();
    projectiles_.clear();
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    weapons_.clear_active_satchels();
    audio_.stop_all();
    audio_.clear_external_clips();
    sentences_loaded_ = false;
    sentences_map_.clear();
    world_mdl_cache_.clear();
    {
        std::scoped_lock lock(asset_mutex_);
        remote_player_mdl_dirty_ = true;
    }

    game_folder_path_ = resolved;
    base_path_ = resolved.has_parent_path() ? resolved.parent_path() : resolved;
    game_dir_ = resolved.filename().string();

    mod_manifest_ = formats::detect_mod_manifest(resolved);
    const bool is_hl_ffa = (mod_manifest_.kind != formats::ModKind::CounterStrike) &&
                           !is_hl1_campaign_map(world_info_.map_name);
    cs_match_.set_deathmatch_mode(is_hl_ffa);
    cs_match_.set_bounty_coalition_enabled(mod_manifest_.kind == formats::ModKind::HalfLife && is_hl_ffa);

    vfs_.clear_mounts();
    const std::string fallback_dir = mod_manifest_.fallback_dir.empty() ? "valve" : mod_manifest_.fallback_dir;
    auto mounted_chain = vfs_.mount_goldsrc_search_chain(base_path_, game_dir_, fallback_dir);
    if (mounted_chain.empty()) {
        vfs_.mount_directory(resolved, 100);
        vfs_.set_write_directory(resolved);
        mounted_chain.push_back(resolved);
    }
    active_asset_dirs_ = mounted_chain;
    if (!mod_manifest_.fallback_root.empty() &&
        std::filesystem::is_directory(mod_manifest_.fallback_root, ec) && !ec &&
        std::find(active_asset_dirs_.begin(), active_asset_dirs_.end(), mod_manifest_.fallback_root) == active_asset_dirs_.end()) {
        vfs_.mount_directory(mod_manifest_.fallback_root, 60);
        active_asset_dirs_.push_back(mod_manifest_.fallback_root);
    }
    if (resolved.has_parent_path()) {
        active_asset_dirs_.push_back(resolved.parent_path());
    }

    discovered_maps_.clear();
    const auto vfs_maps = vfs_.list_files("maps", ".bsp", false);
    for (const auto& vmap : vfs_maps) {
        if (auto host_p = vfs_.resolve_host_path(vmap); host_p) {
            // Restrict the primary mod map browser to the active mod search family (or all if valve)
            if (formats::to_lower_ascii(game_dir_) == "valve") {
                discovered_maps_.push_back(*host_p);
            } else {
                const std::string parent_mod = formats::to_lower_ascii(host_p->parent_path().parent_path().filename().string());
                const std::string g_low = formats::to_lower_ascii(game_dir_);
                if (parent_mod == g_low || parent_mod.starts_with(g_low + "_")) {
                    discovered_maps_.push_back(*host_p);
                }
            }
        } else if (formats::to_lower_ascii(game_dir_) == "valve") {
            // Map lives inside pak0.pak (e.g. retail unextracted Half-Life install)
            discovered_maps_.push_back(resolved / vmap);
        }
    }
    std::sort(discovered_maps_.begin(), discovered_maps_.end(), [](const auto& a, const auto& b) {
        return formats::to_lower_ascii(a.filename().string()) < formats::to_lower_ascii(b.filename().string());
    });

    refresh_mod_from_assets();

    core::log_info("Engine", "Mounted game folder: " + resolved.string() +
                                 " [Mod=" + mod_manifest_.game_title +
                                 ", maps=" + std::to_string(discovered_maps_.size()) +
                                 ", mod_weapons=" + std::to_string(mod_arsenal_.catalog().size()) + "]");
    return static_cast<u32>(discovered_maps_.size());
}

Result<LoadedWorldInfo> Engine::start_new_game() {
    auto find_map = [&](std::string_view stem) -> std::optional<std::filesystem::path> {
        const std::string target = formats::to_lower_ascii(stem) + ".bsp";
        for (const auto& p : discovered_maps_) {
            if (formats::to_lower_ascii(p.filename().string()) == target) {
                return p;
            }
        }
        return std::nullopt;
    };

    if (auto c0 = find_map("c0a0")) return load_bsp_file(*c0);
    if (auto c1 = find_map("c1a0")) return load_bsp_file(*c1);
    if (!discovered_maps_.empty()) return load_bsp_file(discovered_maps_.front());
    return Error{"No Half-Life maps found — select your /valve/ game folder first"};
}

Result<LoadedWorldInfo> Engine::start_hazard_course() {
    for (const auto& p : discovered_maps_) {
        if (formats::to_lower_ascii(p.filename().string()) == "t0a0.bsp") {
            return load_bsp_file(p);
        }
    }
    return Error{"Hazard Course (t0a0.bsp) not found in /valve/maps/"};
}


Result<LoadedWorldInfo> Engine::load_bsp_file(const std::filesystem::path& bsp_path) {
    auto bytes_res = read_host_file(bsp_path);
    if (!bytes_res) {
        // Fallback: check case-insensitive VFS / pak0.pak for "maps/<filename>"
        const std::string vkey = "maps/" + formats::to_lower_ascii(bsp_path.filename().string());
        auto vres = vfs_.read_file(vkey);
        if (!vres) {
            return bytes_res.error();
        }
        return load_bsp_memory(vres.value(), active_asset_dirs_, bsp_path.filename().string());
    }

    std::vector<std::filesystem::path> wad_dirs;
    const auto parent = bsp_path.parent_path();
    if (!parent.empty()) {
        wad_dirs.push_back(parent);
        if (parent.has_parent_path()) {
            wad_dirs.push_back(parent.parent_path());
        }
    }
    wad_dirs.push_back(base_path_ / game_dir_);
    wad_dirs.push_back(base_path_ / "valve");
    wad_dirs.push_back(base_path_);

    core::log_info("Engine", "Loading GoldSrc BSP map: " + bsp_path.string());
    return load_bsp_memory(bytes_res.value(), wad_dirs, bsp_path.filename().string());
}

bool Engine::load_and_upload_skybox(
    const std::string& skyname,
    const std::vector<std::filesystem::path>& dirs
) {
    // Match cube face layout: 0:+X=rt, 1:-X=lf, 2:+Y=up, 3:-Y=dn, 4:-Z=ft, 5:+Z=bk
    static constexpr std::array<const char*, 6> kSuffixes = {"rt", "lf", "up", "dn", "ft", "bk"};
    const std::string base = skyname.empty() ? "desert" : formats::to_lower_ascii(skyname);

    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        mem_assets = registered_assets_;
    }

    std::array<formats::TgaImage, 6> faces{};
    bool loaded_all = true;
    for (std::size_t i = 0; i < 6; ++i) {
        const std::string rel = "gfx/env/" + base + kSuffixes[i] + ".tga";
        auto raw = load_asset_bytes(rel, dirs, mem_assets, &vfs_);
        if (!raw) {
            loaded_all = false;
            break;
        }
        auto img = formats::decode_tga(raw.value());
        if (!img) {
            loaded_all = false;
            break;
        }
        faces[i] = std::move(img).value();
    }

    if (!loaded_all) {
        faces = generate_procedural_desert_skybox();
    } else {
        core::log_info("Skybox", "Loaded 6-sided GoldSrc TGA skybox: gfx/env/" + base + "*.tga");
    }

    std::array<rhi::WorldTextureData, 6> upload_faces{};
    for (std::size_t i = 0; i < 6; ++i) {
        upload_faces[i] = rhi::WorldTextureData{faces[i].width, faces[i].height, faces[i].rgba8};
    }
    (void)device_->upload_skybox(upload_faces);
    return loaded_all;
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

    std::vector<formats::DecodedTexture> sprite_textures;
    std::vector<rhi::SpriteVertexData> sprite_base_verts;
    std::vector<rhi::SpriteBatchData> sprite_batches;
    std::vector<i32> placement_to_quad(placements.size(), -1);
    std::vector<u8> quad_active;
    std::unordered_map<std::string, u32> tex_map;

    auto emit_quad = [&](Vec3 center, f32 half_w, f32 half_h, Vec3 col, f32 alpha) {
        const f32 c[4] = {col.x, col.y, col.z, alpha};
        const rhi::SpriteVertexData v0{{center.x, center.y, center.z}, {-half_w, -half_h}, {0, 1}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData v1{{center.x, center.y, center.z}, { half_w, -half_h}, {1, 1}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData v2{{center.x, center.y, center.z}, { half_w,  half_h}, {1, 0}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData v3{{center.x, center.y, center.z}, {-half_w,  half_h}, {0, 0}, {c[0], c[1], c[2], c[3]}};
        sprite_base_verts.push_back(v0);
        sprite_base_verts.push_back(v1);
        sprite_base_verts.push_back(v2);
        sprite_base_verts.push_back(v0);
        sprite_base_verts.push_back(v2);
        sprite_base_verts.push_back(v3);
    };

    u32 count = 0;
    for (std::size_t pi = 0; pi < placements.size(); ++pi) {
        const auto& sp = placements[pi];
        const std::string key = normalize_rel_key(sp.sprite_path);
        u32 tex_idx = 0;
        if (const auto it = tex_map.find(key); it != tex_map.end()) {
            tex_idx = it->second;
        } else {
            auto raw = load_asset_bytes(key, dirs, mem_assets, &vfs_);
            if (!raw) continue;
            auto parsed = formats::parse_spr2(raw.value());
            if (!parsed || parsed.value().frames.empty()) continue;
            const auto& f0 = parsed.value().frames[0];
            formats::DecodedTexture dt{};
            dt.name = key;
            dt.width = f0.width;
            dt.height = f0.height;
            dt.rgba8 = f0.rgba8;
            tex_idx = static_cast<u32>(sprite_textures.size());
            sprite_textures.push_back(std::move(dt));
            tex_map.emplace(key, tex_idx);
        }

        const auto& dt = sprite_textures[tex_idx];
        const f32 hw = static_cast<f32>(dt.width) * 0.5f * sp.scale;
        const f32 hh = static_cast<f32>(dt.height) * 0.5f * sp.scale;
        const u32 first_v = static_cast<u32>(sprite_base_verts.size());
        const Vec3 tint = (sp.color_rgb.x <= 0.0f && sp.color_rgb.y <= 0.0f && sp.color_rgb.z <= 0.0f)
                              ? Vec3{1.0f, 1.0f, 1.0f}
                              : sp.color_rgb;
        const f32 alpha = std::isfinite(sp.alpha) ? std::clamp(sp.alpha, 0.0f, 1.0f) : 1.0f;
        const i32 quad_idx = static_cast<i32>(quad_active.size());
        emit_quad(sp.origin_yup, hw, hh, tint, alpha);
        placement_to_quad[pi] = quad_idx;
        quad_active.push_back(sp.start_on ? u8{1} : u8{0});
        sprite_batches.push_back(rhi::SpriteBatchData{tex_idx, first_v, 6u, sp.additive});
        ++count;
    }

    // Add warm overhead Black Mesa ceiling beacon halo sprites inside our bundled testchamber
    if (is_testchamber && count == 0) {
        sprite_textures.push_back(generate_glow_sprite_texture());
        const u32 first_v = static_cast<u32>(sprite_base_verts.size());
        emit_quad({0.0f, 128.0f, 0.0f}, 42.0f, 42.0f, {1.0f, 0.72f, 0.28f}, 0.85f);
        quad_active.push_back(1u);
        emit_quad({350.0f, 165.0f, -150.0f}, 36.0f, 36.0f, {0.45f, 0.85f, 1.0f}, 0.80f);
        quad_active.push_back(1u);
        sprite_batches.push_back(rhi::SpriteBatchData{0u, first_v, 12u, true});
        count = 2;
    }

    world_sprite_textures_ = std::move(sprite_textures);
    world_sprite_base_verts_ = std::move(sprite_base_verts);
    world_sprite_batches_ = std::move(sprite_batches);
    world_sprite_placement_to_quad_ = std::move(placement_to_quad);
    world_sprite_quad_active_ = std::move(quad_active);

    std::vector<rhi::SpriteVertexData> live_verts = world_sprite_base_verts_;
    for (std::size_t q = 0; q < world_sprite_quad_active_.size(); ++q) {
        if (world_sprite_quad_active_[q] == 0u && (q * 6u + 6u) <= live_verts.size()) {
            for (std::size_t k = 0; k < 6u; ++k) {
                live_verts[q * 6u + k].corner[0] = 0.0f;
                live_verts[q * 6u + k].corner[1] = 0.0f;
                live_verts[q * 6u + k].color[3] = 0.0f;
            }
        }
    }

    rhi::SpriteUploadData up{};
    up.vertices = live_verts;
    up.batches = world_sprite_batches_;
    up.textures.reserve(world_sprite_textures_.size());
    for (const auto& t : world_sprite_textures_) {
        up.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
    }
    (void)device_->upload_sprites(up);
    return count;
}

Result<LoadedWorldInfo> Engine::load_bsp_memory(
    std::span<const u8> bsp_bytes,
    const std::vector<std::filesystem::path>& wad_search_dirs,
    std::string map_label
) {
    if (!initialized_ || !device_) {
        return Error{"Engine must be initialized before loading a BSP map"};
    }

    std::unordered_map<std::string, formats::DecodedTexture> external_textures;
    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        external_textures = registered_wad_textures_;
        mem_assets = registered_assets_;
    }
    scan_wads_in_vfs(vfs_, external_textures);
    for (const auto& dir : wad_search_dirs) {
        scan_wads_in_directory(dir, external_textures);
    }

    auto world_res = formats::build_bsp30_world(bsp_bytes, external_textures);
    if (!world_res) {
        return world_res.error();
    }
    formats::BspWorldMesh mesh = std::move(world_res).value();

    physics::BspCollisionWorld next_collision;
    auto col_res = next_collision.load_from_bsp30(bsp_bytes);
    const bool has_collision = col_res && col_res.value();

    // Load animated MDL v10 studio props (with sibling *T.mdl skin fallback!)
    std::vector<AnimatedStudioInstance> next_studios;
    std::unordered_map<std::string, formats::Mdl10Model> mdl_cache;
    std::unordered_map<std::string, u32> mdl_tex_base;
    auto get_mdl_tex_base = [&](const std::string& key, const formats::Mdl10Model& mdl) -> u32 {
        if (const auto tit = mdl_tex_base.find(key); tit != mdl_tex_base.end()) {
            return tit->second;
        }
        const u32 base = static_cast<u32>(mesh.textures.size());
        for (const auto& t : mdl.textures) {
            mesh.textures.push_back(t);
        }
        mdl_tex_base.emplace(key, base);
        return base;
    };
    for (const auto& prop : mesh.studio_props) {
        const std::string key = normalize_rel_key(prop.model_path);
        auto it = mdl_cache.find(key);
        if (it == mdl_cache.end()) {
            auto mdl_bytes = load_asset_bytes(key, wad_search_dirs, mem_assets, &vfs_);
            if (!mdl_bytes) continue;

            // Check for sibling *T.mdl external texture model (e.g. scientist.mdl -> scientistt.mdl)
            std::vector<u8> tex_mdl_bytes;
            if (key.size() > 4) {
                const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
                if (auto tb = load_asset_bytes(t_key, wad_search_dirs, mem_assets, &vfs_); tb) {
                    tex_mdl_bytes = std::move(*tb);
                }
            }

            auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
            if (!parsed || parsed.value().indices.empty()) continue;
            it = mdl_cache.emplace(key, std::move(parsed).value()).first;
        }

        const auto& mdl = it->second;
        const u32 tex_base = get_mdl_tex_base(key, mdl);

        AnimatedStudioInstance inst{};
        inst.model = mdl;
        inst.origin_yup = prop.origin_yup;
        inst.yaw_radians = prop.yaw_radians;
        inst.vertex_offset = static_cast<u32>(mesh.vertices.size());

        const f32 cy = std::cos(prop.yaw_radians);
        const f32 sy = std::sin(prop.yaw_radians);
        for (const auto& v : mdl.vertices) {
            const f32 rx = v.pos[0] * cy + v.pos[2] * sy + prop.origin_yup.x;
            const f32 ry = v.pos[1] + prop.origin_yup.y;
            const f32 rz = -v.pos[0] * sy + v.pos[2] * cy + prop.origin_yup.z;
            const f32 nx = v.normal[0] * cy + v.normal[2] * sy;
            const f32 ny = v.normal[1];
            const f32 nz = -v.normal[0] * sy + v.normal[2] * cy;

            mesh.vertices.push_back(formats::BspRenderVertex{
                {rx, ry, rz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f
            });
        }

        for (const auto& batch : mdl.batches) {
            const u32 world_first = static_cast<u32>(mesh.indices.size());
            const u32 inst_first = static_cast<u32>(inst.indices.size());
            for (u32 k = 0; k < batch.index_count; ++k) {
                const u32 idx_val = inst.vertex_offset + mdl.indices[batch.first_index + k];
                mesh.indices.push_back(idx_val);
                inst.indices.push_back(idx_val);
            }
            const bool masked = (batch.texture_index < mdl.textures.size()) &&
                                mdl.textures[batch.texture_index].alpha_masked;
            mesh.batches.push_back(formats::BspDrawBatch{tex_base + batch.texture_index, world_first, batch.index_count, masked, false});
            inst.batches.push_back(rhi::WorldBatchData{tex_base + batch.texture_index, inst_first, batch.index_count, false, 0u, 1.0f, prop.origin_yup, masked});
        }

        next_studios.push_back(std::move(inst));
    }

    // 3D World Pickups (w_*.mdl via static-prop path, or 4x4 colored box fallback when /valve/ is absent)
    struct PendingPickupBinding {
        Vec3 origin_goldsrc{};
        u32 first_vertex = 0;
        u32 vertex_count = 0;
    };
    std::vector<PendingPickupBinding> pickup_bindings;
    std::vector<StaticPropRenderEntry> next_pickup_props;
    std::array<u32, 4> fallback_box_tex = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}; // 0=health,1=battery,2=weapon,3=ammo

    auto get_fallback_pickup_tex = [&](int cat) -> u32 {
        if (fallback_box_tex[static_cast<std::size_t>(cat)] != UINT32_MAX) {
            return fallback_box_tex[static_cast<std::size_t>(cat)];
        }
        static constexpr std::array<std::array<u8, 4>, 4> kColors = {{
            {{52, 204, 78, 255}},   // 0: health (green)
            {{235, 178, 42, 255}},  // 1: battery (amber)
            {{152, 160, 172, 255}}, // 2: weapons (gray)
            {{156, 106, 60, 255}}   // 3: ammo (brown)
        }};
        formats::DecodedTexture tex{};
        tex.name = "pickup_fallback_" + std::to_string(cat);
        tex.width = 4;
        tex.height = 4;
        tex.rgba8.resize(4u * 4u * 4u);
        const auto& c = kColors[static_cast<std::size_t>(cat)];
        for (std::size_t px = 0; px < 16u; ++px) {
            tex.rgba8[px * 4 + 0] = c[0];
            tex.rgba8[px * 4 + 1] = c[1];
            tex.rgba8[px * 4 + 2] = c[2];
            tex.rgba8[px * 4 + 3] = c[3];
        }
        const u32 idx = static_cast<u32>(mesh.textures.size());
        mesh.textures.push_back(std::move(tex));
        fallback_box_tex[static_cast<std::size_t>(cat)] = idx;
        return idx;
    };

    auto append_fallback_pickup_box = [&](Vec3 org_yup, u32 tex_idx, StaticPropRenderEntry& entry) {
        const f32 hx = 8.0f, hy = 6.0f, hz = 8.0f;
        const f32 cx = org_yup.x, cy = org_yup.y + hy + 2.0f, cz = org_yup.z;
        const u32 base_v = static_cast<u32>(mesh.vertices.size());
        struct FaceDef { f32 n[3]; f32 v[4][3]; };
        static constexpr FaceDef kFaces[6] = {
            {{ 0, 1, 0}, {{-1, 1,-1}, { 1, 1,-1}, { 1, 1, 1}, {-1, 1, 1}}},
            {{ 0,-1, 0}, {{-1,-1, 1}, { 1,-1, 1}, { 1,-1,-1}, {-1,-1,-1}}},
            {{ 1, 0, 0}, {{ 1,-1,-1}, { 1,-1, 1}, { 1, 1, 1}, { 1, 1,-1}}},
            {{-1, 0, 0}, {{-1,-1, 1}, {-1,-1,-1}, {-1, 1,-1}, {-1, 1, 1}}},
            {{ 0, 0, 1}, {{-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1}}},
            {{ 0, 0,-1}, {{ 1,-1,-1}, {-1,-1,-1}, {-1, 1,-1}, { 1, 1,-1}}}
        };
        static constexpr f32 kUvs[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
        const u32 world_first = static_cast<u32>(mesh.indices.size());
        const u32 entry_first = static_cast<u32>(entry.indices.size());
        for (int f = 0; f < 6; ++f) {
            const u32 fv = base_v + static_cast<u32>(f * 4);
            for (int k = 0; k < 4; ++k) {
                mesh.vertices.push_back(formats::BspRenderVertex{
                    {cx + kFaces[f].v[k][0] * hx, cy + kFaces[f].v[k][1] * hy, cz + kFaces[f].v[k][2] * hz},
                    {kFaces[f].n[0], kFaces[f].n[1], kFaces[f].n[2]},
                    {kUvs[k][0], kUvs[k][1]},
                    {0.0f, 0.0f},
                    5.0f
                });
            }
            const u32 tris[6] = {fv, fv + 1, fv + 2, fv, fv + 2, fv + 3};
            for (u32 idx : tris) {
                mesh.indices.push_back(idx);
                entry.indices.push_back(idx);
            }
        }
        mesh.batches.push_back(formats::BspDrawBatch{tex_idx, world_first, 36u, false, false, 0u, 1.0f, org_yup});
        entry.batches.push_back(rhi::WorldBatchData{tex_idx, entry_first, 36u, false, 0u, 1.0f, org_yup});
    };

    for (const auto& ent : mesh.entities) {
        const std::string& cls = ent.classname;
        const char* mdl_rel = nullptr;
        int fallback_cat = -1;
        if (cls == "item_healthkit") { mdl_rel = "models/w_medkit.mdl"; fallback_cat = 0; }
        else if (cls == "item_battery") { mdl_rel = "models/w_battery.mdl"; fallback_cat = 1; }
        else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") { mdl_rel = "models/w_9mmhandgun.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_357" || cls == "weapon_python") { mdl_rel = "models/w_357.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_shotgun") { mdl_rel = "models/w_shotgun.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_9mmar" || cls == "weapon_mp5") { mdl_rel = "models/w_9mmar.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_crowbar") { mdl_rel = "models/w_crowbar.mdl"; fallback_cat = 2; }
        else if (cls == "ammo_9mmclip" || cls == "ammo_glockclip") { mdl_rel = "models/w_9mmclip.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_9mmar" || cls == "ammo_mp5clip") { mdl_rel = "models/w_9mmarclip.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_357") { mdl_rel = "models/w_357ammobox.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_buckshot") { mdl_rel = "models/w_shotbox.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_9mmbox") { mdl_rel = "models/w_chainammo.mdl"; fallback_cat = 3; }
        else if (cls == "item_longjump") { mdl_rel = "models/w_longjump.mdl"; fallback_cat = 1; }
        else if (cls == "item_suit") { mdl_rel = "models/w_suit.mdl"; fallback_cat = 1; }
        else if (cls == "weapon_handgrenade") { mdl_rel = "models/w_grenade.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_crossbow") { mdl_rel = "models/w_crossbow.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_rpg") { mdl_rel = "models/w_rpg.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_gauss") { mdl_rel = "models/w_gauss.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_egon") { mdl_rel = "models/w_egon.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_satchel") { mdl_rel = "models/w_satchel.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_tripmine") { mdl_rel = "models/w_tripmine.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_snark") { mdl_rel = "models/w_sqknest.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_hornetgun") { mdl_rel = "models/w_hgun.mdl"; fallback_cat = 2; }
        else if (cls == "ammo_argrenades" || cls == "ammo_mp5grenades") { mdl_rel = "models/w_argrenade.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_crossbow") { mdl_rel = "models/w_crossbow_clip.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_rpgclip") { mdl_rel = "models/w_rpgammo.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_gaussclip" || cls == "ammo_egonclip") { mdl_rel = "models/w_gaussammo.mdl"; fallback_cat = 3; }
        if (mdl_rel == nullptr) continue;

        const auto org_it = ent.kv.find("origin");
        if (org_it == ent.kv.end()) continue;
        Vec3 org_g{};
        {
            std::istringstream iss(org_it->second);
            if (!(iss >> org_g.x >> org_g.y >> org_g.z)) continue;
        }
        if (has_collision && cls != "item_suit") {
            const Vec3 start_g{org_g.x, org_g.y, org_g.z + 4.0f};
            const Vec3 end_g{org_g.x, org_g.y, org_g.z - 256.0f};
            const auto tr = next_collision.trace_hull(start_g, end_g, 0u);
            if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
                org_g.z = tr.end_pos.z + 1.0f;
            }
        }
        const Vec3 org_yup = physics::BspCollisionWorld::goldsrc_to_yup(org_g);
        f32 yaw_rad = 0.0f;
        if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
            try { yaw_rad = std::stof(ang_it->second) * math::kPi / 180.0f; } catch (...) {}
        }

        const u32 first_v = static_cast<u32>(mesh.vertices.size());
        StaticPropRenderEntry prop_entry{};

        const std::string key = normalize_rel_key(mdl_rel);
        auto mit = mdl_cache.find(key);
        if (mit == mdl_cache.end()) {
            if (auto mdl_bytes = load_asset_bytes(key, wad_search_dirs, mem_assets, &vfs_); mdl_bytes) {
                std::vector<u8> tex_mdl_bytes;
                if (key.size() > 4) {
                    const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
                    if (auto tb = load_asset_bytes(t_key, wad_search_dirs, mem_assets, &vfs_); tb) {
                        tex_mdl_bytes = std::move(*tb);
                    }
                }
                if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
                    parsed && !parsed.value().indices.empty()) {
                    mit = mdl_cache.emplace(key, std::move(parsed).value()).first;
                }
            }
        }

        if (mit != mdl_cache.end()) {
            const auto& mdl = mit->second;
            const u32 tex_base = get_mdl_tex_base(key, mdl);
            f32 mdl_min_y = 0.0f;
            if (!mdl.vertices.empty()) {
                mdl_min_y = mdl.vertices[0].pos[1];
                for (const auto& v : mdl.vertices) {
                    if (v.pos[1] < mdl_min_y) mdl_min_y = v.pos[1];
                }
            }
            const f32 base_y = (mdl_min_y < 0.0f) ? (org_yup.y - mdl_min_y) : org_yup.y;
            const f32 cy = std::cos(yaw_rad);
            const f32 sy = std::sin(yaw_rad);
            for (const auto& v : mdl.vertices) {
                const f32 rx = v.pos[0] * cy + v.pos[2] * sy + org_yup.x;
                const f32 ry = v.pos[1] + base_y;
                const f32 rz = -v.pos[0] * sy + v.pos[2] * cy + org_yup.z;
                const f32 nx = v.normal[0] * cy + v.normal[2] * sy;
                const f32 ny = v.normal[1];
                const f32 nz = -v.normal[0] * sy + v.normal[2] * cy;
                mesh.vertices.push_back(formats::BspRenderVertex{
                    {rx, ry, rz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f
                });
            }
            for (const auto& batch : mdl.batches) {
                const u32 world_first = static_cast<u32>(mesh.indices.size());
                const u32 entry_first = static_cast<u32>(prop_entry.indices.size());
                for (u32 k = 0; k < batch.index_count; ++k) {
                    const u32 idx_val = first_v + mdl.indices[batch.first_index + k];
                    mesh.indices.push_back(idx_val);
                    prop_entry.indices.push_back(idx_val);
                }
                const bool masked = (batch.texture_index < mdl.textures.size()) &&
                                    mdl.textures[batch.texture_index].alpha_masked;
                mesh.batches.push_back(formats::BspDrawBatch{tex_base + batch.texture_index, world_first, batch.index_count, masked, false, 0u, 1.0f, org_yup});
                prop_entry.batches.push_back(rhi::WorldBatchData{tex_base + batch.texture_index, entry_first, batch.index_count, false, 0u, 1.0f, org_yup, masked});
            }
        } else {
            append_fallback_pickup_box(org_yup, get_fallback_pickup_tex(fallback_cat), prop_entry);
        }

        const u32 v_count = static_cast<u32>(mesh.vertices.size()) - first_v;
        if (v_count > 0u) {
            pickup_bindings.push_back({org_g, first_v, v_count});
            next_pickup_props.push_back(std::move(prop_entry));
        }
    }

    // Stage world simulation so NPCs (monster_*) can be bound to studio meshes without mutating active state on upload failure
    std::size_t dm_spawn_ent_count = 0u;
    for (const auto& ent : mesh.entities) {
        if (ent.classname == "info_player_deathmatch") ++dm_spawn_ent_count;
    }
    const bool is_dm_map = (mod_manifest_.kind == formats::ModKind::CounterStrike) ||
                           (!is_hl1_campaign_map(map_label) && dm_spawn_ent_count >= 2u);
    world::WorldSimulation next_world_sim;
    next_world_sim.load_from_world(mesh, is_dm_map, console_.get_bool("mp_allowmonsters", false));
    if (has_collision) {
        next_world_sim.ground_entities(next_collision);
    }

    // Append visible 3D NPC / Monster models (authentic /valve/models/*.mdl or procedural fallback)
    std::array<u32, 3> fallback_npc_tex_idx = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    auto get_fallback_npc_tex = [&](int cat) -> u32 {
        if (fallback_npc_tex_idx[cat] != UINT32_MAX) return fallback_npc_tex_idx[cat];
        formats::DecodedTexture dt{};
        dt.name = "gsr_npc_fallback_" + std::to_string(cat);
        dt.width = 4; dt.height = 4;
        dt.rgba8.resize(4u * 4u * 4u, 255u);
        u8 r = 196, g = 60, b = 52; // 0 = Hostile (crimson)
        if (cat == 1) { r = 225; g = 230; b = 235; }      // 1 = Scientist (white lab coat)
        else if (cat == 2) { r = 60; g = 104; b = 178; }  // 2 = Barney / GMan (blue suit)
        for (std::size_t px = 0; px < 16u; ++px) {
            dt.rgba8[px * 4u + 0] = r; dt.rgba8[px * 4u + 1] = g;
            dt.rgba8[px * 4u + 2] = b; dt.rgba8[px * 4u + 3] = 255u;
        }
        const u32 idx = static_cast<u32>(mesh.textures.size());
        mesh.textures.push_back(std::move(dt));
        fallback_npc_tex_idx[cat] = idx;
        return idx;
    };

    for (const auto& npc : next_world_sim.npcs()) {
        if (npc.model_path.empty()) continue;
        const std::string mdl_key = normalize_rel_key(npc.model_path);
        const Vec3 org_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc);

        AnimatedStudioInstance inst{};
        inst.origin_yup = org_yup;
        inst.yaw_radians = npc.yaw_radians;
        inst.npc_id = npc.id;
        inst.vertex_offset = static_cast<u32>(mesh.vertices.size());

        bool loaded_mdl = false;
        const std::string npc_cache_key = (npc.body > 0)
            ? (mdl_key + "#b" + std::to_string(npc.body))
            : mdl_key;
        auto npc_mit = mdl_cache.find(npc_cache_key);
        if (npc_mit == mdl_cache.end()) {
            if (auto mdl_bytes = load_asset_bytes(mdl_key, wad_search_dirs, mem_assets, &vfs_); mdl_bytes) {
                std::vector<u8> tex_mdl_bytes;
                std::vector<std::vector<u8>> seq_storage;
                std::vector<std::span<const u8>> seq_spans;
                if (mdl_key.size() > 4) {
                    const std::string stem = mdl_key.substr(0, mdl_key.size() - 4);
                    const std::string t_key = stem + "t.mdl";
                    if (auto tb = load_asset_bytes(t_key, wad_search_dirs, mem_assets, &vfs_); tb) {
                        tex_mdl_bytes = std::move(*tb);
                    }
                    for (int sg = 1; sg <= 8; ++sg) {
                        const std::string sg_key = stem + (sg < 10 ? "0" : "") + std::to_string(sg) + ".mdl";
                        if (auto sb = load_asset_bytes(sg_key, wad_search_dirs, mem_assets, &vfs_); sb) {
                            seq_storage.push_back(std::move(*sb));
                        } else {
                            break;
                        }
                    }
                    seq_spans.reserve(seq_storage.size());
                    for (const auto& buf : seq_storage) {
                        seq_spans.emplace_back(buf);
                    }
                }
                if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes, seq_spans, npc.body);
                    parsed && !parsed.value().vertices.empty() && !parsed.value().indices.empty()) {
                    npc_mit = mdl_cache.emplace(npc_cache_key, std::move(parsed).value()).first;
                }
            }
        }
        if (npc_mit != mdl_cache.end()) {
            inst.model = npc_mit->second;
            const u32 tex_base = get_mdl_tex_base(mdl_key, inst.model);
            const f32 cy = std::cos(inst.yaw_radians);
            const f32 sy = std::sin(inst.yaw_radians);
            for (const auto& v : inst.model.vertices) {
                formats::BspRenderVertex rv{};
                rv.pos[0] = v.pos[0] * cy + v.pos[2] * sy + org_yup.x;
                rv.pos[1] = v.pos[1] + org_yup.y;
                rv.pos[2] = -v.pos[0] * sy + v.pos[2] * cy + org_yup.z;
                rv.normal[0] = v.normal[0] * cy + v.normal[2] * sy;
                rv.normal[1] = v.normal[1];
                rv.normal[2] = -v.normal[0] * sy + v.normal[2] * cy;
                rv.uv[0] = v.uv[0]; rv.uv[1] = v.uv[1];
                rv.flags = 5.0f;
                mesh.vertices.push_back(rv);
            }
            for (const auto& mb : inst.model.batches) {
                const u32 batch_first_world = static_cast<u32>(mesh.indices.size());
                const u32 batch_first_local = static_cast<u32>(inst.indices.size());
                for (u32 k = 0; k < mb.index_count; ++k) {
                    const u32 idx = inst.vertex_offset + inst.model.indices[mb.first_index + k];
                    mesh.indices.push_back(idx);
                    inst.indices.push_back(idx);
                }
                const u32 t_idx = tex_base + mb.texture_index;
                const bool masked = (mb.texture_index < inst.model.textures.size()) &&
                                    inst.model.textures[mb.texture_index].alpha_masked;
                mesh.batches.push_back(formats::BspDrawBatch{t_idx, batch_first_world, mb.index_count, masked});
                inst.batches.push_back(rhi::WorldBatchData{t_idx, batch_first_local, mb.index_count, false, 0u, 1.0f, org_yup, masked});
            }
            loaded_mdl = true;
        }

        if (!loaded_mdl) {
            // Procedural colored silhouette box in local space (width=2*radius, height=npc.height)
            const int cat = (npc.faction == world::NpcFaction::Hostile)
                ? 0
                : ((npc.classname.find("scientist") != std::string::npos) ? 1 : 2);
            const u32 t_idx = get_fallback_npc_tex(cat);
            const f32 hr = std::max(8.0f, npc.radius * 0.75f);
            const f32 hh = std::max(16.0f, npc.height);
            auto emit_q = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
                const u32 v0 = static_cast<u32>(inst.fallback_local_verts.size());
                auto mk = [&](Vec3 p, f32 u, f32 v) {
                    formats::BspRenderVertex rv{};
                    rv.pos[0] = p.x; rv.pos[1] = p.y; rv.pos[2] = p.z;
                    rv.normal[0] = n.x; rv.normal[1] = n.y; rv.normal[2] = n.z;
                    rv.uv[0] = u; rv.uv[1] = v;
                    rv.flags = 5.0f;
                    return rv;
                };
                inst.fallback_local_verts.push_back(mk(a, 0, 0));
                inst.fallback_local_verts.push_back(mk(b, 1, 0));
                inst.fallback_local_verts.push_back(mk(c, 1, 1));
                inst.fallback_local_verts.push_back(mk(d, 0, 1));
                const u32 wv0 = inst.vertex_offset + v0;
                const u32 qidx[6] = {wv0, wv0 + 1, wv0 + 2, wv0, wv0 + 2, wv0 + 3};
                for (u32 qi : qidx) {
                    mesh.indices.push_back(qi);
                    inst.indices.push_back(qi);
                }
            };
            const u32 batch_first_world = static_cast<u32>(mesh.indices.size());
            const u32 batch_first_local = static_cast<u32>(inst.indices.size());
            emit_q({-hr, hh,  hr}, { hr, hh,  hr}, { hr, hh, -hr}, {-hr, hh, -hr}, { 0,  1,  0});
            emit_q({-hr, 0.0f,-hr},{ hr, 0.0f,-hr},{ hr, 0.0f, hr},{-hr, 0.0f, hr},{ 0, -1,  0});
            emit_q({ hr, 0.0f, hr},{ hr, 0.0f,-hr},{ hr, hh,  -hr},{ hr, hh,  hr}, { 1,  0,  0});
            emit_q({-hr, 0.0f,-hr},{-hr, 0.0f, hr},{-hr, hh,   hr},{-hr, hh, -hr}, {-1,  0,  0});
            emit_q({-hr, 0.0f, hr},{ hr, 0.0f, hr},{ hr, hh,   hr},{-hr, hh,  hr}, { 0,  0,  1});
            emit_q({ hr, 0.0f,-hr},{-hr, 0.0f,-hr},{-hr, hh,  -hr},{ hr, hh, -hr}, { 0,  0, -1});
            const u32 icnt = static_cast<u32>(inst.indices.size()) - batch_first_local;
            for (const auto& lv : inst.fallback_local_verts) {
                formats::BspRenderVertex rv = lv;
                rv.pos[0] += org_yup.x; rv.pos[1] += org_yup.y; rv.pos[2] += org_yup.z;
                mesh.vertices.push_back(rv);
            }
            mesh.batches.push_back(formats::BspDrawBatch{t_idx, batch_first_world, icnt, false});
            inst.batches.push_back(rhi::WorldBatchData{t_idx, batch_first_local, icnt, false});
        }

        if (!inst.indices.empty()) {
            next_studios.push_back(std::move(inst));
        }
    }

    std::vector<rhi::WorldVertexData> gpu_verts;
    gpu_verts.reserve(mesh.vertices.size());
    for (const auto& v : mesh.vertices) {
        gpu_verts.push_back(rhi::WorldVertexData{
            {v.pos[0], v.pos[1], v.pos[2]},
            {v.normal[0], v.normal[1], v.normal[2]},
            {v.uv[0], v.uv[1]},
            {v.lm_uv[0], v.lm_uv[1]},
            v.flags
        });
    }

    std::vector<u32> next_world_indices = mesh.indices;
    std::vector<rhi::WorldBatchData> next_world_batches;
    std::vector<u32> next_world_batch_submodels;
    std::vector<u32> next_world_batch_base_tex;
    next_world_batches.reserve(mesh.batches.size());
    next_world_batch_submodels.reserve(mesh.batches.size());
    next_world_batch_base_tex.reserve(mesh.batches.size());
    for (const auto& b : mesh.batches) {
        next_world_batches.push_back(rhi::WorldBatchData{
            b.texture_index, b.first_index, b.index_count, b.is_sky, b.blend_mode, b.alpha, b.center_yup, b.alpha_masked
        });
        next_world_batch_submodels.push_back(b.submodel_index);
        next_world_batch_base_tex.push_back(b.texture_index);
    }

    rhi::WorldUploadData upload{};
    upload.vertices = gpu_verts;
    upload.indices = next_world_indices;
    upload.batches = next_world_batches;
    upload.textures.reserve(mesh.textures.size());
    for (const auto& t : mesh.textures) {
        upload.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
    }
    upload.lightmap_atlas = rhi::WorldTextureData{
        mesh.lightmap_width,
        mesh.lightmap_height,
        mesh.lightmap_rgba8
    };

    device_->request_temporal_reset();
    auto up_res = device_->upload_world(upload);
    if (!up_res) {
        return up_res.error();
    }

    // Commit staged world data only after GPU upload succeeds
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    audio_.stop_all();
    world_sim_ = std::move(next_world_sim);
    collision_ = std::move(next_collision);
    animated_studios_ = std::move(next_studios);
    static_pickup_props_ = std::move(next_pickup_props);
    full_world_indices_ = std::move(next_world_indices);
    full_world_batches_ = std::move(next_world_batches);
    full_world_batch_submodels_ = std::move(next_world_batch_submodels);
    full_world_batch_base_tex_ = std::move(next_world_batch_base_tex);
    world_frame0_textures_ = std::move(mesh.frame0_texture_indices);
    world_alt_textures_ = std::move(mesh.alt_texture_indices);
    pending_changelevel_.clear();

    world_pvs_ = std::move(mesh.pvs);
    last_pvs_leaf_ = -1;
    last_pvs_enabled_ = console_.get_bool("r_pvs", true);
    if (!wad_search_dirs.empty()) {
        active_asset_dirs_ = wad_search_dirs;
    }

    const bool custom_sky = load_and_upload_skybox(mesh.skyname, wad_search_dirs);
    const bool is_tc = (map_label == "gsr_testchamber.bsp");
    const u32 sprite_cnt = load_and_upload_sprites(mesh.sprites, wad_search_dirs, is_tc);

    player_.spawn_at_yup(mesh.spawn_position, mesh.spawn_yaw_radians);
    player_.set_noclip(!has_collision);
    projectiles_.clear();
    beam_trails_.clear();
    explosions_.clear();
    world_mdl_cache_.clear();
    dyn_tex_atlas_dirty_ = true;
    rpg_laser_dot_visible_ = false;
    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.clear();
    }
    const bool is_transition = pending_transition_.active;
    struct TransitionGuard {
        PendingTransition& tr;
        ~TransitionGuard() { tr.active = false; }
    } transition_guard{pending_transition_};
    if (!is_transition) {
        const bool is_cs_mod = (mod_manifest_.kind == formats::ModKind::CounterStrike);
        health_f_ = 100.0f;
        suit_f_ = is_cs_mod ? 0.0f : 25.0f;
        hud_health_ = 100;
        hud_suit_ = is_cs_mod ? 0 : 25;
        if (is_cs_mod) {
            cs_has_helmet_ = false;
            cs_has_defuse_kit_ = false;
        }
        drown_timer_ = 0.0f;
        player_dead_ = false;
        flashlight_on_ = false;
        flashlight_battery_ = 100.0f;
        flash_rgba_[3] = 0.0f;
        weapons_.reset_default_loadout();
    }
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    upload_active_viewmodel();

    // Clear transient impact FX (sparks & decals) for new map
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    if (device_) {
        device_->update_dynamic_sprites({});
        device_->update_decals({});
    }

    // Cache parsed entities for ent_dump inspection
    loaded_entities_ = mesh.entities;

    // World simulation was loaded pre-upload for NPC mesh binding; now bind pickup meshes & apply any pending save
    for (const auto& pb : pickup_bindings) {
        if (static_cast<std::size_t>(pb.first_vertex) + pb.vertex_count <= mesh.vertices.size()) {
            std::vector<formats::BspRenderVertex> base_v(
                mesh.vertices.begin() + pb.first_vertex,
                mesh.vertices.begin() + pb.first_vertex + pb.vertex_count
            );
            world_sim_.bind_pickup_mesh(pb.origin_goldsrc, pb.first_vertex, std::move(base_v));
        }
    }
    collision_.set_water_volumes(world_sim_.water_volumes());
    collision_.set_ladder_volumes(world_sim_.ladder_volumes());
    collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());

    // Apply seamless Half-Life landmark & tram transition if triggered via trigger_changelevel
    bool landmark_applied = false;
    if (is_transition) {
        const PendingTransition tr = pending_transition_;
        Vec3 new_player_origin_g{};
        if (world_sim_.apply_landmark_transition(tr.req, new_player_origin_g)) {
            landmark_applied = true;
            // Refresh dynamic solids AFTER apply_landmark_transition so destination elevators/trams
            // are at their transitioned positions before checking hull clearance (#49)!
            collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
            if (collision_.valid()) {
                const u32 hull = tr.crouching ? 3u : 1u;
                auto chk = collision_.trace_hull(new_player_origin_g, new_player_origin_g, hull);
                if (chk.start_solid || chk.all_solid) {
                    static constexpr Vec3 kOffsets[] = {
                        {0.0f, 0.0f, 12.0f}, {0.0f, 0.0f, 24.0f},
                        {0.0f, 0.0f, 36.0f}, {0.0f, 0.0f, 48.0f},
                        {24.0f, 0.0f, 8.0f}, {-24.0f, 0.0f, 8.0f},
                        {0.0f, 24.0f, 8.0f}, {0.0f, -24.0f, 8.0f},
                        {36.0f, 0.0f, 12.0f}, {-36.0f, 0.0f, 12.0f},
                        {0.0f, 36.0f, 12.0f}, {0.0f, -36.0f, 12.0f}
                    };
                    bool rescued = false;
                    for (const Vec3& off : kOffsets) {
                        const Vec3 cand{
                            new_player_origin_g.x + off.x,
                            new_player_origin_g.y + off.y,
                            new_player_origin_g.z + off.z
                        };
                        const auto cchk = collision_.trace_hull(cand, cand, hull);
                        if (!cchk.start_solid && !cchk.all_solid) {
                            new_player_origin_g = cand;
                            rescued = true;
                            break;
                        }
                    }
                    if (!rescued) {
                        new_player_origin_g = physics::BspCollisionWorld::yup_to_goldsrc(mesh.spawn_position);
                    }
                }
            }
            player_.restore_state_goldsrc(new_player_origin_g, tr.player_vel_g, tr.noclip, tr.crouching);
            world_info_.spawn_position = player_.eye_position_yup();
            world_info_.spawn_yaw_radians = tr.yaw_rad;
            collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
            if (device_) {
                for (const auto& slice : world_sim_.take_dirty_vertex_slices()) {
                    scratch_gpu_verts_.resize(slice.vertices.size());
                    for (std::size_t i = 0; i < slice.vertices.size(); ++i) {
                        const auto& v = slice.vertices[i];
                        scratch_gpu_verts_[i] = rhi::WorldVertexData{
                            {v.pos[0], v.pos[1], v.pos[2]},
                            {v.normal[0], v.normal[1], v.normal[2]},
                            {v.uv[0], v.uv[1]},
                            {v.lm_uv[0], v.lm_uv[1]},
                            v.flags
                        };
                    }
                    device_->update_world_vertex_slice(slice.first_vertex, scratch_gpu_verts_);
                }
            }
            trigger_screen_flash(0.0f, 0.0f, 0.0f, 0.30f);
        }
    }

    world_info_.map_name = map_label;

    // Apply deferred Save/Load state when loading a save that required switching maps
    if (!pending_save_state_.empty() &&
        (pending_save_map_.empty() || formats::to_lower_ascii(pending_save_map_) == formats::to_lower_ascii(map_label))) {
        std::string saved = std::move(pending_save_state_);
        pending_save_state_.clear();
        pending_save_map_.clear();
        (void)deserialize_save_state(saved);
    }

    // Load /valve/sound/sentences.txt (HL1 Hazard Course & Campaign voice sentences)
    sentence_queue_.clear();
    sentence_wait_timer_ = 0.0f;
    if (!sentences_loaded_) {
        if (auto sraw = load_asset_bytes("sound/sentences.txt", wad_search_dirs, mem_assets, &vfs_); sraw) {
            std::string sdata(reinterpret_cast<const char*>(sraw->data()), sraw->size());
            std::istringstream sstream(sdata);
            std::string sline;
            while (std::getline(sstream, sline)) {
                if (!sline.empty() && sline.back() == '\r') sline.pop_back();
                const auto comment = sline.find("//");
                if (comment != std::string::npos) sline.resize(comment);
                {
                    std::string cleaned;
                    cleaned.reserve(sline.size());
                    int paren_depth = 0;
                    for (char ch : sline) {
                        if (ch == '(') {
                            ++paren_depth;
                            cleaned.push_back(' ');
                        } else if (ch == ')') {
                            if (paren_depth > 0) --paren_depth;
                            cleaned.push_back(' ');
                        } else if (paren_depth == 0) {
                            cleaned.push_back(ch);
                        }
                    }
                    sline = std::move(cleaned);
                }
                std::istringstream ls(sline);
                std::string key;
                if (!(ls >> key) || key.empty()) continue;
                std::string folder = "vox";
                std::vector<std::string> clips;
                std::string tok;
                while (ls >> tok) {
                    if (tok.empty()) continue;
                    // Normalize slashes
                    for (char& ch : tok) {
                        if (ch == '\\') ch = '/';
                    }
                    const auto slash = tok.rfind('/');
                    if (slash != std::string::npos) {
                        folder = tok.substr(0, slash);
                        tok = tok.substr(slash + 1);
                    }
                    if (tok.empty() || tok[0] == ',') continue;
                    std::string clip_rel = folder + "/" + tok;
                    if (!formats::to_lower_ascii(clip_rel).ends_with(".wav")) {
                        clip_rel += ".wav";
                    }
                    clips.push_back(std::move(clip_rel));
                }
                if (!clips.empty()) {
                    sentences_map_[formats::to_lower_ascii(key)] = std::move(clips);
                }
            }
            sentences_loaded_ = !sentences_map_.empty();
        }
    }

    ambient_voices_.clear();
    shake_timer_ = 0.0f;
    shake_amplitude_ = 0.0f;

    // Preload all ambient_generic WAV files from disk/SAF; only auto-start non-silent looping emitters
    for (const auto& amb : world_sim_.ambient_emitters()) {
        if (!audio_.has_clip(amb.sound_path)) {
            const std::string rel = amb.sound_path.starts_with("sound/")
                                        ? amb.sound_path
                                        : ("sound/" + amb.sound_path);
            if (auto raw = load_asset_bytes(rel, wad_search_dirs, mem_assets, &vfs_); raw) {
                (void)audio_.load_wav_bytes(amb.sound_path, raw.value());
            }
        }
        if (amb.playing && !amb.start_silent && !amb.is_one_shot && audio_.has_clip(amb.sound_path)) {
            audio::SoundPlayDesc desc{};
            desc.clip_name = amb.sound_path;
            desc.position_yup = amb.position_yup;
            desc.spatial = !amb.play_everywhere;
            desc.volume = amb.volume;
            desc.max_distance = amb.max_distance;
            desc.loop = true;
            const u32 h = play_sound_auto(desc);
            if (h != 0u && amb.id > 0) {
                ambient_voices_[amb.id] = h;
            }
        }
    }

    // Preload weapon/item/debris/player/plat/NPC WAV files from disk/SAF if mounted
    static constexpr std::array<const char*, 15> kCombatSounds = {
        "weapons/cbar_miss1.wav", "weapons/cbar_hit1.wav",
        "weapons/pl_gun3.wav", "weapons/357_shot1.wav",
        "weapons/sbarrel1.wav", "weapons/hks1.wav",
        "weapons/reload1.wav", "weapons/ric1.wav",
        "items/smallmedkit1.wav", "items/gunpickup2.wav",
        "items/suitchargeok1.wav", "debris/bustcrate1.wav",
        "debris/bustglass1.wav", "player/pl_pain2.wav",
        "plats/platmove1.wav"
    };
    auto preload_clip = [&](const std::string& clip) {
        if (clip.empty()) return;
        const std::string rel = std::string("sound/") + clip;
        if (auto raw = load_asset_bytes(rel, wad_search_dirs, mem_assets, &vfs_); raw) {
            (void)audio_.load_wav_bytes(clip, raw.value());
        }
    };
    for (const char* clip : kCombatSounds) {
        preload_clip(clip);
    }
    for (const auto& npc : world_sim_.npcs()) {
        preload_clip(npc.sound_use);
        preload_clip(npc.sound_follow);
        preload_clip(npc.sound_attack);
        preload_clip(npc.sound_pain);
        preload_clip(npc.sound_die);
    }

    // Activate map inside ServerBridge DLL if one is loaded
    if (server_bridge_.is_loaded()) {
        std::vector<std::pair<std::string, std::unordered_map<std::string, std::string>>> raw_ents;
        raw_ents.reserve(mesh.entities.size());
        for (const auto& e : mesh.entities) {
            raw_ents.emplace_back(e.classname, e.kv);
        }
        server_bridge_.activate_map(map_label, raw_ents);
    }

    if (!landmark_applied) {
        world_info_.spawn_position = mesh.spawn_position;
        world_info_.spawn_yaw_radians = mesh.spawn_yaw_radians;
    }
    world_info_.vertex_count = static_cast<u32>(mesh.vertices.size());
    world_info_.triangle_count = static_cast<u32>(full_world_indices_.size() / 3u);
    world_info_.texture_count = static_cast<u32>(mesh.textures.size());
    world_info_.batch_count = static_cast<u32>(full_world_batches_.size());
    world_info_.studio_prop_count = static_cast<u32>(animated_studios_.size());
    world_info_.sprite_count = sprite_cnt;
    world_info_.interactive_entity_count = world_sim_.interactive_entity_count();
    world_info_.has_collision = has_collision;
    world_info_.has_pvs = world_pvs_.valid();
    world_info_.has_custom_skybox = custom_sky;
    has_world_ = true;

    // Extract multiplayer & CS 1.6 team spawn points (CT = info_player_start, T = info_player_deathmatch)
    mp_spawn_points_.clear();
    ct_spawns_.clear();
    t_spawns_.clear();
    ct_spawn_cursor_ = 0;
    t_spawn_cursor_ = 0;
    dm_spawn_cursor_ = 0;
    last_dm_spawn_idx_ = -1;
    for (const auto& e : mesh.entities) {
        const bool is_dm = (e.classname == "info_player_deathmatch");
        const bool is_coop = (e.classname == "info_player_coop");
        const bool is_sp = (e.classname == "info_player_start");
        if (!is_dm && !is_coop && !is_sp) continue;
        auto oit = e.kv.find("origin");
        if (oit == e.kv.end()) continue;
        f32 gx = 0.0f, gy = 0.0f, gz = 0.0f;
        if (std::sscanf(oit->second.c_str(), "%f %f %f", &gx, &gy, &gz) != 3) continue;
        f32 angle_deg = 0.0f;
        if (auto ait = e.kv.find("angle"); ait != e.kv.end()) {
            try { angle_deg = std::stof(ait->second); } catch (...) {}
        }
        net::SpawnPoint sp{};
        sp.eye_yup = {gx, gz + 28.0f, -gy};
        sp.yaw = (90.0f - angle_deg) * (math::kPi / 180.0f);
        if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
            sp.team = is_sp ? net::TeamId::Blue : (is_dm ? net::TeamId::Red : net::TeamId::None);
        } else {
            sp.team = net::TeamId::None;
        }
        mp_spawn_points_.push_back(sp);
        if (is_sp) {
            ct_spawns_.push_back({sp.eye_yup, sp.yaw});
        } else if (is_dm) {
            t_spawns_.push_back({sp.eye_yup, sp.yaw});
        }
    }
    // v0.10.2.1 (#32/#34): Clear bots, AI SquadBlackboard, coalition state, scores & kill log on map change
    cs_match_.clear();
    if (!is_transition) {
        clear_kill_feed();
        local_cs_kills_ = 0;
        local_cs_deaths_ = 0;
        local_kill_streak_ = 0;
    }
    cs_match_.load_from_bsp_entities(loaded_entities_, mesh);
    if (has_collision) {
        cs_match_.build_nav_graph(collision_);
    }
    if (mod_manifest_.kind == formats::ModKind::CounterStrike && !is_transition) {
        cs_match_.set_deathmatch_mode(false);
        cs_match_.set_bounty_coalition_enabled(false);
        cs_spectating_ = false;
        cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
        cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
        cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f));
        cs_round_.reset();
        if (mod_arsenal_.is_active()) {
            mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
        }
        cs_match_.set_bot_aggression(console_.get_float("bot_aggression", -1.0f));
        cs_match_.set_bot_teamwork(console_.get_float("bot_teamwork", -1.0f));
        cs_match_.set_custom_bot_names(console_.get_string("bot_custom_names", ""));
        const int quota = static_cast<int>(console_.get_float("bot_quota", 0.0f));
        if (quota > 0) {
            cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
            cs_match_.set_bot_quota(quota, cs_player_team_);
        }
        reset_cs_round_spawn(true);
    } else if (is_hl1_campaign_map(world_info_.map_name)) {
        // Never allow multiplayer bots inside Half-Life 1 single-player campaign or Hazard Course chapters
        cs_match_.set_deathmatch_mode(false);
        cs_match_.set_bounty_coalition_enabled(false);
        (void)cs_match_.kick_bots("all");
        console_.set_cvar("bot_quota", "0");
        // Issues #39 & #44: Authentic HL1 Campaign & Hazard Course start empty-handed (zero free weapons!)
        if (!is_transition) {
            weapons_.reset_empty_loadout();
            const std::string map_l = formats::to_lower_ascii(world_info_.map_name);
            if (map_l == "t0a0.bsp" || map_l.rfind("c0a0", 0) == 0 ||
                map_l == "c1a0.bsp" || map_l == "c1a0a.bsp" || map_l == "c1a0b.bsp" || map_l == "c1a0d.bsp") {
                has_suit_ = false;
                suit_f_ = 0.0f;
                hud_suit_ = 0;
                world_sim_.set_player_has_suit(false);
            }
            upload_active_viewmodel();
        }
    } else {
        // Half-Life 1 Deathmatch: FFA bot mode with HL1 sounds & rotating DM spawnpoints
        // Bounty Coalition is strictly gated to Half-Life 1 (valve) Deathmatch (#32).
        cs_match_.set_deathmatch_mode(true);
        cs_match_.set_bounty_coalition_enabled(mod_manifest_.kind == formats::ModKind::HalfLife);
        const std::string map_l = formats::to_lower_ascii(world_info_.map_name);
        if (!is_transition && map_l != "gsr_testchamber.bsp") {
            weapons_.reset_deathmatch_loadout();
            upload_active_viewmodel();
        }
        if (!t_spawns_.empty()) {
            last_dm_spawn_idx_ = 0;
            dm_spawn_cursor_ = 1u % static_cast<u32>(t_spawns_.size());
        }
        cs_match_.set_bot_aggression(console_.get_float("bot_aggression", -1.0f));
        cs_match_.set_bot_teamwork(console_.get_float("bot_teamwork", -1.0f));
        cs_match_.set_custom_bot_names(console_.get_string("bot_custom_names", ""));
        const int quota = static_cast<int>(console_.get_float("bot_quota", 0.0f));
        if (quota > 0) {
            cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
            cs_match_.set_bot_quota(quota, cs_player_team_);
            cs_match_.reset_bots_for_new_round(true, false);
        }
    }

    if (net_server_.is_running()) {
        net_server_.set_map_info(world_info_.map_name, world_info_.spawn_position, world_info_.spawn_yaw_radians);
        net_server_.set_spawn_points(mp_spawn_points_);
    }

    core::log_info(
        "Engine",
        "World ready: " + world_info_.map_name +
            " (collision=" + std::string(has_collision ? "Walk/Hull" : "Noclip") +
            ", pvs=" + std::string(world_info_.has_pvs ? "ON" : "N/A") +
            ", skybox=" + std::string(custom_sky ? "TGA" : "Procedural") +
            ", entities=" + std::to_string(world_info_.interactive_entity_count) +
            ", props=" + std::to_string(world_info_.studio_prop_count) +
            ", sprites=" + std::to_string(sprite_cnt) + ")"
    );

    return world_info_;
}

void Engine::update_pvs_if_needed(Vec3 camera_yup) {
    if (!has_world_ || !device_ || !world_pvs_.valid()) {
        return;
    }

    const bool pvs_on = console_.get_bool("r_pvs", true);
    const i32 leaf = pvs_on ? world_pvs_.find_leaf_yup(camera_yup) : 0;

    if (pvs_on == last_pvs_enabled_ && leaf == last_pvs_leaf_) {
        return;
    }
    last_pvs_enabled_ = pvs_on;
    last_pvs_leaf_ = leaf;

    if (!pvs_on || leaf <= 0) {
        device_->update_world_indices(full_world_indices_, full_world_batches_);
        return;
    }

    scratch_pvs_indices_.clear();
    scratch_pvs_bsp_batches_.clear();
    if (!world_pvs_.build_visible_geometry(leaf, scratch_pvs_indices_, scratch_pvs_bsp_batches_)) {
        device_->update_world_indices(full_world_indices_, full_world_batches_);
        return;
    }

    scratch_pvs_gpu_batches_.clear();
    scratch_pvs_gpu_batches_.reserve(scratch_pvs_bsp_batches_.size() + animated_studios_.size() * 2u);
    for (const auto& b : scratch_pvs_bsp_batches_) {
        scratch_pvs_gpu_batches_.push_back(rhi::WorldBatchData{
            b.texture_index, b.first_index, b.index_count, b.is_sky, b.blend_mode, b.alpha, b.center_yup, b.alpha_masked
        });
    }

    // Append animated studio props so they remain visible alongside PVS-culled world
    for (const auto& inst : animated_studios_) {
        for (const auto& sb : inst.batches) {
            const u32 first = static_cast<u32>(scratch_pvs_indices_.size());
            scratch_pvs_indices_.insert(
                scratch_pvs_indices_.end(),
                inst.indices.begin() + sb.first_index,
                inst.indices.begin() + sb.first_index + sb.index_count
            );
            scratch_pvs_gpu_batches_.push_back(rhi::WorldBatchData{
                sb.texture_index, first, sb.index_count, false, sb.blend_mode, sb.alpha, sb.center_yup, sb.alpha_masked
            });
        }
    }

    // Append static 3D world pickups so PVS never drops them
    for (const auto& pp : static_pickup_props_) {
        for (const auto& sb : pp.batches) {
            const u32 first = static_cast<u32>(scratch_pvs_indices_.size());
            scratch_pvs_indices_.insert(
                scratch_pvs_indices_.end(),
                pp.indices.begin() + sb.first_index,
                pp.indices.begin() + sb.first_index + sb.index_count
            );
            scratch_pvs_gpu_batches_.push_back(rhi::WorldBatchData{
                sb.texture_index, first, sb.index_count, false, sb.blend_mode, sb.alpha, sb.center_yup, sb.alpha_masked
            });
        }
    }

    device_->update_world_indices(scratch_pvs_indices_, scratch_pvs_gpu_batches_);
}

void Engine::update_animated_studios(f32 time_seconds) {
    if (!has_world_ || !device_ || animated_studios_.empty()) {
        return;
    }

    const auto& npcs = world_sim_.npcs();
    auto find_seq = [](const formats::Mdl10Model& mdl, std::initializer_list<const char*> kws) -> std::optional<u32> {
        // Pass 1: match keyword among sequences that actually have decoded animation data
        for (u32 i = 0; i < static_cast<u32>(mdl.sequences.size()); ++i) {
            if (!mdl.sequences[i].has_anim_data) continue;
            const std::string lower = formats::to_lower_ascii(mdl.sequences[i].name);
            for (const char* kw : kws) {
                if (lower.find(kw) != std::string::npos) return i;
            }
        }
        // Pass 2: fallback to first sequence with valid animation data (never freeze on unloaded seqgroup)
        for (u32 i = 0; i < static_cast<u32>(mdl.sequences.size()); ++i) {
            if (mdl.sequences[i].has_anim_data) return i;
        }
        return std::nullopt;
    };

    for (auto& inst : animated_studios_) {
        u32 seq_idx = 0u;
        f32 pose_time = time_seconds;
        bool npc_dead = false;

        bool npc_visible = true;
        if (inst.npc_id >= 0) {
            for (const auto& npc : npcs) {
                if (npc.id != inst.npc_id) continue;
                npc_visible = npc.visible;
                inst.origin_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc);
                inst.yaw_radians = npc.yaw_radians;
                npc_dead = !npc.alive;
                pose_time = npc.playing_script ? npc.sequence_time : npc.anim_time;
                if (!inst.model.sequences.empty()) {
                    bool matched_script = false;
                    if (!npc.active_sequence_name.empty()) {
                        const std::string want = formats::to_lower_ascii(npc.active_sequence_name);
                        for (u32 si = 0; si < static_cast<u32>(inst.model.sequences.size()); ++si) {
                            if (!inst.model.sequences[si].has_anim_data) continue;
                            if (formats::to_lower_ascii(inst.model.sequences[si].name) == want) {
                                seq_idx = si;
                                matched_script = true;
                                break;
                            }
                        }
                        if (!matched_script) {
                            for (u32 si = 0; si < static_cast<u32>(inst.model.sequences.size()); ++si) {
                                if (!inst.model.sequences[si].has_anim_data) continue;
                                if (formats::to_lower_ascii(inst.model.sequences[si].name).find(want) != std::string::npos) {
                                    seq_idx = si;
                                    matched_script = true;
                                    break;
                                }
                            }
                        }
                        if (matched_script && npc.playing_script) {
                            const auto& sq = inst.model.sequences[seq_idx];
                            const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1)
                                ? static_cast<f32>(sq.num_frames - 1) / sq.fps
                                : 0.25f;
                            if (dur > 0.0f && npc.sequence_time >= dur) {
                                pose_time = dur;
                                world_sim_.notify_npc_script_finished(npc.id);
                            }
                        }
                    }
                    if (!matched_script) {
                        if (npc.playing_script && npc.sequence_time >= 1.5f) {
                            world_sim_.notify_npc_script_finished(npc.id);
                        }
                        if (npc.state == world::NpcState::Dead || !npc.alive) {
                            seq_idx = find_seq(inst.model, {"die", "death", "dead"}).value_or(0u);
                            const auto& sq = inst.model.sequences[seq_idx];
                            const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1)
                                ? static_cast<f32>(sq.num_frames - 1) / sq.fps
                                : 0.0f;
                            pose_time = std::min(npc.anim_time, dur);
                        } else if (npc.state == world::NpcState::Attack) {
                            seq_idx = find_seq(inst.model, {"attack", "shoot", "bite", "jump", "claw", "zap"}).value_or(0u);
                        } else if (npc.state == world::NpcState::Chase) {
                            seq_idx = find_seq(inst.model, {"run", "walk", "scurry"}).value_or(0u);
                        } else if (npc.moving) {
                            seq_idx = find_seq(inst.model, {"walk", "run", "scurry", "limp"}).value_or(0u);
                        } else {
                            seq_idx = find_seq(inst.model, {"idle", "stand"}).value_or(0u);
                        }
                    }
                }
                break;
            }
        }
        if (!npc_visible) {
            if (!inst.model.sequences.empty()) {
                scratch_gpu_verts_.resize(inst.model.vertices.size());
            } else {
                scratch_gpu_verts_.resize(inst.fallback_local_verts.size());
            }
            for (auto& gv : scratch_gpu_verts_) {
                gv.pos[0] = 0.0f; gv.pos[1] = -99999.0f; gv.pos[2] = 0.0f;
            }
            device_->update_world_vertex_slice(inst.vertex_offset, scratch_gpu_verts_);
            continue;
        }

        const f32 cy = std::cos(inst.yaw_radians);
        const f32 sy = std::sin(inst.yaw_radians);

        if (!inst.model.sequences.empty()) {
            if (!npc_dead && seq_idx < inst.model.sequences.size()) {
                const auto& sq = inst.model.sequences[seq_idx];
                const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1) ? static_cast<f32>(sq.num_frames) / sq.fps : 0.0f;
                if (dur > 1e-3f) pose_time = std::fmod(std::max(0.0f, pose_time), dur);
            }
            formats::evaluate_mdl10_pose(inst.model, seq_idx, pose_time, scratch_pose_verts_);
            scratch_gpu_verts_.resize(scratch_pose_verts_.size());
            for (std::size_t i = 0; i < scratch_pose_verts_.size(); ++i) {
                const auto& v = scratch_pose_verts_[i];
                scratch_gpu_verts_[i] = rhi::WorldVertexData{
                    {v.pos[0] * cy + v.pos[2] * sy + inst.origin_yup.x,
                     v.pos[1] + inst.origin_yup.y,
                     -v.pos[0] * sy + v.pos[2] * cy + inst.origin_yup.z},
                    {v.normal[0] * cy + v.normal[2] * sy,
                     v.normal[1],
                     -v.normal[0] * sy + v.normal[2] * cy},
                    {v.uv[0], v.uv[1]},
                    {0.0f, 0.0f},
                    5.0f
                };
            }
            device_->update_world_vertex_slice(inst.vertex_offset, scratch_gpu_verts_);
        } else if (!inst.fallback_local_verts.empty()) {
            scratch_gpu_verts_.resize(inst.fallback_local_verts.size());
            const f32 scale_y = npc_dead ? 0.18f : 1.0f;
            for (std::size_t i = 0; i < inst.fallback_local_verts.size(); ++i) {
                const auto& v = inst.fallback_local_verts[i];
                scratch_gpu_verts_[i] = rhi::WorldVertexData{
                    {v.pos[0] * cy + v.pos[2] * sy + inst.origin_yup.x,
                     v.pos[1] * scale_y + inst.origin_yup.y,
                     -v.pos[0] * sy + v.pos[2] * cy + inst.origin_yup.z},
                    {v.normal[0] * cy + v.normal[2] * sy,
                     v.normal[1],
                     -v.normal[0] * sy + v.normal[2] * cy},
                    {v.uv[0], v.uv[1]},
                    {0.0f, 0.0f},
                    5.0f
                };
            }
            device_->update_world_vertex_slice(inst.vertex_offset, scratch_gpu_verts_);
        }
    }
}


void Engine::refresh_mod_from_assets() {
    std::vector<std::string> v_mdls;
    std::vector<std::string> weapon_txts;
    std::vector<std::string> wavs;
    std::error_code ec;

    auto scan_dir = [&](const std::filesystem::path& root) {
        if (root.empty() || !std::filesystem::is_directory(root, ec) || ec) return;
        const auto models_dir = root / "models";
        if (std::filesystem::is_directory(models_dir, ec) && !ec) {
            for (const auto& e : std::filesystem::directory_iterator(models_dir, ec)) {
                if (ec || !e.is_regular_file(ec)) continue;
                const std::string fn = formats::to_lower_ascii(e.path().filename().string());
                if (fn.rfind("v_", 0) == 0 && fn.size() > 6 && fn.substr(fn.size() - 4) == ".mdl") {
                    v_mdls.push_back("models/" + fn);
                }
            }
        }
        const auto spr_dir = root / "sprites";
        if (std::filesystem::is_directory(spr_dir, ec) && !ec) {
            for (const auto& e : std::filesystem::directory_iterator(spr_dir, ec)) {
                if (ec || !e.is_regular_file(ec)) continue;
                const std::string fn = formats::to_lower_ascii(e.path().filename().string());
                if (fn.rfind("weapon_", 0) == 0 && fn.size() > 11 && fn.substr(fn.size() - 4) == ".txt") {
                    weapon_txts.push_back(fn.substr(0, fn.size() - 4));
                }
            }
        }
        const auto snd_dir = root / "sound" / "weapons";
        if (std::filesystem::is_directory(snd_dir, ec) && !ec) {
            for (const auto& e : std::filesystem::directory_iterator(snd_dir, ec)) {
                if (ec || !e.is_regular_file(ec)) continue;
                const std::string fn = formats::to_lower_ascii(e.path().filename().string());
                if (fn.size() > 4 && fn.substr(fn.size() - 4) == ".wav") {
                    wavs.push_back("weapons/" + fn);
                }
            }
        }
    };
    scan_dir(game_folder_path_);

    // Also inspect Android SAF in-memory registered assets (including liblist.gam!)
    {
        std::scoped_lock lock(asset_mutex_);
        auto lit = registered_assets_.find("liblist.gam");
        if (lit != registered_assets_.end() && !lit->second.empty()) {
            const std::string_view ltxt(reinterpret_cast<const char*>(lit->second.data()), lit->second.size());
            mod_manifest_ = formats::parse_liblist_gam(ltxt, game_dir_.empty() ? "valve" : game_dir_);
            mod_manifest_.mod_root = game_folder_path_;
        }
        for (const auto& [k, bytes] : registered_assets_) {
            (void)bytes;
            if (k.rfind("models/v_", 0) == 0 && k.size() > 13 && k.substr(k.size() - 4) == ".mdl") {
                v_mdls.push_back(k);
            } else if (k.rfind("sprites/weapon_", 0) == 0 && k.size() > 19 && k.substr(k.size() - 4) == ".txt") {
                weapon_txts.push_back(k.substr(8, k.size() - 12));
            } else if (k.rfind("sound/weapons/", 0) == 0 && k.size() > 18 && k.substr(k.size() - 4) == ".wav") {
                wavs.push_back(k.substr(6));
            }
        }
    }

    // If CS viewmodels are present even without liblist.gam, auto-detect Counter-Strike!
    if (mod_manifest_.kind == formats::ModKind::HalfLife) {
        for (const auto& vm : v_mdls) {
            if (vm == "models/v_ak47.mdl" || vm == "models/v_m4a1.mdl" || vm == "models/v_awp.mdl" || vm == "models/v_deagle.mdl") {
                mod_manifest_.kind = formats::ModKind::CounterStrike;
                mod_manifest_.game_title = "Counter-Strike";
                mod_manifest_.mod_dir_name = "cstrike";
                break;
            }
        }
    }

    audio_.clear_external_clips();
    sentences_loaded_ = false;
    sentences_map_.clear();
    world_mdl_cache_.clear();
    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.clear();
        remote_player_mdl_dirty_ = true;
    }

    // Auto-execute mounted mod config files (server.cfg, game.cfg, listenserver.cfg)
    for (const char* cfg_name : {"server.cfg", "game.cfg", "listenserver.cfg"}) {
        if (auto cfg_bytes = read_ui_asset_bytes(cfg_name); !cfg_bytes.empty()) {
            const std::string_view cfg_txt(reinterpret_cast<const char*>(cfg_bytes.data()), cfg_bytes.size());
            (void)console_.execute_config(cfg_txt);
        }
    }

    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        auto catalog = world::discover_mod_weapons(world::ModProfile::CounterStrike, v_mdls, weapon_txts, wavs);
        mod_arsenal_.configure(world::ModProfile::CounterStrike, std::move(catalog));
        mod_arsenal_.reset_loadout(cs_player_team_);
        mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
        hud_suit_ = 0;
        suit_f_ = 0.0f;
        cs_has_helmet_ = false;
        cs_has_defuse_kit_ = false;
        cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
        cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
        cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f));
        cs_round_.reset();
    } else if (mod_manifest_.kind != formats::ModKind::HalfLife && (!v_mdls.empty() || !weapon_txts.empty())) {
        auto catalog = world::discover_mod_weapons(world::ModProfile::GenericGoldSrc, v_mdls, weapon_txts, wavs);
        mod_arsenal_.configure(world::ModProfile::GenericGoldSrc, std::move(catalog));
        mod_arsenal_.reset_loadout(cs_player_team_);
    } else {
        mod_arsenal_.configure(world::ModProfile::HalfLife, {});
    }
    uploaded_vm_path_.clear();
    uploaded_vm_weapon_ = world::WeaponId::Count;
    upload_active_viewmodel();
    load_original_ui_resources();
}

std::optional<std::vector<u8>> Engine::read_registered_asset(std::string_view rel_path) {
    const std::string key = normalize_rel_key(rel_path);
    if (key.empty()) return std::nullopt;
    {
        std::scoped_lock lock(asset_mutex_);
        if (const auto it = registered_assets_.find(key); it != registered_assets_.end()) {
            return it->second;
        }
    }
    if (auto vres = vfs_.read_file(key); vres) {
        return std::move(vres).value();
    }
    for (const auto& dir : active_asset_dirs_) {
        const auto candidate = resolve_case_insensitive_in_dir(dir, key);
        if (!candidate.empty()) {
            auto r = read_host_file(candidate);
            if (r) return std::move(r).value();
        }
    }
    return std::nullopt;
}

std::vector<u8> Engine::read_ui_asset_bytes(std::string_view rel_path) {
    std::string norm;
    norm.reserve(rel_path.size());
    for (char c : rel_path) {
        if (c == '\\') norm.push_back('/');
        else norm.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!norm.empty() && norm.front() == '/') norm.erase(norm.begin());

    // 1. Check Android SAF / in-memory registered assets & case-insensitive VFS (including pak0..pakN)
    {
        std::scoped_lock lock(asset_mutex_);
        if (auto it = registered_assets_.find(norm); it != registered_assets_.end() && !it->second.empty()) {
            return it->second;
        }
    }
    if (auto vres = vfs_.read_file(norm); vres && !vres.value().empty()) {
        return std::move(vres).value();
    }

    // 2. Check active mod folder, then sibling /valve/ fallback
    std::vector<std::filesystem::path> dirs;
    if (!game_folder_path_.empty()) {
        dirs.push_back(game_folder_path_);
        const auto parent = game_folder_path_.parent_path();
        if (!parent.empty()) {
            const auto valve_dir = parent / "valve";
            if (valve_dir != game_folder_path_) dirs.push_back(valve_dir);
        }
    }
    for (const auto& d : active_asset_dirs_) {
        if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) {
            dirs.push_back(d);
        }
    }

    std::error_code ec;
    for (const auto& root : dirs) {
        if (root.empty() || !std::filesystem::is_directory(root, ec) || ec) continue;
        // Direct case-exact lookup first
        std::filesystem::path cand = root / std::filesystem::path(rel_path);
        if (!std::filesystem::is_regular_file(cand, ec) || ec) {
            cand = root / std::filesystem::path(norm);
        }
        if (!std::filesystem::is_regular_file(cand, ec) || ec) {
            // Case-insensitive segment walk for Linux filesystems with mixed-case Valve assets (e.g., ClientScheme.res, GameMenu.res, UI/)
            std::filesystem::path cur = root;
            bool ok = true;
            std::size_t pos = 0;
            while (pos < norm.size()) {
                std::size_t slash = norm.find('/', pos);
                std::string seg = (slash == std::string::npos) ? norm.substr(pos) : norm.substr(pos, slash - pos);
                pos = (slash == std::string::npos) ? norm.size() : (slash + 1u);
                if (seg.empty()) continue;
                bool matched = false;
                if (std::filesystem::is_directory(cur, ec) && !ec) {
                    for (const auto& ent : std::filesystem::directory_iterator(cur, ec)) {
                        if (ec) break;
                        if (formats::to_lower_ascii(ent.path().filename().string()) == seg) {
                            cur = ent.path();
                            matched = true;
                            break;
                        }
                    }
                }
                if (!matched) { ok = false; break; }
            }
            if (ok && std::filesystem::is_regular_file(cur, ec) && !ec) {
                cand = cur;
            }
        }
        if (std::filesystem::is_regular_file(cand, ec) && !ec) {
            std::ifstream f(cand, std::ios::binary);
            if (f) {
                f.seekg(0, std::ios::end);
                const auto sz = f.tellg();
                if (sz > 0 && sz <= 16 * 1024 * 1024) {
                    std::vector<u8> buf(static_cast<std::size_t>(sz));
                    f.seekg(0, std::ios::beg);
                    if (f.read(reinterpret_cast<char*>(buf.data()), sz)) {
                        return buf;
                    }
                }
            }
        }
    }
    return {};
}


void Engine::unload_world() {
    clear_held_key_binds();
    console_.cbuf_clear();
    disconnect_multiplayer();
    server_bridge_.deactivate_map();
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    for (const auto& [aid, vid] : ambient_voices_) {
        audio_.stop_voice(vid);
    }
    ambient_voices_.clear();
    audio_.stop_all();
    sentence_queue_.clear();
    sentence_wait_timer_ = 0.0f;
    world_sim_.clear();
    collision_.clear();
    cs_match_.clear();
    console_.set_cvar("bot_quota", "0");
    cs_round_.reset();
    local_cs_kills_ = 0;
    local_cs_deaths_ = 0;
    local_kill_streak_ = 0;
    loaded_entities_.clear();
    animated_studios_.clear();
    static_pickup_props_.clear();
    world_mdl_cache_.clear();
    dyn_tex_atlas_dirty_ = false;
    remote_player_mdl_loaded_ = false;
    full_world_indices_.clear();
    full_world_batches_.clear();
    full_world_batch_submodels_.clear();
    full_world_batch_base_tex_.clear();
    world_frame0_textures_.clear();
    world_alt_textures_.clear();
    world_sprite_textures_.clear();
    world_sprite_base_verts_.clear();
    world_sprite_batches_.clear();
    world_sprite_placement_to_quad_.clear();
    world_sprite_quad_active_.clear();
    world_pvs_ = {};
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    projectiles_.clear();
    beam_trails_.clear();
    explosions_.clear();
    weapons_.clear_active_satchels();
    chat_lines_.clear();
    clear_kill_feed();
    ct_spawns_.clear();
    t_spawns_.clear();
    mp_spawn_points_.clear();
    scoreboard_open_ = false;
    chat_input_open_ = false;
    hitmarker_timer_ = 0.0f;
    shake_timer_ = 0.0f;
    shake_amplitude_ = 0.0f;
    flash_blind_timer_ = 0.0f;
    flash_blind_max_ = 0.0f;
    spec_cam_active_ = false;
    buy_menu_open_ = false;
    team_menu_open_ = false;
    uploaded_vm_path_.clear();
    vm_cached_seq_ = ~0u;
    vm_cached_qframe_ = -1;
    drown_timer_ = 0.0f;
    pending_save_state_.clear();
    pending_save_map_.clear();
    rpg_laser_dot_visible_ = false;
    pending_changelevel_.clear();
    pending_transition_ = {};
    external_changelevel_request_.clear();
    last_auto_loaded_server_map_.clear();
    buy_menu_open_ = false;
    team_menu_open_ = false;
    player_dead_ = false;
    cs_spectating_ = false;
    flashlight_on_ = false;
    flash_rgba_[3] = 0.0f;
    world_info_ = {};
    has_world_ = false;
    if (device_) {
        device_->update_dynamic_entities({});
        device_->update_decals({});
    }
    core::log_info("Engine", "Unloaded world and returned to main menu.");
}


} // namespace gsr::runtime

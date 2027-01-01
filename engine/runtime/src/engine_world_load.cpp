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

namespace {

// `origin` itself, or a place close to it where a player is not stuck.
std::optional<Vec3> free_place_near(const physics::BspCollisionWorld& collision, Vec3 origin, u32 hull) {
    static constexpr Vec3 kOffsets[] = {
        {0.0f, 0.0f, 0.0f},
        {8.0f, 0.0f, 0.0f}, {-8.0f, 0.0f, 0.0f}, {0.0f, 8.0f, 0.0f}, {0.0f, -8.0f, 0.0f},
        {0.0f, 0.0f, 12.0f}, {0.0f, 0.0f, 24.0f}, {0.0f, 0.0f, 36.0f}, {0.0f, 0.0f, 48.0f},
        {24.0f, 0.0f, 8.0f}, {-24.0f, 0.0f, 8.0f}, {0.0f, 24.0f, 8.0f}, {0.0f, -24.0f, 8.0f},
        {36.0f, 0.0f, 12.0f}, {-36.0f, 0.0f, 12.0f}, {0.0f, 36.0f, 12.0f}, {0.0f, -36.0f, 12.0f}
    };
    for (const Vec3& offset : kOffsets) {
        const Vec3 at = math::add(origin, offset);
        const auto tr = collision.trace_hull(at, at, hull);
        if (!tr.start_solid && !tr.all_solid) return at;
    }
    return std::nullopt;
}

} // namespace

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
    cs_match_.clear_posed_hitboxes();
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
    for (const auto& zp : extra_hd_packs_) {
        (void)vfs_.mount_zip(zp, 200);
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
    import_legacy_goldsrc_cfg_if_needed();

    core::log_info("Engine", "Mounted game folder: " + resolved.string() +
                                 " [Mod=" + mod_manifest_.game_title +
                                 ", maps=" + std::to_string(discovered_maps_.size()) +
                                 ", mod_weapons=" + std::to_string(mod_arsenal_.catalog().size()) + "]");
    return static_cast<u32>(discovered_maps_.size());
}

bool Engine::mount_hd_pack(const std::filesystem::path& zip_path) {
    if (zip_path.empty()) return false;
    if (!vfs_.mount_zip(zip_path, 200)) {
        return false;
    }
    if (std::find(extra_hd_packs_.begin(), extra_hd_packs_.end(), zip_path) == extra_hd_packs_.end()) {
        extra_hd_packs_.push_back(zip_path);
    }
    core::log_info("HDPack", "Mounted HD texture pack: " + zip_path.string());
    return true;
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

    leave_server_of_others();
    if (auto c0 = find_map("c0a0")) return load_bsp_file(*c0);
    if (auto c1 = find_map("c1a0")) return load_bsp_file(*c1);
    if (!discovered_maps_.empty()) return load_bsp_file(discovered_maps_.front());
    return Error{"No Half-Life maps found — select your /valve/ game folder first"};
}

Result<LoadedWorldInfo> Engine::start_hazard_course() {
    for (const auto& p : discovered_maps_) {
        if (formats::to_lower_ascii(p.filename().string()) == "t0a0.bsp") {
            leave_server_of_others();
            return load_bsp_file(p);
        }
    }
    return Error{"Hazard Course (t0a0.bsp) not found in /valve/maps/"};
}


Result<LoadedWorldInfo> Engine::load_bsp_file(const std::filesystem::path& bsp_path) {
    auto bytes_res = read_host_file(bsp_path);
    if (!bytes_res) {
        // Fallback: check case-insensitive VFS / pak0.pak for "maps/<filename>[.bsp]"
        std::string fname = formats::to_lower_ascii(bsp_path.filename().string());
        if (!fname.empty() && !fname.ends_with(".bsp")) {
            fname += ".bsp";
        }
        const std::string vkey = "maps/" + fname;
        auto vres = vfs_.read_file(vkey);
        if (!vres) {
            return bytes_res.error();
        }
        return load_bsp_memory(vres.value(), active_asset_dirs_, fname);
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
    const std::string base = skyname.empty() ? "desert" : formats::to_lower_ascii(skyname);

    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        mem_assets = registered_assets_;
    }

    std::array<formats::TgaImage, 6> faces{};
    bool loaded_all = true;
    for (std::size_t i = 0; i < 6; ++i) {
        const std::string rel = "gfx/env/" + base + formats::kSkyFaceSuffixes[i] + ".tga";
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
        formats::arrange_sky_faces(faces);
        core::log_info("Skybox", "Loaded 6-sided GoldSrc TGA skybox: gfx/env/" + base + "*.tga");
    }

    std::array<rhi::WorldTextureData, 6> upload_faces{};
    for (std::size_t i = 0; i < 6; ++i) {
        upload_faces[i] = rhi::WorldTextureData{faces[i].width, faces[i].height, faces[i].rgba8};
    }
    (void)device_->upload_skybox(upload_faces);
    return loaded_all;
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
    // Companions come along from another map, or were here when the game was saved
    std::vector<formats::BspEntityData> next_companions;
    if (pending_transition_.active) next_companions = world::arriving_companions(pending_transition_.req, mesh);
    else if (formats::to_lower_ascii(pending_save_map_) == formats::to_lower_ascii(map_label)) next_companions = world::read_companions(pending_save_state_);
    world::add_companions(mesh, next_companions);
    if (console_.get_bool("r_hd_textures", true)) {
        (void)apply_hd_world_texture_overrides(vfs_, mesh.textures);
    }
    std::vector<MapDecal> next_map_decals = place_map_decals(mesh, wad_search_dirs);
    std::array<f32, 64> initial_styles_64{};
    for (u32 s = 0u; s < 64u; ++s) {
        initial_styles_64[s] = formats::evaluate_goldsrc_lightstyle_scale(
            formats::default_goldsrc_lightstyle_pattern(s), 0.0f
        );
    }
    auto sample_mesh_lm_packed = [&](Vec3 pos_g) -> Vec2 {
        if (!mesh.has_lighting_data || mesh.raw_lighting_lump.empty()) {
            return {0.0f, 0.0f};
        }
        const auto smp = formats::sample_bsp30_light_point_goldsrc(
            mesh,
            {pos_g.x, pos_g.y, pos_g.z + 16.0f},
            initial_styles_64
        );
        if (!smp.hit_floor) {
            return rhi::pack_studio_ambient_rgb({0.82f, 0.82f, 0.82f});
        }
        return rhi::pack_studio_ambient_rgb({
            std::clamp(std::max(smp.ambient_rgb.x, 0.10f), 0.0f, 1.0f),
            std::clamp(std::max(smp.ambient_rgb.y, 0.10f), 0.0f, 1.0f),
            std::clamp(std::max(smp.ambient_rgb.z, 0.10f), 0.0f, 1.0f)
        });
    };

    physics::BspCollisionWorld next_collision;
    auto col_res = next_collision.load_from_bsp30(bsp_bytes);
    const bool has_collision = col_res && col_res.value();

    // Load animated MDL v10 studio props (with sibling *T.mdl skin fallback!)
    std::vector<AnimatedStudioInstance> next_studios;
    std::unordered_map<std::string, std::shared_ptr<const formats::Mdl10Model>> mdl_cache;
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
            if (console_.get_bool("r_hd_textures", true)) {
                (void)apply_hd_mdl_texture_overrides(vfs_, key, parsed.value());
            }
            it = mdl_cache.emplace(key, std::make_shared<const formats::Mdl10Model>(std::move(parsed).value())).first;
        }

        const auto& mdl = *it->second;
        const u32 tex_base = get_mdl_tex_base(key, mdl);

        AnimatedStudioInstance inst{};
        inst.model = it->second;
        inst.origin_yup = prop.origin_yup;
        inst.yaw_radians = prop.yaw_radians;
        inst.vertex_offset = static_cast<u32>(mesh.vertices.size());

        const Vec2 prop_lm = sample_mesh_lm_packed(physics::BspCollisionWorld::yup_to_goldsrc(prop.origin_yup));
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
                {rx, ry, rz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {prop_lm.x, prop_lm.y}, 5.0f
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
        const auto crate_item = world::crate_item_of(ent, mesh); // Built here too, and hidden until the crate breaks
        const std::string cls = crate_item ? crate_item->classname : ent.classname;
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
        else if (cls == "ammo_9mmar" || cls == "ammo_mp5clip" || cls == "ammo_9mmarclip") { mdl_rel = "models/w_9mmarclip.mdl"; fallback_cat = 3; }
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
        else if (cls == "env_beverage") { mdl_rel = "models/can.mdl"; fallback_cat = 0; }
        else if (cls == "weaponbox") { mdl_rel = "models/w_weaponbox.mdl"; fallback_cat = 3; }
        if (mdl_rel == nullptr) continue;

        Vec3 org_g{};
        if (crate_item) {
            org_g = crate_item->origin_goldsrc;
        } else {
            const auto org_it = ent.kv.find("origin");
            if (org_it == ent.kv.end()) continue;
            std::istringstream iss(org_it->second);
            if (!(iss >> org_g.x >> org_g.y >> org_g.z)) continue;
        }
        if (has_collision && !crate_item && cls != "env_beverage") {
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
            auto mdl_bytes = load_asset_bytes(key, wad_search_dirs, mem_assets, &vfs_);
            const bool tripmine = !mdl_bytes && key == "models/w_tripmine.mdl";
            if (tripmine) mdl_bytes = load_asset_bytes("models/v_tripmine.mdl", wad_search_dirs, mem_assets, &vfs_);
            if (mdl_bytes) {
                std::vector<u8> tex_mdl_bytes;
                if (key.size() > 4) {
                    for (const char* t_suf : {"t.mdl", "T.mdl", "01.mdl"}) {
                        const std::string t_key = key.substr(0, key.size() - 4) + t_suf;
                        if (auto tb = load_asset_bytes(t_key, wad_search_dirs, mem_assets, &vfs_); tb) {
                            tex_mdl_bytes = std::move(*tb);
                            break;
                        }
                    }
                }
                if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
                    parsed && !parsed.value().indices.empty()) {
                    if (console_.get_bool("r_hd_textures", true)) {
                        (void)apply_hd_mdl_texture_overrides(vfs_, key, parsed.value());
                    }
                    if (tripmine) (void)world::make_tripmine_world_model(parsed.value(), "ground");
                    mit = mdl_cache.emplace(key, std::make_shared<const formats::Mdl10Model>(std::move(parsed).value())).first;
                }
            }
        }

        if (mit != mdl_cache.end()) {
            const auto& mdl = *mit->second;
            const u32 tex_base = get_mdl_tex_base(key, mdl);
            f32 mdl_min_y = 0.0f;
            if (!mdl.vertices.empty()) {
                mdl_min_y = mdl.vertices[0].pos[1];
                for (const auto& v : mdl.vertices) {
                    if (v.pos[1] < mdl_min_y) mdl_min_y = v.pos[1];
                }
            }
            const f32 base_y = (mdl_min_y < 0.0f) ? (org_yup.y - mdl_min_y) : org_yup.y;
            const Vec2 pk_lm = sample_mesh_lm_packed(org_g);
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
                    {rx, ry, rz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {pk_lm.x, pk_lm.y}, 5.0f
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
    load_surface_materials();
    next_world_sim.load_from_world(
        mesh,
        is_dm_map,
        console_.get_bool("mp_allowmonsters", false),
        /*defer_auto_triggers=*/pending_transition_.active
    );
    if (has_collision) {
        next_world_sim.ground_entities(next_collision);
    }
    next_world_sim.evaluate_lightstyle_scales_64(0.0f, initial_styles_64);
    if (mesh.has_lighting_data && !mesh.face_light_records.empty()) {
        (void)formats::restage_bsp30_dynamic_lightmaps(mesh, initial_styles_64, false);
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
        Vec3 org_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc);

        AnimatedStudioInstance inst{};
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
                    if (console_.get_bool("r_hd_textures", true)) {
                        (void)apply_hd_mdl_texture_overrides(vfs_, mdl_key, parsed.value());
                    }
                    if (npc.kind == world::NpcKind::Tripmine) (void)world::make_tripmine_world_model(parsed.value(), "world");
                    npc_mit = mdl_cache.emplace(npc_cache_key, std::make_shared<const formats::Mdl10Model>(std::move(parsed).value())).first;
                }
            }
        }
        if (npc_mit != mdl_cache.end()) {
            inst.model = npc_mit->second;
            const NpcPace pace = npc_pace_of(*inst.model);
            next_world_sim.set_npc_pace(npc.id, pace.walk, pace.run);
            org_yup.y += npc.model_offset_z;
            const u32 tex_base = get_mdl_tex_base(mdl_key, *inst.model);
            const f32 cy = std::cos(inst.yaw_radians);
            const f32 sy = std::sin(inst.yaw_radians);
            for (const auto& v : inst.model->vertices) {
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
            const bool body_changes = npc.classname == "monster_barney" && !inst.model->all_submodel_batches.empty(); // He draws his pistol
            if (body_changes) {
                inst.changing_body = npc.body;
                inst.hidden_part_vertices = formats::hidden_mdl10_body_vertices(*inst.model, npc.body);
            }
            for (const auto& mb : body_changes ? inst.model->all_submodel_batches : inst.model->batches) {
                const u32 batch_first_world = static_cast<u32>(mesh.indices.size());
                const u32 batch_first_local = static_cast<u32>(inst.indices.size());
                for (u32 k = 0; k < mb.index_count; ++k) {
                    const u32 idx = inst.vertex_offset + inst.model->indices[mb.first_index + k];
                    mesh.indices.push_back(idx);
                    inst.indices.push_back(idx);
                }
                const u32 t_idx = tex_base + mb.texture_index;
                const bool masked = (mb.texture_index < inst.model->textures.size()) &&
                                    inst.model->textures[mb.texture_index].alpha_masked;
                const u8 npc_blend = (npc.rendermode == 1u || npc.rendermode == 2u) ? 1u
                                   : ((npc.rendermode == 3u || npc.rendermode == 5u) ? 2u
                                      : ((npc.renderfx != 0u && npc.renderfx != 14u) ? 1u : 0u));
                const f32 npc_alpha = (npc.rendermode != 0u || npc_blend != 0u)
                    ? std::clamp(static_cast<f32>(npc.renderamt) / 255.0f, 0.0f, 1.0f)
                    : 1.0f;
                const bool eff_masked = masked || (npc.rendermode == 4u);
                mesh.batches.push_back(formats::BspDrawBatch{
                    t_idx, batch_first_world, mb.index_count, eff_masked, false,
                    npc_blend, npc_alpha, org_yup, 0u, npc.rendermode, npc.renderfx, npc.render_color
                });
                inst.batches.push_back(rhi::WorldBatchData{
                    t_idx, batch_first_local, mb.index_count, false,
                    npc_blend, npc_alpha, org_yup, eff_masked, npc.rendermode, npc.renderfx, npc.render_color
                });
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
            inst.fallback_height = hh;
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
            inst.origin_yup = org_yup;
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
            b.texture_index, b.first_index, b.index_count, b.is_sky, b.blend_mode, b.alpha, b.center_yup,
            b.alpha_masked, b.render_mode, b.render_fx, b.render_color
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
    map_decals_ = std::move(next_map_decals);
    build_and_upload_rt_world_scene(mesh, wad_search_dirs, map_label);
    full_world_indices_ = std::move(next_world_indices);
    full_world_batches_ = std::move(next_world_batches);
    full_world_batch_submodels_ = std::move(next_world_batch_submodels);
    full_world_batch_base_tex_ = std::move(next_world_batch_base_tex);
    world_frame0_textures_ = std::move(mesh.frame0_texture_indices);
    world_alt_textures_ = std::move(mesh.alt_texture_indices);
    world_texture_anims_ = mesh.texture_anims;
    world_has_animated_textures_ = false;
    for (const auto& ta : world_texture_anims_) {
        if (!ta.is_random_tiled && (ta.primary_frames.size() > 1u || ta.alt_frames.size() > 1u)) {
            world_has_animated_textures_ = true;
            break;
        }
    }
    active_world_light_mesh_ = {};
    active_world_light_mesh_.lightmap_width = mesh.lightmap_width;
    active_world_light_mesh_.lightmap_height = mesh.lightmap_height;
    active_world_light_mesh_.lightmap_rgba8 = std::move(mesh.lightmap_rgba8);
    active_world_light_mesh_.has_lighting_data = mesh.has_lighting_data;
    active_world_light_mesh_.raw_lighting_lump = std::move(mesh.raw_lighting_lump);
    active_world_light_mesh_.face_light_records = std::move(mesh.face_light_records);
    active_lightstyles_64_ = initial_styles_64;
    prev_lightstyles_64_ = initial_styles_64;
    lightstyles_initialized_ = true;
    pending_changelevel_.clear();

    world_pvs_ = std::move(mesh.pvs);
    last_pvs_leaf_ = -1;
    last_pvs_anim_tick_ = -1;
    last_pvs_enabled_ = console_.get_bool("r_pvs", true);
    if (!wad_search_dirs.empty()) {
        active_asset_dirs_ = wad_search_dirs;
    }

    const bool custom_sky = load_and_upload_skybox(mesh.skyname, wad_search_dirs);
    const bool is_tc = (map_label == "gsr_testchamber.bsp");
    const u32 sprite_cnt = load_and_upload_sprites(mesh.sprites, wad_search_dirs, is_tc);

    const f32 gravity_before = player_.gravity_scale();
    player_.spawn_at_yup(mesh.spawn_position, mesh.spawn_yaw_radians);
    player_.set_noclip(!has_collision);
    projectiles_.clear();
    beam_trails_.clear();
    explosions_.clear();
    cs_match_.clear_posed_hitboxes();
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
        player_.set_has_longjump(formats::to_lower_ascii(map_label).starts_with("c4a")); // Nobody gets to Xen without it
    } else {
        player_.set_gravity_scale(gravity_before); // Xen has its zone only at the start
    }
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    upload_active_viewmodel();

    screen_titles_.clear();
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
    companions_ = std::move(next_companions);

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
    world_sim_.settle_bodies(collision_);

    // Apply seamless Half-Life landmark & tram transition if triggered via trigger_changelevel
    bool landmark_applied = false;
    if (is_transition) {
        world_sim_.set_player_has_suit(has_suit_);
        const PendingTransition tr = pending_transition_;
        Vec3 new_player_origin_g{};
        if (world_sim_.apply_landmark_transition(tr.req, new_player_origin_g)) {
            landmark_applied = true;
            // Refresh dynamic solids AFTER apply_landmark_transition so destination elevators/trams
            // are at their transitioned positions before checking hull clearance (#49)!
            collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
            if (collision_.valid()) {
                new_player_origin_g = free_place_near(collision_, new_player_origin_g, tr.crouching ? 3u : 1u)
                    .value_or(physics::BspCollisionWorld::yup_to_goldsrc(mesh.spawn_position));
            }
            player_.restore_state_goldsrc(new_player_origin_g, tr.player_vel_g, tr.noclip, tr.crouching);
            if (tr.req.has_tram) player_.ride(world_sim_.entity_id_by_targetname(tr.req.tram_targetname), {});
            world_info_.spawn_position = player_.eye_position_yup();
            world_info_.spawn_yaw_radians = tr.yaw_rad;
            trigger_screen_flash(0.0f, 0.0f, 0.0f, 0.30f);
        }
        collision_.set_water_volumes(world_sim_.water_volumes());
        // Always refresh solids and dirty brush slices after transition globals + deferred trigger_auto run.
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
                upload_world_vertex_slice_tracked(slice.first_vertex, scratch_gpu_verts_);
            }
        }
    }

    // Some maps that are normally entered from another one start inside a crate (`c1a2d`)
    if (!landmark_applied && collision_.valid() && !is_dm_map) {
        const Vec3 start = player_.origin_goldsrc();
        player_.translate_goldsrc(math::sub(free_place_near(collision_, start, 1u).value_or(start), start));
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

    // Load /valve/sound/sentences.txt (rich GoldSrc VOX modifiers, pitch/vol/start/end & pauses)
    sentence_queue_.clear();
    sentence_wait_timer_ = 0.0f;
    last_env_room_type_ = 0xFFu;
    cancel_fastswitch_preview();
    if (!sentences_loaded_) {
        if (auto sraw = load_asset_bytes("sound/sentences.txt", wad_search_dirs, mem_assets, &vfs_); sraw) {
            load_sentences_from_text(
                std::string_view(reinterpret_cast<const char*>(sraw->data()), sraw->size())
            );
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
            desc.loop = audio_.clip_repeats(amb.sound_path);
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
        if (npc.classname == "monster_scientist") preload_clip("scientist/heal1.wav");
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
    cs_match_.load_from_bsp_entities(loaded_entities_, mesh, mod_manifest_.kind == formats::ModKind::CounterStrike);
    if (has_collision) {
        cs_match_.build_nav_graph(collision_);
        world_sim_.set_nav_graph(&cs_match_.ai_nav_graph());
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
            std::string map_l = formats::to_lower_ascii(world_info_.map_name);
            if (const auto slash = map_l.find_last_of("/\\"); slash != std::string::npos) {
                map_l = map_l.substr(slash + 1u);
            }
            if (map_l.size() > 4u && map_l.substr(map_l.size() - 4u) == ".bsp") {
                map_l.resize(map_l.size() - 4u);
            }
            if (map_l == "t0a0" || map_l.rfind("c0a0", 0) == 0 ||
                map_l == "c1a0" || map_l == "c1a0a" || map_l == "c1a0b" || map_l == "c1a0d") {
                has_suit_ = false;
                suit_f_ = 0.0f;
                hud_suit_ = 0;
                world_sim_.set_player_has_suit(false);
            } else {
                has_suit_ = true;
                world_sim_.set_player_has_suit(true);
            }
            upload_active_viewmodel();
        }
    } else {
        // Half-Life 1 Deathmatch: FFA bot mode with HL1 sounds & rotating DM spawnpoints
        // Bounty Coalition is strictly gated to Half-Life 1 (valve) Deathmatch (#32).
        cs_match_.set_deathmatch_mode(true);
        cs_match_.set_bounty_coalition_enabled(mod_manifest_.kind == formats::ModKind::HalfLife);
        const std::string map_l = formats::to_lower_ascii(world_info_.map_name);
        if (!is_transition) {
            has_suit_ = true;
            world_sim_.set_player_has_suit(true);
            if (map_l != "gsr_testchamber.bsp") {
                weapons_.reset_deathmatch_loadout();
                upload_active_viewmodel();
            }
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
            cs_match_.reset_bots_for_new_round(true, 800);
        }
    }

    if (!is_transition) {
        load_map_motd(world_info_.map_name);
        if (!motd_dialog_.lines.empty()) {
            motd_dialog_.visible = true;
        }
    }

    if (bsp_bytes.size() <= net::kMaxMapDownloadBytes) {
        loaded_map_bsp_bytes_.assign(bsp_bytes.begin(), bsp_bytes.end());
    } else {
        loaded_map_bsp_bytes_.clear();
    }
    if (net_server_.is_running()) {
        net_server_.set_map_binary(loaded_map_bsp_bytes_);
        net_server_.set_allow_download(console_.get_bool("sv_allowdownload", true));
        net_server_.set_download_url(console_.get_string("sv_downloadurl", ""));
        std::vector<Vec3> sites_g;
        for (const auto& bs : cs_match_.bomb_sites()) sites_g.push_back(bs.center_g);
        net_server_.set_bombsite_centers(std::move(sites_g));
        net_server_.set_map_info(world_info_.map_name, world_info_.spawn_position, world_info_.spawn_yaw_radians);
        net_server_.set_spawn_points(mp_spawn_points_);
        tell_server_about_items();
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

} // namespace gsr::runtime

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

void Engine::update_pvs_if_needed(Vec3 camera_yup, f32 time_seconds) {
    if (!has_world_ || !device_) {
        return;
    }

    const i32 anim_tick = world_has_animated_textures_
        ? static_cast<i32>(std::floor(std::max(0.0f, std::isfinite(time_seconds) ? time_seconds : 0.0f) * 5.0f))
        : 0;

    if (!world_pvs_.valid()) {
        if (world_has_animated_textures_ && anim_tick != last_pvs_anim_tick_) {
            last_pvs_anim_tick_ = anim_tick;
            for (std::size_t bi = 0; bi < full_world_batches_.size() && bi < full_world_batch_base_tex_.size(); ++bi) {
                const u32 base_t = full_world_batch_base_tex_[bi];
                const u32 sub_idx = (bi < full_world_batch_submodels_.size()) ? full_world_batch_submodels_[bi] : 0u;
                u8 toggle = 0u;
                if (sub_idx > 0u) {
                    const auto fit = world_pvs_.submodel_tex_frames.find(sub_idx);
                    if (fit != world_pvs_.submodel_tex_frames.end()) toggle = fit->second;
                }
                if (base_t < world_texture_anims_.size() && !world_texture_anims_[base_t].is_random_tiled) {
                    full_world_batches_[bi].texture_index = formats::resolve_bsp30_animated_texture(
                        world_texture_anims_, base_t, time_seconds, toggle, 0u
                    );
                }
            }
            device_->update_world_indices(full_world_indices_, full_world_batches_);
        }
        return;
    }

    const bool pvs_on = console_.get_bool("r_pvs", true) && (console_.get_int("bot_pip", 0) <= 0 || cs_match_.bots().empty());
    const i32 leaf = pvs_on ? world_pvs_.find_leaf_yup(camera_yup) : 0;

    if (pvs_on == last_pvs_enabled_ && leaf == last_pvs_leaf_ && anim_tick == last_pvs_anim_tick_) {
        return;
    }
    last_pvs_enabled_ = pvs_on;
    last_pvs_leaf_ = leaf;
    last_pvs_anim_tick_ = anim_tick;

    if (!pvs_on || leaf <= 0) {
        if (world_has_animated_textures_) {
            for (std::size_t bi = 0; bi < full_world_batches_.size() && bi < full_world_batch_base_tex_.size(); ++bi) {
                const u32 base_t = full_world_batch_base_tex_[bi];
                const u32 sub_idx = (bi < full_world_batch_submodels_.size()) ? full_world_batch_submodels_[bi] : 0u;
                u8 toggle = 0u;
                if (sub_idx > 0u) {
                    const auto fit = world_pvs_.submodel_tex_frames.find(sub_idx);
                    if (fit != world_pvs_.submodel_tex_frames.end()) toggle = fit->second;
                }
                if (base_t < world_texture_anims_.size() && !world_texture_anims_[base_t].is_random_tiled) {
                    full_world_batches_[bi].texture_index = formats::resolve_bsp30_animated_texture(
                        world_texture_anims_, base_t, time_seconds, toggle, 0u
                    );
                }
            }
        }
        device_->update_world_indices(full_world_indices_, full_world_batches_);
        return;
    }

    scratch_pvs_indices_.clear();
    scratch_pvs_bsp_batches_.clear();
    if (!world_pvs_.build_visible_geometry(leaf, scratch_pvs_indices_, scratch_pvs_bsp_batches_, time_seconds)) {
        device_->update_world_indices(full_world_indices_, full_world_batches_);
        return;
    }

    scratch_pvs_gpu_batches_.clear();
    scratch_pvs_gpu_batches_.reserve(scratch_pvs_bsp_batches_.size() + animated_studios_.size() * 2u);
    for (const auto& b : scratch_pvs_bsp_batches_) {
        scratch_pvs_gpu_batches_.push_back(rhi::WorldBatchData{
            b.texture_index, b.first_index, b.index_count, b.is_sky, b.blend_mode, b.alpha, b.center_yup,
            b.alpha_masked, b.render_mode, b.render_fx, b.render_color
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
                sb.texture_index, first, sb.index_count, false, sb.blend_mode, sb.alpha, inst.origin_yup,
                sb.alpha_masked, sb.render_mode, sb.render_fx, sb.render_color
            });
        }
    }

    // The visible part above holds only the faces of the map, so its decals follow here
    for (const auto& decal : map_decals_) {
        if (!decal.shown || decal.batch_index >= full_world_batches_.size()) continue;
        rhi::WorldBatchData batch = full_world_batches_[decal.batch_index];
        const auto from = full_world_indices_.begin() + batch.first_index;
        batch.first_index = static_cast<u32>(scratch_pvs_indices_.size());
        scratch_pvs_indices_.insert(scratch_pvs_indices_.end(), from, from + batch.index_count);
        scratch_pvs_gpu_batches_.push_back(batch);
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
                sb.texture_index, first, sb.index_count, false, sb.blend_mode, sb.alpha, sb.center_yup,
                sb.alpha_masked, sb.render_mode, sb.render_fx, sb.render_color
            });
        }
    }

    device_->update_world_indices(scratch_pvs_indices_, scratch_pvs_gpu_batches_);
}

void Engine::update_animated_studios(const rhi::FrameInput& cam) {
    if (!has_world_ || !device_ || animated_studios_.empty()) {
        return;
    }

    const f32 time_seconds = cam.time_seconds;
    const f32 cam_cy = std::cos(cam.camera_yaw);
    const f32 cam_sy = std::sin(cam.camera_yaw);
    const f32 cam_cp = std::cos(cam.camera_pitch);
    const f32 cam_sp = std::sin(cam.camera_pitch);
    const Vec3 cam_right_y{cam_cy, 0.0f, cam_sy};
    const Vec3 cam_up_y{-cam_sy * cam_sp, cam_cp, cam_cy * cam_sp};
    bool any_npc_render_dirty = false;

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
        f32 fallback_scale = 1.0f; // The box of an NPC that has no model shrinks with it

        bool npc_visible = true;
        if (inst.npc_id >= 0) {
            for (const auto& npc : npcs) {
                if (npc.id != inst.npc_id) continue;
                npc_visible = npc.visible;
                inst.origin_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc);
                if (inst.fallback_local_verts.empty()) inst.origin_yup.y += npc.model_offset_z;
                inst.yaw_radians = npc.yaw_radians;
                const u8 want_blend = (npc.rendermode == 1u || npc.rendermode == 2u) ? 1u
                                    : ((npc.rendermode == 3u || npc.rendermode == 5u) ? 2u
                                       : ((npc.renderfx != 0u && npc.renderfx != 14u) ? 1u : 0u));
                const f32 want_alpha = (npc.rendermode != 0u || want_blend != 0u)
                    ? std::clamp(static_cast<f32>(npc.renderamt) / 255.0f, 0.0f, 1.0f)
                    : 1.0f;
                for (auto& sb : inst.batches) {
                    if (sb.blend_mode != want_blend ||
                        sb.render_mode != npc.rendermode ||
                        sb.render_fx != npc.renderfx ||
                        std::abs(sb.alpha - want_alpha) > 1e-3f ||
                        std::abs(sb.render_color.x - npc.render_color.x) > 1e-3f ||
                        std::abs(sb.render_color.y - npc.render_color.y) > 1e-3f ||
                        std::abs(sb.render_color.z - npc.render_color.z) > 1e-3f) {
                        sb.blend_mode = want_blend;
                        sb.render_mode = npc.rendermode;
                        sb.render_fx = npc.renderfx;
                        sb.alpha = want_alpha;
                        sb.render_color = npc.render_color;
                        any_npc_render_dirty = true;
                    }
                    sb.center_yup = inst.origin_yup;
                }
                if (inst.changing_body >= 0 && inst.changing_body != npc.body) {
                    inst.changing_body = npc.body;
                    inst.hidden_part_vertices = formats::hidden_mdl10_body_vertices(*inst.model, npc.body);
                }
                npc_dead = !npc.alive;
                fallback_scale = std::max(16.0f, npc.height) / inst.fallback_height;
                pose_time = (npc.playing_script || npc.kind == world::NpcKind::Tentacle) ? npc.sequence_time : npc.anim_time;
                if (!inst.model->sequences.empty()) {
                    bool matched_script = false;
                    if (!npc.active_sequence_name.empty()) {
                        const std::string want = formats::to_lower_ascii(npc.active_sequence_name);
                        for (u32 si = 0; si < static_cast<u32>(inst.model->sequences.size()); ++si) {
                            if (!inst.model->sequences[si].has_anim_data) continue;
                            if (formats::to_lower_ascii(inst.model->sequences[si].name) == want) {
                                seq_idx = si;
                                matched_script = true;
                                break;
                            }
                        }
                        if (!matched_script) {
                            auto strip_underscores = [](std::string_view s) {
                                std::string r;
                                r.reserve(s.size());
                                for (char c : s) {
                                    if (c != '_' && c != '-') r.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                                }
                                return r;
                            };
                            const std::string want_norm = strip_underscores(want);
                            for (u32 si = 0; si < static_cast<u32>(inst.model->sequences.size()); ++si) {
                                if (!inst.model->sequences[si].has_anim_data) continue;
                                const std::string cand_norm = strip_underscores(inst.model->sequences[si].name);
                                if (!want_norm.empty() &&
                                    (cand_norm.find(want_norm) != std::string::npos || want_norm.find(cand_norm) != std::string::npos)) {
                                    seq_idx = si;
                                    matched_script = true;
                                    break;
                                }
                            }
                        }
                        if (matched_script && npc.playing_script) {
                            const auto& sq = inst.model->sequences[seq_idx];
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
                            seq_idx = find_seq(*inst.model, {"die", "death", "dead"}).value_or(0u);
                            const auto& sq = inst.model->sequences[seq_idx];
                            const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1)
                                ? static_cast<f32>(sq.num_frames - 1) / sq.fps
                                : 0.0f;
                            pose_time = std::min(npc.anim_time, dur);
                        } else if (npc.state == world::NpcState::Attack) {
                            seq_idx = find_seq(*inst.model, {"attack", "shoot", "bite", "jump", "claw", "zap"}).value_or(0u);
                        } else if (npc.state == world::NpcState::Chase) {
                            seq_idx = find_seq(*inst.model, {"run", "walk", "scurry"}).value_or(0u);
                        } else if (npc.classname == "cycler") {
                            seq_idx = 0u;
                        } else if (npc.moving) {
                            seq_idx = find_seq(*inst.model, {"walk", "run", "scurry", "limp"}).value_or(0u);
                        } else {
                            seq_idx = find_seq(*inst.model, {"idle", "stand"}).value_or(0u);
                        }
                    }
                }
                break;
            }
        }
        if (!npc_visible && inst.hidden) continue;
        inst.hidden = !npc_visible;
        if (!npc_visible) {
            if (!inst.model->sequences.empty()) {
                scratch_gpu_verts_.resize(inst.model->vertices.size());
            } else {
                scratch_gpu_verts_.resize(inst.fallback_local_verts.size());
            }
            for (auto& gv : scratch_gpu_verts_) {
                gv.pos[0] = 0.0f; gv.pos[1] = -99999.0f; gv.pos[2] = 0.0f;
            }
            upload_world_vertex_slice_tracked(inst.vertex_offset, scratch_gpu_verts_);
            continue;
        }

        const f32 cy = std::cos(inst.yaw_radians);
        const f32 sy = std::sin(inst.yaw_radians);
        const Vec2 amb_packed = sample_entity_ambient_packed(
            physics::BspCollisionWorld::yup_to_goldsrc(inst.origin_yup)
        );
        // Inverse-rotate camera right & up into model-local Y-up space for STUDIO_NF_CHROME UVs
        const Vec3 local_right{
            cam_right_y.x * cy - cam_right_y.z * sy,
            cam_right_y.y,
            cam_right_y.x * sy + cam_right_y.z * cy
        };
        const Vec3 local_up{
            cam_up_y.x * cy - cam_up_y.z * sy,
            cam_up_y.y,
            cam_up_y.x * sy + cam_up_y.z * cy
        };

        if (!inst.model->sequences.empty()) {
            if (!npc_dead && seq_idx < inst.model->sequences.size()) {
                const auto& sq = inst.model->sequences[seq_idx];
                const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1) ? static_cast<f32>(sq.num_frames) / sq.fps : 0.0f;
                if (dur > 1e-3f) pose_time = std::fmod(std::max(0.0f, pose_time), dur);
            }
            formats::evaluate_mdl10_pose(*inst.model, seq_idx, pose_time, scratch_pose_verts_);
            formats::apply_mdl10_viewer_chrome_uvs(*inst.model, local_right, local_up, scratch_pose_verts_);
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
                    {amb_packed.x, amb_packed.y},
                    5.0f
                };
            }
            for (const u32 v : inst.hidden_part_vertices) { // Triangles without a size are not drawn
                if (v >= scratch_gpu_verts_.size()) continue;
                scratch_gpu_verts_[v].pos[0] = inst.origin_yup.x;
                scratch_gpu_verts_[v].pos[1] = inst.origin_yup.y;
                scratch_gpu_verts_[v].pos[2] = inst.origin_yup.z;
            }
            upload_world_vertex_slice_tracked(inst.vertex_offset, scratch_gpu_verts_);
        } else if (!inst.fallback_local_verts.empty()) {
            scratch_gpu_verts_.resize(inst.fallback_local_verts.size());
            const f32 scale_y = npc_dead ? 0.18f : fallback_scale;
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
                    {amb_packed.x, amb_packed.y},
                    5.0f
                };
            }
            upload_world_vertex_slice_tracked(inst.vertex_offset, scratch_gpu_verts_);
        }
    }

    if (any_npc_render_dirty && world_pvs_.valid() && last_pvs_enabled_ && last_pvs_leaf_ > 0) {
        last_pvs_leaf_ = -999999;
        update_pvs_if_needed(cam.camera_position, cam.time_seconds);
    }
}


void Engine::refresh_mod_from_assets() {
    load_surface_materials();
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
    cs_match_.clear_posed_hitboxes();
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
        if (get_key_binding("z").empty()) bind_key("z", "radio1");
        if (get_key_binding("x").empty()) bind_key("x", "radio2");
        if (const std::string cb = get_key_binding("c"); cb.empty() || cb == "+duck") bind_key("c", "radio3");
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
        if (get_key_binding("z") == "radio1") (void)unbind_key("z");
        if (get_key_binding("x") == "radio2") (void)unbind_key("x");
        if (get_key_binding("c") == "radio3") bind_key("c", "+duck");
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
    if (device_) {
        device_->request_temporal_reset();
    }
    rt_tracked_world_slices_.clear();
    rt_dirty_world_slice_index_.clear();
    rt_dirty_world_slices_.clear();
    rt_dirty_world_prev_pos_.clear();
    rt_prev_dyn_entity_verts_.clear();
    rt_cur_dyn_entity_verts_.clear();
    rt_frame_dyn_prev_pos_.clear();
    rt_has_prev_camera_ = false;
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
    audio_.stop_music();
    audio_.set_room_type(0u);
    audio_.set_underwater_muffle(false);
    last_env_room_type_ = 0xFFu;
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
    map_decals_.clear();
    cs_match_.clear_posed_hitboxes();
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
    world_sprite_instances_.clear();
    scratch_world_sprite_verts_.clear();
    active_world_light_mesh_ = {};
    world_texture_anims_.clear();
    lightstyles_initialized_ = false;
    world_has_animated_textures_ = false;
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
    chat_line_ages_.clear();
    last_local_spray_time_s_ = -100.0;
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
    class_menu_open_ = false;
    radio_menu_page_ = 0;
    options_dialog_.visible = false;
    motd_dialog_.visible = false;
    motd_dialog_.lines.clear();
    cancel_fastswitch_preview();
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

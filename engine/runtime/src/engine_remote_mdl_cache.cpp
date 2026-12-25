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
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

std::vector<std::string> Engine::resolve_remote_player_model_candidates(
    bool is_cs_mode, net::TeamId team, u8 slot, std::string_view requested_model
) {
    static constexpr std::array<const char*, 4> kCsCtModels = {"urban", "gsg9", "sas", "gign"};
    static constexpr std::array<const char*, 4> kCsTModels  = {"terror", "leet", "arctic", "guerilla"};
    static constexpr std::array<const char*, 4> kHlModels   = {"gordon", "helmet", "barney", "gina"};

    std::vector<std::string> out;
    auto push_model = [&](std::string_view name) {
        if (name.empty()) return;
        std::string clean;
        clean.reserve(name.size());
        for (char c : name) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
                clean.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            }
        }
        if (clean.empty()) return;
        std::string path = "models/player/" + clean + "/" + clean + ".mdl";
        for (const auto& existing : out) {
            if (existing == path) return;
        }
        out.push_back(std::move(path));
    };

    const std::string req_lower = formats::to_lower_ascii(requested_model);
    if (is_cs_mode) {
        auto is_cs_model = [](std::string_view m) -> bool {
            return m == "urban" || m == "gsg9" || m == "sas" || m == "gign" ||
                   m == "terror" || m == "leet" || m == "arctic" || m == "guerilla" || m == "vip";
        };
        // Prefer team-appropriate CS 1.6 models; honor explicit CS model only if it belongs to CS 1.6
        const bool is_ct = (team == net::TeamId::Blue) || (team == net::TeamId::None && (slot % 2u == 0u));
        const auto& primary_pool = is_ct ? kCsCtModels : kCsTModels;
        const auto& secondary_pool = is_ct ? kCsTModels : kCsCtModels;
        if (is_cs_model(req_lower)) {
            const bool req_is_ct = (req_lower == "urban" || req_lower == "gsg9" || req_lower == "sas" || req_lower == "gign" || req_lower == "vip");
            if (team == net::TeamId::None || req_is_ct == is_ct) {
                push_model(req_lower);
            }
        }
        const std::size_t start_idx = static_cast<std::size_t>(slot % 4u);
        for (std::size_t k = 0; k < primary_pool.size(); ++k) {
            push_model(primary_pool[(start_idx + k) % primary_pool.size()]);
        }
        for (std::size_t k = 0; k < secondary_pool.size(); ++k) {
            push_model(secondary_pool[(start_idx + k) % secondary_pool.size()]);
        }
        out.emplace_back("models/player.mdl");
    } else {
        if (!req_lower.empty()) {
            push_model(req_lower);
        }
        const std::size_t start_idx = static_cast<std::size_t>(slot % kHlModels.size());
        for (std::size_t k = 0; k < kHlModels.size(); ++k) {
            push_model(kHlModels[(start_idx + k) % kHlModels.size()]);
        }
        out.emplace_back("models/player.mdl");
    }
    return out;
}

void Engine::ensure_remote_player_model_loaded() {
    if (!device_) return;
    {
        std::scoped_lock lock(asset_mutex_);
        if (!remote_player_mdl_dirty_) return;
        remote_player_mdl_dirty_ = false;
    }

    static constexpr std::array<const char*, 4> kPlayerModelPaths = {
        "models/player/gordon/gordon.mdl",
        "models/player/helmet/helmet.mdl",
        "models/player/barney/barney.mdl",
        "models/player.mdl"
    };
    for (const char* path : kPlayerModelPaths) {
        const std::string key = normalize_rel_key(path);
        if (auto bytes = read_registered_asset(key); bytes) {
            std::vector<u8> tex_bytes;
            if (key.size() > 4) {
                const std::string tkey = key.substr(0, key.size() - 4) + "t.mdl";
                if (auto tb = read_registered_asset(tkey); tb) {
                    tex_bytes = std::move(*tb);
                }
            }
            if (auto parsed = formats::parse_mdl10(bytes.value(), tex_bytes);
                parsed && !parsed.value().vertices.empty() && !parsed.value().indices.empty() &&
                !parsed.value().textures.empty()) {
                remote_player_mdl_ = std::move(parsed).value();
                if (console_.get_bool("r_hd_textures", true)) {
                    (void)apply_hd_mdl_texture_overrides(vfs_, key, remote_player_mdl_);
                }
                std::vector<rhi::WorldTextureData> texs;
                texs.reserve(remote_player_mdl_.textures.size());
                for (const auto& t : remote_player_mdl_.textures) {
                    texs.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
                }
                if (device_->upload_dynamic_entity_textures(texs)) {
                    remote_player_mdl_loaded_ = true;
                    dyn_tex_atlas_dirty_ = true;
                    core::log_info("PlayerModel", "Loaded authentic Half-Life player MDL: " + key);
                    return;
                }
            }
        }
    }
    remote_player_mdl_loaded_ = false;
}

Engine::MdlWeaponGrip Engine::classify_weapon_grip(
    std::string_view weapon_classname, std::string_view weapon_worldmodel
) noexcept {
    const std::string cls = formats::to_lower_ascii(weapon_classname);
    const std::string wm  = formats::to_lower_ascii(weapon_worldmodel);
    if (cls.empty() && wm.empty()) {
        return MdlWeaponGrip::Unarmed;
    }
    auto has_any = [&](std::initializer_list<std::string_view> tokens) -> bool {
        for (const auto tok : tokens) {
            if ((!cls.empty() && cls.find(tok) != std::string::npos) ||
                (!wm.empty() && wm.find(tok) != std::string::npos)) {
                return true;
            }
        }
        return false;
    };
    if (has_any({"crowbar", "knife", "wrench", "spanner"})) {
        return MdlWeaponGrip::Melee;
    }
    if (has_any({"c4", "backpack", "grenade", "hegrenade", "flashbang", "smokegrenade", "satchel", "tripmine", "snark", "squeak"})) {
        return MdlWeaponGrip::ThrowableOrC4;
    }
    if (has_any({"rpg", "gauss", "egon", "hornet", "hgun", "m249"})) {
        return MdlWeaponGrip::HeavyOrRpg;
    }
    if (has_any({"shotgun", "_m3", "weapon_m3", "xm1014"})) {
        return MdlWeaponGrip::Shotgun;
    }
    if (has_any({"crossbow", "awp", "scout", "g3sg1", "sg550"})) {
        return MdlWeaponGrip::SniperOrCrossbow;
    }
    if (has_any({"9mmhandgun", "glock", "usp", "deagle", "p228", "fiveseven", "elite", "357", "python", "eagle"})) {
        return MdlWeaponGrip::OneHanded;
    }
    return MdlWeaponGrip::RifleOrMp5;
}

const Engine::MdlGripSeqSet& Engine::weapon_pose(
    const CachedWorldMdl& mdl, std::string_view weapon_classname, std::string_view weapon_worldmodel
) noexcept {
    const i32 pose = world::player_pose_index(weapon_classname);
    if (pose >= 0) {
        if (const auto& set = mdl.pose_seqs[static_cast<std::size_t>(pose)]; set.has_value()) return *set;
    }
    return mdl.grip_seqs[static_cast<std::size_t>(classify_weapon_grip(weapon_classname, weapon_worldmodel))];
}

std::vector<std::string> Engine::resolve_held_weapon_model_candidates(
    std::string_view weapon_classname, std::string_view weapon_worldmodel
) {
    std::vector<std::string> out;
    auto push_unique = [&](std::string path) {
        if (path.empty()) return;
        for (char& ch : path) {
            if (ch == '\\') ch = '/';
            else ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        for (const auto& existing : out) {
            if (existing == path) return;
        }
        out.push_back(std::move(path));
    };

    const std::string cls = formats::to_lower_ascii(weapon_classname);
    // 1. Canonical GoldSrc third-person bone-merged p_*.mdl mappings (Half-Life 1 & Counter-Strike 1.6)
    if (cls == "weapon_crowbar") {
        push_unique("models/p_crowbar.mdl");
    } else if (cls == "weapon_knife") {
        push_unique("models/p_knife.mdl");
        push_unique("models/p_crowbar.mdl");
    } else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") {
        push_unique("models/p_9mmhandgun.mdl");
        push_unique("models/p_glock.mdl");
        push_unique("models/p_glock18.mdl");
    } else if (cls == "weapon_glock18") {
        push_unique("models/p_glock18.mdl");
        push_unique("models/p_9mmhandgun.mdl");
    } else if (cls == "weapon_usp") {
        push_unique("models/p_usp.mdl");
    } else if (cls == "weapon_deagle") {
        push_unique("models/p_deagle.mdl");
    } else if (cls == "weapon_p228") {
        push_unique("models/p_p228.mdl");
    } else if (cls == "weapon_fiveseven") {
        push_unique("models/p_fiveseven.mdl");
    } else if (cls == "weapon_elite") {
        push_unique("models/p_elite.mdl");
    } else if (cls == "weapon_357" || cls == "weapon_python") {
        push_unique("models/p_357.mdl");
    } else if (cls == "weapon_shotgun") {
        push_unique("models/p_shotgun.mdl");
    } else if (cls == "weapon_m3") {
        push_unique("models/p_m3.mdl");
    } else if (cls == "weapon_xm1014") {
        push_unique("models/p_xm1014.mdl");
    } else if (cls == "weapon_9mmar" || cls == "weapon_mp5") {
        push_unique("models/p_9mmar.mdl");
        push_unique("models/p_mp5.mdl");
    } else if (cls == "weapon_mp5navy") {
        push_unique("models/p_mp5.mdl");
        push_unique("models/p_9mmar.mdl");
    } else if (cls == "weapon_crossbow") {
        push_unique("models/p_crossbow.mdl");
    } else if (cls == "weapon_rpg") {
        push_unique("models/p_rpg.mdl");
    } else if (cls == "weapon_gauss") {
        push_unique("models/p_gauss.mdl");
    } else if (cls == "weapon_egon") {
        push_unique("models/p_egon.mdl");
    } else if (cls == "weapon_hornetgun") {
        push_unique("models/p_hgun.mdl");
    } else if (cls == "weapon_handgrenade") {
        push_unique("models/p_grenade.mdl");
    } else if (cls == "weapon_satchel") {
        push_unique("models/p_satchel.mdl");
    } else if (cls == "weapon_tripmine") {
        push_unique("models/p_tripmine.mdl");
    } else if (cls == "weapon_snark") {
        push_unique("models/p_squeak.mdl");
    } else if (cls == "weapon_c4") {
        push_unique("models/p_c4.mdl");
    } else if (cls.rfind("weapon_", 0) == 0 && cls.size() > 7u) {
        push_unique("models/p_" + cls.substr(7u) + ".mdl");
    }

    // 2. Derive models/p_<stem>.mdl from models/w_<stem>.mdl
    if (!weapon_worldmodel.empty()) {
        std::string wm = formats::to_lower_ascii(weapon_worldmodel);
        for (char& ch : wm) {
            if (ch == '\\') ch = '/';
        }
        const auto pos = wm.find("/w_");
        if (pos != std::string::npos) {
            std::string p_cand = wm;
            p_cand[pos + 1u] = 'p';
            push_unique(std::move(p_cand));
        } else if (wm.rfind("w_", 0) == 0) {
            push_unique("models/p_" + wm.substr(2u));
        }
    }

    // 3. Fallback to w_*.mdl worldmodels only when p_*.mdl is absent on disk
    if (!weapon_worldmodel.empty()) {
        push_unique(std::string(weapon_worldmodel));
    }
    if (cls == "weapon_crowbar") push_unique("models/w_crowbar.mdl");
    else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") push_unique("models/w_9mmhandgun.mdl");
    else if (cls == "weapon_357") push_unique("models/w_357.mdl");
    else if (cls == "weapon_shotgun") push_unique("models/w_shotgun.mdl");
    else if (cls == "weapon_9mmar") push_unique("models/w_9mmar.mdl");
    else if (cls == "weapon_crossbow") push_unique("models/w_crossbow.mdl");
    else if (cls == "weapon_rpg") push_unique("models/w_rpg.mdl");
    else if (cls == "weapon_gauss") push_unique("models/w_gauss.mdl");
    else if (cls == "weapon_egon") push_unique("models/w_egon.mdl");
    else if (cls == "weapon_hornetgun") push_unique("models/w_hgun.mdl");
    else if (cls == "weapon_handgrenade") push_unique("models/w_grenade.mdl");
    else if (cls == "weapon_satchel") push_unique("models/w_satchel.mdl");
    else if (cls == "weapon_tripmine") push_unique("models/w_tripmine.mdl");
    else if (cls == "weapon_snark") push_unique("models/w_sqknest.mdl");
    else if (cls == "weapon_c4") push_unique("models/w_c4.mdl");
    else if (cls.rfind("weapon_", 0) == 0 && cls.size() > 7u && cls != "weapon_knife") {
        push_unique("models/w_" + cls.substr(7u) + ".mdl");
    }

    return out;
}

const Engine::CachedWorldMdl* Engine::resolve_held_weapon_mdl(
    std::string_view weapon_classname, std::string_view weapon_worldmodel, bool& out_is_p_model
) {
    out_is_p_model = false;
    const auto candidates = resolve_held_weapon_model_candidates(weapon_classname, weapon_worldmodel);
    for (const auto& cand : candidates) {
        if (const CachedWorldMdl* wm = get_or_load_world_mdl(cand)) {
            out_is_p_model = (cand.find("/p_") != std::string::npos || cand.rfind("p_", 0) == 0);
            return wm;
        }
    }
    return nullptr;
}

const Engine::CachedWorldMdl* Engine::get_or_load_world_mdl(std::string_view rel_path) {
    if (rel_path.empty()) return nullptr;
    const std::string key = normalize_rel_key(rel_path);
    if (auto it = world_mdl_cache_.find(key); it != world_mdl_cache_.end()) {
        return it->second.valid ? &it->second : nullptr;
    }
    CachedWorldMdl entry{};
    auto bytes = read_registered_asset(key);
    const bool tripmine = !bytes && key == "models/w_tripmine.mdl";
    if (tripmine) bytes = read_registered_asset("models/v_tripmine.mdl");
    if (bytes) {
        std::vector<u8> t_bytes;
        std::vector<std::vector<u8>> seq_storage;
        std::vector<std::span<const u8>> seq_spans;
        if (key.size() > 4) {
            const std::string stem = key.substr(0, key.size() - 4);
            for (const char* tsuf : {"t.mdl", "T.mdl"}) {
                const std::string t_key = stem + tsuf;
                if (auto tb = read_registered_asset(t_key); tb) {
                    t_bytes = std::move(*tb);
                    break;
                }
            }
            for (int sg = 1; sg <= 8; ++sg) {
                const std::string sg_key = stem + (sg < 10 ? "0" : "") + std::to_string(sg) + ".mdl";
                if (auto sb = read_registered_asset(sg_key); sb) {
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
        if (auto parsed = formats::parse_mdl10(bytes.value(), t_bytes, seq_spans);
            parsed && !parsed.value().indices.empty()) {
            entry.model = std::move(parsed).value();
            if (tripmine) (void)world::make_tripmine_world_model(entry.model, "world");
            if (console_.get_bool("r_hd_textures", true)) {
                (void)apply_hd_mdl_texture_overrides(vfs_, key, entry.model);
            }
            f32 min_y = 0.0f;
            if (!entry.model.vertices.empty()) {
                min_y = entry.model.vertices[0].pos[1];
                for (const auto& v : entry.model.vertices) {
                    if (v.pos[1] < min_y) min_y = v.pos[1];
                }
            }
            entry.rest_min_y = min_y;

            auto find_seq = [&](std::initializer_list<std::string_view> hints, u32 fallback = 0u) -> u32 {
                const i32 found = formats::find_mdl_sequence(entry.model, hints);
                return (found >= 0) ? static_cast<u32>(found) : fallback;
            };

            entry.seq_idle        = find_seq({"look_idle", "idle1", "idle", "deep_idle", "ref_aim_mp5", "ref_aim_rifle"});
            entry.seq_walk        = find_seq({"walk", "walk2handed", "run", "idle1", "idle"}, entry.seq_idle);
            entry.seq_run         = find_seq({"run", "run2", "walk", "idle1"}, entry.seq_walk);
            entry.seq_crouch_idle = find_seq({"crouch_idle", "crouch_aim_mp5", "crouch_aim_rifle", "crouch_aim_onehanded", "crouch"}, entry.seq_idle);
            entry.seq_crouch_walk = find_seq({"crouch", "crawl", "crouch_walk", "crouch_run", "crouch_idle"}, entry.seq_crouch_idle);
            entry.seq_crouch      = entry.seq_crouch_idle;
            entry.seq_shoot       = find_seq({"ref_shoot_rifle", "ref_shoot_mp5", "ref_shoot_ak47", "ref_shoot_carbine", "ref_shoot_onehanded"}, entry.seq_idle);
            entry.seq_reload      = find_seq({"ref_reload_rifle", "ref_reload_mp5", "ref_reload_ak47", "ref_reload_carbine", "ref_reload_onehanded"}, entry.seq_idle);
            entry.seq_plant       = find_seq({"crouch_aim_c4", "crouch_shoot_c4", "ref_aim_c4", "crouch_idle"}, entry.seq_crouch_idle);
            entry.seq_dead        = find_seq({"die_simple", "die_backwards", "die_forwards", "death1", "death2", "death3", "head", "gutshot"}, entry.seq_idle);
            entry.seq_cower       = find_seq({"cower", "fear", "flinch", "crouch_idle", "crouch", "sit"}, entry.seq_crouch_idle);

            auto build_grip = [&](
                std::initializer_list<std::string_view> st_aim,
                std::initializer_list<std::string_view> st_shoot,
                std::initializer_list<std::string_view> st_reload,
                std::initializer_list<std::string_view> cr_aim,
                std::initializer_list<std::string_view> cr_shoot,
                std::initializer_list<std::string_view> cr_reload
            ) -> MdlGripSeqSet {
                MdlGripSeqSet gs{};
                gs.stand_aim     = find_seq(st_aim, entry.seq_idle);
                gs.stand_shoot   = find_seq(st_shoot, gs.stand_aim);
                gs.stand_reload  = find_seq(st_reload, gs.stand_aim);
                gs.crouch_aim    = find_seq(cr_aim, entry.seq_crouch_idle);
                gs.crouch_shoot  = find_seq(cr_shoot, gs.crouch_aim);
                gs.crouch_reload = find_seq(cr_reload, gs.crouch_aim);
                return gs;
            };

            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::Unarmed)] = MdlGripSeqSet{
                entry.seq_idle, entry.seq_idle, entry.seq_idle,
                entry.seq_crouch_idle, entry.seq_crouch_idle, entry.seq_crouch_idle
            };
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::Melee)] = build_grip(
                {"ref_aim_crowbar", "ref_aim_knife", "ref_aim_onehanded"},
                {"ref_shoot_crowbar", "ref_shoot_knife", "ref_shoot_onehanded"},
                {"ref_aim_crowbar", "ref_aim_knife"},
                {"crouch_aim_crowbar", "crouch_aim_knife", "crouch_aim_onehanded"},
                {"crouch_shoot_crowbar", "crouch_shoot_knife", "crouch_shoot_onehanded"},
                {"crouch_aim_crowbar", "crouch_aim_knife"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::OneHanded)] = build_grip(
                {"ref_aim_onehanded", "ref_aim_python", "ref_aim_dualpistols"},
                {"ref_shoot_onehanded", "ref_shoot_python", "ref_shoot_dualpistols"},
                {"ref_reload_onehanded", "ref_reload_python", "ref_reload_dualpistols", "ref_reload_mp5", "ref_reload_rifle"},
                {"crouch_aim_onehanded", "crouch_aim_python", "crouch_aim_dualpistols"},
                {"crouch_shoot_onehanded", "crouch_shoot_python", "crouch_shoot_dualpistols"},
                {"crouch_reload_onehanded", "ref_reload_onehanded", "crouch_aim_onehanded"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::Shotgun)] = build_grip(
                {"ref_aim_shotgun", "ref_aim_rifle", "ref_aim_mp5"},
                {"ref_shoot_shotgun", "ref_shoot_rifle", "ref_shoot_mp5"},
                {"ref_reload_shotgun", "ref_reload_rifle", "ref_reload_mp5"},
                {"crouch_aim_shotgun", "crouch_aim_rifle", "crouch_aim_mp5"},
                {"crouch_shoot_shotgun", "crouch_shoot_rifle", "crouch_shoot_mp5"},
                {"crouch_reload_shotgun", "ref_reload_shotgun", "crouch_aim_shotgun"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::RifleOrMp5)] = build_grip(
                {"ref_aim_mp5", "ref_aim_rifle", "ref_aim_ak47", "ref_aim_carbine"},
                {"ref_shoot_mp5", "ref_shoot_rifle", "ref_shoot_ak47", "ref_shoot_carbine"},
                {"ref_reload_mp5", "ref_reload_rifle", "ref_reload_ak47", "ref_reload_carbine"},
                {"crouch_aim_mp5", "crouch_aim_rifle", "crouch_aim_ak47", "crouch_aim_carbine"},
                {"crouch_shoot_mp5", "crouch_shoot_rifle", "crouch_shoot_ak47", "crouch_shoot_carbine"},
                {"crouch_reload_mp5", "crouch_reload_rifle", "ref_reload_mp5", "ref_reload_rifle"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::SniperOrCrossbow)] = build_grip(
                {"ref_aim_bow", "ref_aim_crossbow", "ref_aim_awp", "ref_aim_rifle", "ref_aim_mp5"},
                {"ref_shoot_bow", "ref_shoot_crossbow", "ref_shoot_awp", "ref_shoot_rifle", "ref_shoot_mp5"},
                {"ref_reload_bow", "ref_reload_crossbow", "ref_reload_awp", "ref_reload_rifle", "ref_reload_mp5"},
                {"crouch_aim_bow", "crouch_aim_crossbow", "crouch_aim_awp", "crouch_aim_rifle", "crouch_aim_mp5"},
                {"crouch_shoot_bow", "crouch_shoot_crossbow", "crouch_shoot_awp", "crouch_shoot_rifle", "crouch_shoot_mp5"},
                {"crouch_reload_bow", "crouch_reload_awp", "ref_reload_rifle"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::HeavyOrRpg)] = build_grip(
                {"ref_aim_rpg", "ref_aim_gauss", "ref_aim_egon", "ref_aim_m249", "ref_aim_mp5", "ref_aim_rifle"},
                {"ref_shoot_rpg", "ref_shoot_gauss", "ref_shoot_egon", "ref_shoot_m249", "ref_shoot_mp5", "ref_shoot_rifle"},
                {"ref_reload_rpg", "ref_reload_m249", "ref_reload_mp5", "ref_reload_rifle"},
                {"crouch_aim_rpg", "crouch_aim_gauss", "crouch_aim_egon", "crouch_aim_m249", "crouch_aim_mp5", "crouch_aim_rifle"},
                {"crouch_shoot_rpg", "crouch_shoot_gauss", "crouch_shoot_egon", "crouch_shoot_m249", "crouch_shoot_mp5", "crouch_shoot_rifle"},
                {"crouch_reload_rpg", "crouch_reload_m249", "ref_reload_rpg", "ref_reload_m249"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::ThrowableOrC4)] = build_grip(
                {"ref_aim_c4", "ref_aim_grenade", "ref_aim_squeak", "ref_aim_trip", "ref_aim_onehanded"},
                {"ref_shoot_c4", "ref_shoot_grenade", "ref_shoot_squeak", "ref_shoot_trip", "ref_shoot_onehanded"},
                {"ref_aim_c4", "ref_aim_grenade", "ref_aim_squeak"},
                {"crouch_aim_c4", "crouch_aim_grenade", "crouch_aim_squeak", "crouch_aim_trip", "crouch_aim_onehanded"},
                {"crouch_shoot_c4", "crouch_shoot_grenade", "crouch_shoot_squeak", "crouch_shoot_trip", "crouch_shoot_onehanded"},
                {"crouch_aim_c4", "crouch_aim_grenade"}
            );

            for (std::size_t pi = 0; pi < world::kPlayerPoses.size(); ++pi) {
                const std::string pose(world::kPlayerPoses[pi]);
                const i32 aim = formats::find_mdl_sequence(entry.model, {"ref_aim_" + pose});
                if (aim < 0) continue;
                MdlGripSeqSet gs{};
                gs.stand_aim     = static_cast<u32>(aim);
                gs.stand_shoot   = find_seq({"ref_shoot_" + pose}, gs.stand_aim);
                gs.stand_reload  = find_seq({"ref_reload_" + pose}, gs.stand_aim);
                gs.crouch_aim    = find_seq({"crouch_aim_" + pose}, entry.seq_crouch_idle);
                gs.crouch_shoot  = find_seq({"crouch_shoot_" + pose}, gs.crouch_aim);
                gs.crouch_reload = find_seq({"crouch_reload_" + pose}, gs.crouch_aim);
                entry.pose_seqs[pi] = gs;
            }

            entry.valid = true;
            dyn_tex_atlas_dirty_ = true;
        }
    }
    auto [it, _] = world_mdl_cache_.emplace(key, std::move(entry));
    return it->second.valid ? &it->second : nullptr;
}

void Engine::rebuild_dynamic_entity_texture_atlas() {
    if (!device_ || !dyn_tex_atlas_dirty_) return;
    dyn_tex_atlas_dirty_ = false;
    std::vector<rhi::WorldTextureData> all_tex;
    if (remote_player_mdl_loaded_) {
        for (const auto& t : remote_player_mdl_.textures) {
            all_tex.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
        }
    }
    for (auto& [k, entry] : world_mdl_cache_) {
        if (!entry.valid) continue;
        entry.tex_base = static_cast<u32>(all_tex.size());
        for (const auto& t : entry.model.textures) {
            all_tex.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
        }
    }
    if (!all_tex.empty()) {
        (void)device_->upload_dynamic_entity_textures(all_tex);
    }
}


} // namespace gsr::runtime

#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace gsr::world {

using namespace cs_detail;

// ============================================================================
// Lifecycle & Random Helpers
// ============================================================================

void CsMatchSystem::clear() {
    bomb_sites_.clear();
    rescue_zones_.clear();
    buy_zones_.clear();
    ct_spawns_.clear();
    t_spawns_.clear();
    extra_nav_seeds_.clear();
    nav_teleports_.clear();
    nav_platforms_.clear();
    last_nav_col_ = nullptr;
    path_solves_this_tick_ = 0u;
    path_solve_rr_cursor_ = 0u;
    in_step_bots_ = false;
    prev_bounty_active_ = false;
    prev_bounty_target_id_ = -1;
    dm_spawn_cursor_ = 0u;
    hostages_.clear();
    dropped_weapons_.clear();
    grenades_.clear();
    bots_.clear();
    settings_.bot_quota = 0;
    nav_nodes_.clear();
    ai_nav_graph_.clear();
    ai_squads_[0].reset();
    ai_squads_[1].reset();
    dm_pickups_.clear();
    dm_hazards_.clear();
    dm_item_tracker_.reset();
    dm_hazard_monitor_.reset();
    dm_satchel_traps_.clear();
    dm_projectiles_.clear();
    dm_beams_.clear();
    dm_chargers_.clear();
    dm_bunker_door_closed_ = false;
    player_frags_ = 0;
    player_kill_streak_ = 0;
    t_loss_streak_ = 0;
    ct_loss_streak_ = 0;
    deathmatch_ffa_ = false;
    ai_sim_time_s_ = 0.0f;
    ai_tick_frame_ = 0u;
    nav_build_attempted_ = false;
    radio_cooldown_s_ = {{0.0f, 0.0f, 0.0f}};
    bomb_ = CsBombState{};
    bomb_.c4_timer_s = c4_duration_s_;
    next_dropped_id_ = 1u;
    next_bot_id_ = 1;
}

u32 CsMatchSystem::next_rand() noexcept {
    u32 x = rng_state_;
    x ^= (x << 13u);
    x ^= (x >> 17u);
    x ^= (x << 5u);
    rng_state_ = (x != 0u) ? x : 0x1337C516u;
    return rng_state_;
}

f32 CsMatchSystem::rand_unit() noexcept {
    return static_cast<f32>(next_rand() & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

f32 CsMatchSystem::rand_range(f32 lo, f32 hi) noexcept {
    return lo + (hi - lo) * rand_unit();
}

CsBot* CsMatchSystem::find_bot(i32 bot_id) noexcept {
    for (auto& b : bots_) {
        if (b.id == bot_id) {
            return &b;
        }
    }
    return nullptr;
}

const CsBot* CsMatchSystem::find_bot(i32 bot_id) const noexcept {
    for (const auto& b : bots_) {
        if (b.id == bot_id) {
            return &b;
        }
    }
    return nullptr;
}

// ============================================================================
// 1. BSP Objective Parsing
// ============================================================================

void CsMatchSystem::load_from_world(const formats::BspWorldMesh& bsp) {
    load_from_bsp_entities(bsp.entities, bsp);
}

void CsMatchSystem::load_from_bsp_entities(
    const std::vector<formats::BspEntityData>& entities,
    const formats::BspWorldMesh& bsp,
    bool scientists_are_hostages
) {
    const bool prev_dm = deathmatch_ffa_;
    clear();
    deathmatch_ffa_ = prev_dm;
    reset_bomb_state(false);

    std::unordered_map<u32, const formats::BspSubmodelSpan*> submodel_map;
    submodel_map.reserve(bsp.submodels.size());
    for (const auto& sm : bsp.submodels) {
        submodel_map[sm.model_index] = &sm;
    }

    const auto extract_brush_volume = [&](
        const formats::BspEntityData& ent,
        f32 fallback_half_extent,
        Vec3& out_mins,
        Vec3& out_maxs
    ) -> bool {
        const std::string model_str = get_kv_str(ent.kv, "model");
        if (model_str.size() >= 2u && model_str[0] == '*') {
            try {
                const u32 idx = static_cast<u32>(std::stoul(model_str.substr(1u)));
                const auto it = submodel_map.find(idx);
                if (it != submodel_map.end() && it->second != nullptr) {
                    const auto& sm = *it->second;
                    out_mins = vec_add(sm.mins_goldsrc, sm.base_origin_goldsrc);
                    out_maxs = vec_add(sm.maxs_goldsrc, sm.base_origin_goldsrc);
                    return true;
                }
            } catch (...) {
            }
        }
        Vec3 org{};
        if (parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
            out_mins = {org.x - fallback_half_extent, org.y - fallback_half_extent, org.z - fallback_half_extent};
            out_maxs = {org.x + fallback_half_extent, org.y + fallback_half_extent, org.z + fallback_half_extent};
            return true;
        }
        return false;
    };

    std::unordered_map<std::string, Vec3> teleport_targets;
    struct PendingTeleportTrigger {
        Vec3 mins_g{};
        Vec3 maxs_g{};
        std::string target;
    };
    std::vector<PendingTeleportTrigger> pending_teleports;

    i32 next_hostage_id = 0;
    for (const auto& ent : entities) {
        const std::string cls = to_lower_ascii(ent.classname);

        if (cls == "func_bomb_target" || cls == "info_bomb_target") {
            Vec3 mins{};
            Vec3 maxs{};
            bool ok = false;
            if (cls == "func_bomb_target") {
                ok = extract_brush_volume(ent, 160.0f, mins, maxs);
            } else {
                Vec3 org{};
                if (parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
                    mins = {org.x - 160.0f, org.y - 160.0f, org.z - 160.0f};
                    maxs = {org.x + 160.0f, org.y + 160.0f, org.z + 160.0f};
                    ok = true;
                }
            }
            if (ok) {
                CsVolume vol{};
                const char letter = static_cast<char>('A' + static_cast<int>(bomb_sites_.size() % 26u));
                vol.label = std::string("Site ") + letter;
                vol.mins_g = mins;
                vol.maxs_g = maxs;
                vol.center_g = vec_scale(vec_add(mins, maxs), 0.5f);
                vol.team = kCsTeamNone;
                bomb_sites_.push_back(std::move(vol));
            }
        } else if (cls == "func_hostage_rescue" || cls == "info_hostage_rescue") {
            Vec3 mins{};
            Vec3 maxs{};
            bool ok = false;
            if (cls == "func_hostage_rescue") {
                ok = extract_brush_volume(ent, 192.0f, mins, maxs);
            } else {
                Vec3 org{};
                if (parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
                    mins = {org.x - 192.0f, org.y - 192.0f, org.z - 192.0f};
                    maxs = {org.x + 192.0f, org.y + 192.0f, org.z + 192.0f};
                    ok = true;
                }
            }
            if (ok) {
                CsVolume vol{};
                vol.label = "Rescue Zone";
                vol.mins_g = mins;
                vol.maxs_g = maxs;
                vol.center_g = vec_scale(vec_add(mins, maxs), 0.5f);
                vol.team = kCsTeamCT;
                rescue_zones_.push_back(std::move(vol));
            }
        } else if (cls == "func_buyzone") {
            Vec3 mins{};
            Vec3 maxs{};
            if (extract_brush_volume(ent, 256.0f, mins, maxs)) {
                CsVolume vol{};
                const int raw_team = get_kv_int(ent.kv, "team", 0);
                vol.team = (raw_team == 1) ? kCsTeamT : ((raw_team == 2) ? kCsTeamCT : kCsTeamNone);
                vol.label = (vol.team == kCsTeamT) ? "T Buy Zone"
                          : (vol.team == kCsTeamCT ? "CT Buy Zone" : "Buy Zone");
                vol.mins_g = mins;
                vol.maxs_g = maxs;
                vol.center_g = vec_scale(vec_add(mins, maxs), 0.5f);
                buy_zones_.push_back(std::move(vol));
            }
        } else if (cls == "hostage_entity" || (cls == "monster_scientist" && scientists_are_hostages)) {
            Vec3 org{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
                CsHostage h{};
                h.id = next_hostage_id++;
                h.origin_g = org;
                h.home_origin_g = org;
                h.yaw_rad = parse_entity_yaw_rad(ent.kv);
                h.health = 100.0f;
                h.alive = true;
                h.rescued = false;
                h.following_player = false;
                h.following_bot_id = -1;
                h.anim_phase = 0.0f;
                h.body = get_kv_int(ent.kv, "body", (h.id - 1) % 4);
                h.skin = get_kv_int(ent.kv, "skin", (h.id - 1) % 4);
                const std::string mdl = get_kv_str(ent.kv, "model");
                const char* default_mdl = (cls == "monster_scientist") ? "models/scientist.mdl" : "models/hostage.mdl";
                h.model_path = (!mdl.empty() && mdl[0] != '*') ? mdl : std::string(default_mdl);
                {
                    std::string low_m = h.model_path;
                    for (char& c : low_m) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (low_m.find("chick") != std::string::npos) {
                        h.is_chicken = true;
                        h.health = 15.0f;
                    }
                }
                hostages_.push_back(std::move(h));
            }
        } else if (cls == "info_player_start") {
            Vec3 org{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
                ct_spawns_.push_back(CsSpawnPoint{org, parse_entity_yaw_rad(ent.kv)});
            }
        } else if (cls == "info_player_deathmatch") {
            Vec3 org{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
                t_spawns_.push_back(CsSpawnPoint{org, parse_entity_yaw_rad(ent.kv)});
            }
        } else if (cls == "info_player_coop" ||
                   cls == "info_teleport_destination" ||
                   cls == "info_node" ||
                   cls.rfind("weapon_", 0) == 0 ||
                   cls.rfind("item_", 0) == 0 ||
                   cls.rfind("ammo_", 0) == 0) {
            Vec3 org{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
                extra_nav_seeds_.push_back(org);
                if (cls == "info_teleport_destination") {
                    const std::string tname = to_lower_ascii(get_kv_str(ent.kv, "targetname"));
                    if (!tname.empty()) {
                        teleport_targets[tname] = org;
                    }
                }
            }
        } else if (cls == "trigger_teleport") {
            Vec3 mins{}, maxs{};
            const std::string tgt = to_lower_ascii(get_kv_str(ent.kv, "target"));
            if (!tgt.empty() && extract_brush_volume(ent, 48.0f, mins, maxs)) {
                pending_teleports.push_back({mins, maxs, tgt});
            }
        } else if (cls == "func_plat" || cls == "func_platrot" || cls == "func_door") {
            Vec3 mins{}, maxs{};
            if (extract_brush_volume(ent, 48.0f, mins, maxs)) {
                const f32 brush_h = std::max(16.0f, maxs.z - mins.z);
                f32 travel_h = get_kv_float(ent.kv, "height", 0.0f);
                if (cls == "func_door") {
                    const std::string ang_s = get_kv_str(ent.kv, "angles");
                    Vec3 ang{};
                    const f32 lip = get_kv_float(ent.kv, "lip", 0.0f);
                    if (parse_vec3(ang_s, ang) && std::abs(ang.x) >= 80.0f) {
                        travel_h = (ang.x < 0.0f) ? (brush_h - lip) : -(brush_h - lip);
                    } else {
                        const int move_ang = get_kv_int(ent.kv, "angle", 0);
                        if (move_ang == -1) travel_h = brush_h - lip;
                        else if (move_ang == -2) travel_h = -(brush_h - lip);
                    }
                } else if (std::abs(travel_h) < 1.0f) {
                    const f32 lip = get_kv_float(ent.kv, "lip", 8.0f);
                    travel_h = brush_h - lip;
                }
                if (std::abs(travel_h) > 54.0f) {
                    const f32 cx = 0.5f * (mins.x + maxs.x);
                    const f32 cy = 0.5f * (mins.y + maxs.y);
                    const f32 deck_rest_z = maxs.z + 36.0f;
                    const f32 deck_alt_z = (cls == "func_plat" || cls == "func_platrot")
                        ? (deck_rest_z - std::abs(travel_h))
                        : (deck_rest_z + travel_h);
                    ai::NavPlatformLink pl{};
                    pl.mins_g = mins;
                    pl.maxs_g = maxs;
                    pl.bottom_pos_g = {cx, cy, std::min(deck_rest_z, deck_alt_z)};
                    pl.top_pos_g = {cx, cy, std::max(deck_rest_z, deck_alt_z)};
                    nav_platforms_.push_back(pl);
                    extra_nav_seeds_.push_back(pl.bottom_pos_g);
                    extra_nav_seeds_.push_back(pl.top_pos_g);
                }
            }
        }
    }

    for (const auto& pt : pending_teleports) {
        const auto it = teleport_targets.find(pt.target);
        if (it != teleport_targets.end()) {
            nav_teleports_.push_back(ai::NavTeleportLink{pt.mins_g, pt.maxs_g, it->second});
        }
    }
}

bool CsMatchSystem::is_in_bomb_site(Vec3 pos_g) const noexcept {
    for (const auto& vol : bomb_sites_) {
        if (point_in_aabb(pos_g, vol.mins_g, vol.maxs_g)) {
            return true;
        }
    }
    return false;
}

std::string CsMatchSystem::bomb_site_label(Vec3 pos_g) const {
    for (const auto& vol : bomb_sites_) {
        if (point_in_aabb(pos_g, vol.mins_g, vol.maxs_g)) {
            return vol.label;
        }
    }
    return {};
}

bool CsMatchSystem::is_in_buyzone(Vec3 pos_g, u8 team) const noexcept {
    if (!buy_zones_.empty()) {
        for (const auto& vol : buy_zones_) {
            if (vol.team != kCsTeamNone && team != kCsTeamNone && vol.team != team) {
                continue;
            }
            if (point_in_aabb(pos_g, vol.mins_g, vol.maxs_g)) {
                return true;
            }
        }
        return false;
    }

    // Fallback when map has no func_buyzone: within 260u of team spawn
    const auto check_spawns = [&](const std::vector<CsSpawnPoint>& spawns) -> bool {
        for (const auto& sp : spawns) {
            if (vec_dist(pos_g, sp.origin_g) <= kBuyzoneFallbackRad) {
                return true;
            }
        }
        return false;
    };

    if (team == kCsTeamT) {
        return check_spawns(t_spawns_);
    }
    if (team == kCsTeamCT) {
        return check_spawns(ct_spawns_);
    }
    return check_spawns(ct_spawns_) || check_spawns(t_spawns_);
}

bool CsMatchSystem::is_in_rescue_zone(Vec3 pos_g) const noexcept {
    // Expand rescue AABB by hostage Hull-1 radius + step margin so hostages touching the brush edge
    // or standing on slightly uneven ground next to cs_assault's APC/van trigger reliably (#100).
    constexpr f32 kRescuePadXY = 32.0f;
    constexpr f32 kRescuePadZ  = 46.0f;
    if (!rescue_zones_.empty()) {
        for (const auto& vol : rescue_zones_) {
            const Vec3 mn{vol.mins_g.x - kRescuePadXY, vol.mins_g.y - kRescuePadXY, vol.mins_g.z - kRescuePadZ};
            const Vec3 mx{vol.maxs_g.x + kRescuePadXY, vol.maxs_g.y + kRescuePadXY, vol.maxs_g.z + kRescuePadZ};
            if (point_in_aabb(pos_g, mn, mx)) {
                return true;
            }
        }
        return false;
    }

    // Classic CS 1.6 fallback when map omits func_hostage_rescue / info_hostage_rescue:
    // treat every CT spawn point (`info_player_start`) within 260u as a rescue zone (#100).
    for (const auto& sp : ct_spawns_) {
        if (vec_dist(pos_g, sp.origin_g) <= kBuyzoneFallbackRad) {
            return true;
        }
    }
    return false;
}

// ============================================================================
// 2. Bomb Planting & Defusal
// ============================================================================

void CsMatchSystem::set_c4_timer_duration(f32 seconds) noexcept {
    c4_duration_s_ = std::clamp(std::isfinite(seconds) ? seconds : kC4DefaultTimerS, 10.0f, 120.0f);
    if (!bomb_.c4_planted) {
        bomb_.c4_timer_s = c4_duration_s_;
    }
}

void CsMatchSystem::reset_bomb_state(bool give_player_c4) noexcept {
    bomb_ = CsBombState{};
    bomb_.c4_timer_s = c4_duration_s_;
    bomb_.player_has_c4 = give_player_c4;
}

void CsMatchSystem::detonate_c4(Vec3 player_pos_g, CsMatchEvents& out_events) {
    const Vec3 pos = bomb_.c4_pos_g;
    bomb_.c4_planted = false;
    bomb_.defusing_active = false;
    bomb_.defuse_progress = 0.0f;
    bomb_.c4_timer_s = 0.0f;

    out_events.bomb_exploded = true;
    out_events.bomb_explode_pos_g = pos;
    push_sound(out_events, "weapons/c4_explode1.wav", pos, 1.0f, true);
    out_events.hud_messages.push_back("Target has been destroyed!");

    // Blast damage & shake to local player
    const f32 player_dist = vec_dist(player_pos_g, pos);
    if (player_dist < kC4BlastRadius) {
        const f32 ratio = player_dist / kC4BlastRadius;
        const f32 falloff = std::clamp(1.0f - ratio, 0.0f, 1.0f);
        const f32 dmg = kC4MaxDamage * std::exp(-3.0f * ratio * ratio);
        out_events.player_damaged = true;
        out_events.player_damage += dmg;
        out_events.player_armor_penetration = 0.85f;
        out_events.last_damage_source_g = pos;
        out_events.screen_shake = std::max(out_events.screen_shake, std::clamp(falloff * 1.4f, 0.25f, 1.0f));
    }

    // Blast damage to bots
    for (auto& bot : bots_) {
        if (!bot.alive) {
            continue;
        }
        const f32 d = vec_dist(bot.pos_g, pos);
        if (d < kC4BlastRadius) {
            const f32 ratio = d / kC4BlastRadius;
            const f32 dmg = kC4MaxDamage * std::exp(-3.0f * ratio * ratio);
            (void)damage_bot(bot.id, dmg, false, "C4", "C4", out_events);
        }
    }
}

void CsMatchSystem::step_player_c4(
    Vec3 player_pos_g,
    u8 player_team,
    bool holding_c4_and_fire,
    bool holding_use,
    bool has_defuse_kit,
    f32 dt,
    CsMatchEvents& out_events,
    const physics::BspCollisionWorld* col,
    bool on_ground
) {
    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    if (safe_dt <= 0.0f) {
        return;
    }

    // 1. Terrorist planting logic
    const bool can_plant = (player_team == kCsTeamT) &&
                           bomb_.player_has_c4 &&
                           !bomb_.c4_planted &&
                           holding_c4_and_fire &&
                           on_ground &&
                           is_in_bomb_site(player_pos_g);
    if (can_plant) {
        if (!bomb_.planting_active) {
            bomb_.planting_active = true;
            bomb_.plant_progress = 0.0f;
            push_sound(out_events, "weapons/c4_plant.wav", player_pos_g, 0.9f, true);
        }
        bomb_.plant_progress += safe_dt / kC4PlantDurationS;
        if (bomb_.plant_progress >= 1.0f) {
            bomb_.c4_planted = true;
            Vec3 c4_floor{player_pos_g.x, player_pos_g.y, player_pos_g.z - 34.0f};
            if (col != nullptr) {
                const auto ftr = col->trace_hull(player_pos_g, {player_pos_g.x, player_pos_g.y, player_pos_g.z - 128.0f}, 0u);
                if (ftr.fraction < 1.0f) {
                    c4_floor = {ftr.end_pos.x, ftr.end_pos.y, ftr.end_pos.z + 1.5f};
                }
            }
            bomb_.c4_pos_g = c4_floor;
            bomb_.c4_timer_s = c4_duration_s_;
            bomb_.c4_beep_timer_s = 1.0f;
            bomb_.player_has_c4 = false;
            bomb_.planting_active = false;
            bomb_.plant_progress = 0.0f;
            out_events.bomb_planted = true;
            push_sound(out_events, "radio/bombpl.wav", player_pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been planted!");
        }
    } else {
        bomb_.planting_active = false;
        bomb_.plant_progress = 0.0f;
    }

    // 2. Counter-Terrorist defusal logic (requires ground footing, <= 96u range, unobstructed Hull-0 LOS, and single-defuser lock)
    const bool player_can_defuse = (player_team == kCsTeamCT) &&
                                   holding_use &&
                                   !is_another_defuser_active(-1) &&
                                   can_defuse_c4(player_pos_g, on_ground, col);
    if (player_can_defuse) {
        if (!bomb_.defusing_by_player) {
            bomb_.defusing_by_player = true;
            bomb_.defusing_active = true;
            bomb_.active_defuser_bot_id = -1;
            bomb_.defusing_with_kit = has_defuse_kit;
            bomb_.defuse_progress = 0.0f;
            push_sound(out_events, "weapons/c4_disarm.wav", bomb_.c4_pos_g, 0.9f, true);
        }
        const f32 duration = has_defuse_kit ? kC4DefuseKitS : kC4DefuseNoKitS;
        bomb_.defusing_with_kit = has_defuse_kit;
        bomb_.defuse_progress += safe_dt / duration;
        if (bomb_.defuse_progress >= 1.0f) {
            bomb_.c4_planted = false;
            bomb_.defusing_active = false;
            bomb_.defusing_by_player = false;
            bomb_.active_defuser_bot_id = -1;
            bomb_.defusing_with_kit = false;
            bomb_.defuse_progress = 0.0f;
            out_events.bomb_defused = true;
            push_sound(out_events, "radio/bombdef.wav", bomb_.c4_pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been defused!");
            return;
        }
    } else if (bomb_.defusing_by_player) {
        bomb_.defusing_by_player = false;
        if (bomb_.active_defuser_bot_id < 0) {
            bomb_.defusing_active = false;
            bomb_.defuse_progress = 0.0f;
            bomb_.defusing_with_kit = false;
        }
    }

    // 3. Planted C4 countdown & escalating beep cadence
    if (bomb_.c4_planted) {
        bomb_.c4_timer_s -= safe_dt;
        bomb_.c4_beep_timer_s -= safe_dt;

        if (bomb_.c4_timer_s <= 0.0f) {
            detonate_c4(player_pos_g, out_events);
            return;
        }

        if (bomb_.c4_beep_timer_s <= 0.0f) {
            const char* beep_wav = "weapons/c4_beep1.wav";
            f32 next_interval = 1.0f;
            if (bomb_.c4_timer_s <= 3.0f) {
                beep_wav = "weapons/c4_beep5.wav";
                next_interval = 0.16f;
            } else if (bomb_.c4_timer_s <= 7.0f) {
                beep_wav = "weapons/c4_beep4.wav";
                next_interval = 0.28f;
            } else if (bomb_.c4_timer_s <= 15.0f) {
                beep_wav = "weapons/c4_beep3.wav";
                next_interval = 0.45f;
            } else if (bomb_.c4_timer_s <= 25.0f) {
                beep_wav = "weapons/c4_beep2.wav";
                next_interval = 0.72f;
            }
            bomb_.c4_beep_timer_s = next_interval;
            push_sound(out_events, beep_wav, bomb_.c4_pos_g, 0.95f, true);
        }
    }
}

// ============================================================================
// 3. Hostage Rescue
// ============================================================================

bool CsMatchSystem::try_use_hostage(Vec3 player_pos_g, u8 player_team, CsMatchEvents& out_events) {
    if (player_team != kCsTeamCT) {
        return false;
    }

    i32 best_idx = -1;
    f32 best_dist = kHostageUseRange;
    for (std::size_t i = 0; i < hostages_.size(); ++i) {
        const auto& h = hostages_[i];
        if (!h.alive || h.rescued || h.is_chicken) {
            continue;
        }
        const f32 d = vec_dist(player_pos_g, h.origin_g);
        if (d <= best_dist) {
            best_dist = d;
            best_idx = static_cast<i32>(i);
        }
    }

    if (best_idx < 0) {
        return false;
    }

    auto& h = hostages_[static_cast<std::size_t>(best_idx)];
    if (h.following_player && h.state == CsHostageState::Cowering) {
        h.fear = std::min(h.fear, 0.25f);
        h.fear_quiet_timer = 1.6f;
        h.crouching = false;
        h.state = CsHostageState::Following;
    } else {
        h.following_player = !h.following_player;
        if (h.following_player) {
            h.following_bot_id = -1;
            h.fear = std::min(h.fear, 0.25f);
            h.fear_quiet_timer = 1.6f;
            h.crouching = false;
            h.state = CsHostageState::Following;
        } else {
            h.state = (h.fear >= 0.72f) ? CsHostageState::Cowering : CsHostageState::Idle;
        }
    }
    const char* snd = kHostageSounds[next_rand() % kHostageSounds.size()];
    push_sound(out_events, snd, h.origin_g, 0.9f, true);
    return true;
}

void CsMatchSystem::step_hostages(
    Vec3 player_pos_g,
    const physics::BspCollisionWorld& col,
    f32 dt,
    CsMatchEvents& out_events,
    bool player_alive,
    u8 player_team
) {
    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    if (safe_dt <= 0.0f || hostages_.empty()) {
        return;
    }

    player_team_ = player_team;
    player_alive_ = player_alive;

    bool rescued_any_this_tick = false;

    for (auto& h : hostages_) {
        if (!h.alive) {
            h.state = CsHostageState::Dead;
            h.moving = false;
            continue;
        }
        if (h.rescued || h.is_chicken) {
            continue;
        }

        // Normalize floor-authored vs Hull-1 center-authored BSP hostage origins once on first valid collision tick (#95)
        if (!h.origin_normalized && col.valid()) {
            h.origin_normalized = true;
            const auto test_tr = col.trace_hull(h.origin_g, h.origin_g, 1u);
            if (test_tr.start_solid || test_tr.all_solid) {
                const Vec3 lifted{h.origin_g.x, h.origin_g.y, h.origin_g.z + 38.0f};
                const auto fl_tr = col.trace_hull(lifted, {lifted.x, lifted.y, lifted.z - 64.0f}, 1u);
                if (!fl_tr.start_solid && !fl_tr.all_solid) {
                    h.origin_g = fl_tr.end_pos;
                    h.home_origin_g = h.origin_g;
                }
            } else {
                const auto fl_tr = col.trace_hull(h.origin_g, {h.origin_g.x, h.origin_g.y, h.origin_g.z - 72.0f}, 1u);
                if (!fl_tr.start_solid && !fl_tr.all_solid && fl_tr.fraction < 1.0f) {
                    h.origin_g = fl_tr.end_pos;
                    h.home_origin_g = h.origin_g;
                }
            }
            h.player_move_synced = false;
        }

        h.fear_quiet_timer += safe_dt;
        if (h.fear > 0.0f && h.fear_quiet_timer >= 1.30f) {
            h.fear = std::max(0.0f, h.fear - 0.16f * safe_dt);
        }
        if (h.door_use_cooldown > 0.0f) {
            h.door_use_cooldown = std::max(0.0f, h.door_use_cooldown - safe_dt);
        }

        bool has_target = false;
        Vec3 target_g{};
        if (h.following_player) {
            if (!player_alive) {
                h.following_player = false;
                h.nav_path.clear();
                h.nav_path_idx = 0u;
            } else {
                has_target = true;
                target_g = player_pos_g;
            }
        } else if (h.following_bot_id >= 0) {
            const CsBot* b = find_bot(h.following_bot_id);
            if (b != nullptr && b->alive) {
                has_target = true;
                target_g = b->pos_g;
            } else {
                h.following_bot_id = -1;
                h.nav_path.clear();
                h.nav_path_idx = 0u;
            }
        }

        if (h.fear >= 0.72f) {
            h.state = CsHostageState::Cowering;
            h.crouching = true;
            h.moving = false;
            const Vec3 away = math::sub(h.origin_g, h.threat_pos_g);
            if (std::abs(away.x) + std::abs(away.y) > 1.0f) {
                h.yaw_rad = std::atan2(away.y, away.x);
            }
            h.anim_phase = std::fmod(h.anim_phase + safe_dt * 0.85f, 1000.0f);
            if (col.valid()) {
                step_hostage_navigation(h, h.origin_g, col, safe_dt, out_events);
            }
        } else if (has_target) {
            h.state = (h.fear >= 0.38f) ? CsHostageState::Hesitant : CsHostageState::Following;
            step_hostage_navigation(h, target_g, col, safe_dt, out_events);
        } else {
            h.state = CsHostageState::Idle;
            h.crouching = false;
            h.moving = false;
            h.nav_path.clear();
            h.nav_path_idx = 0u;
            h.anim_phase = std::fmod(h.anim_phase + safe_dt, 1000.0f);
            if (col.valid()) {
                step_hostage_navigation(h, h.origin_g, col, safe_dt, out_events);
            }
        }

        bool escort_in_zone_close = false;
        if (h.following_player && player_alive && player_team == kCsTeamCT &&
            is_in_rescue_zone(player_pos_g) && vec_dist(h.origin_g, player_pos_g) <= 148.0f) {
            escort_in_zone_close = true;
        } else if (h.following_bot_id >= 0) {
            if (const CsBot* leader = find_bot(h.following_bot_id);
                leader != nullptr && leader->alive && leader->team == kCsTeamCT &&
                is_in_rescue_zone(leader->pos_g) && vec_dist(h.origin_g, leader->pos_g) <= 148.0f) {
                escort_in_zone_close = true;
            }
        }
        if (is_in_rescue_zone(h.origin_g) || escort_in_zone_close) {
            h.rescued = true;
            h.state = CsHostageState::Rescued;
            h.moving = false;
            h.following_player = false;
            h.following_bot_id = -1;
            rescued_any_this_tick = true;
            out_events.hostage_rescued_count += 1;
            if (player_team == kCsTeamCT) {
                out_events.hostage_rescued_reward += 1000;
                out_events.hud_messages.push_back("Hostage has been rescued! +$1000");
            } else {
                out_events.hud_messages.push_back("Hostage has been rescued!");
            }
            for (auto& b : bots_) {
                if (b.alive && b.team == kCsTeamCT) {
                    b.money = std::min(16000, b.money + 1000);
                }
            }
            push_sound(out_events, "radio/rescued.wav", h.origin_g, 1.0f, false);
        }
    }

    if (rescued_any_this_tick) {
        int alive_total = 0;
        int unrescued_alive = 0;
        for (const auto& h : hostages_) {
            if (h.alive && !h.is_chicken) {
                alive_total += 1;
                if (!h.rescued) {
                    unrescued_alive += 1;
                }
            }
        }
        if (alive_total > 0 && unrescued_alive == 0) {
            out_events.all_hostages_rescued = true;
        }
    }
}

bool CsMatchSystem::damage_hostage(i32 hostage_idx, f32 dmg, CsMatchEvents& out_events, bool by_local_player) {
    if (hostage_idx < 0 || static_cast<std::size_t>(hostage_idx) >= hostages_.size()) {
        return false;
    }
    auto& h = hostages_[static_cast<std::size_t>(hostage_idx)];
    if (!h.alive || h.rescued || dmg <= 0.0f) {
        return false;
    }

    h.health -= dmg;
    if (!h.is_chicken) {
        h.fear = std::min(1.0f, h.fear + 0.85f);
        h.fear_quiet_timer = 0.0f;
        h.threat_pos_g = h.origin_g;
    }
    const char* pain_snd = kHostageSounds[next_rand() % kHostageSounds.size()];
    push_sound(out_events, pain_snd, h.origin_g, 0.9f, true);

    if (h.health <= 0.0f) {
        h.health = 0.0f;
        h.alive = false;
        h.following_player = false;
        h.following_bot_id = -1;
        if (h.is_chicken) {
            push_sound(out_events, "misc/killChicken.wav", h.origin_g, 0.9f, true);
            return true;
        }
        if (by_local_player) {
            out_events.cash_delta -= 1500;
            out_events.hud_messages.push_back("You killed a hostage! -$1500");
        } else {
            out_events.hud_messages.push_back("A hostage has been killed!");
        }
        int rescued_total = 0;
        int unrescued_alive = 0;
        for (const auto& oh : hostages_) {
            if (oh.is_chicken) continue;
            if (oh.rescued) ++rescued_total;
            else if (oh.alive) ++unrescued_alive;
        }
        if (rescued_total > 0 && unrescued_alive == 0) {
            out_events.all_hostages_rescued = true;
        }
        return true;
    }
    return false;
}

// ============================================================================
// 4. Dropped Weapons & CS Grenades
// ============================================================================

u32 CsMatchSystem::drop_weapon(
    std::string_view classname,
    std::string_view display_name,
    std::string_view worldmodel_path,
    Vec3 pos_g,
    int clip,
    int reserve,
    bool is_c4,
    f32 pickup_cooldown_s,
    const physics::BspCollisionWorld* col,
    bool silenced,
    bool burst_mode,
    bool is_defuse_kit
) {
    DroppedWeapon dw{};
    dw.id = next_dropped_id_++;
    dw.classname = std::string(classname);
    dw.display_name = std::string(display_name);
    dw.worldmodel_path = std::string(worldmodel_path);
    dw.pos_g = pos_g;
    if (col != nullptr) {
        const auto ftr = col->trace_hull(
            {pos_g.x, pos_g.y, pos_g.z + 24.0f},
            {pos_g.x, pos_g.y, pos_g.z - 192.0f},
            0u
        );
        if (ftr.fraction < 1.0f) {
            dw.pos_g = {ftr.end_pos.x, ftr.end_pos.y, ftr.end_pos.z + 2.0f};
        }
    }
    dw.clip = std::max(0, clip);
    dw.reserve = std::max(0, reserve);
    dw.is_c4 = is_c4;
    dw.is_defuse_kit = is_defuse_kit || (classname == "item_thighpack");
    dw.silenced = silenced;
    dw.burst_mode = burst_mode;
    dw.pickup_cooldown_s = std::max(0.0f, pickup_cooldown_s);
    dropped_weapons_.push_back(std::move(dw));
    return dropped_weapons_.back().id;
}

std::vector<CsPickupResult> CsMatchSystem::try_pickup_weapons(
    Vec3 player_pos_g,
    u8 player_team,
    bool has_primary,
    bool has_pistol,
    f32 dt,
    CsMatchEvents& out_events,
    bool has_defuse_kit,
    bool player_can_pickup
) {
    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    std::vector<CsPickupResult> picked;

    bool cur_has_primary = has_primary;
    bool cur_has_pistol = has_pistol;
    bool cur_has_kit = has_defuse_kit;

    for (auto it = dropped_weapons_.begin(); it != dropped_weapons_.end();) {
        if (it->pickup_cooldown_s > 0.0f) {
            it->pickup_cooldown_s = std::max(0.0f, it->pickup_cooldown_s - safe_dt);
        }

        const bool in_range = player_can_pickup && (it->pickup_cooldown_s <= 0.0f) &&
                              (vec_dist(player_pos_g, it->pos_g) <= kPickupRadius);
        if (!in_range) {
            ++it;
            continue;
        }

        bool can_take = false;
        if (it->is_c4) {
            if (player_team == kCsTeamT && !bomb_.player_has_c4 && !bomb_.c4_planted) {
                can_take = true;
                bomb_.player_has_c4 = true;
            }
        } else if (it->is_defuse_kit || it->classname == "item_thighpack") {
            if (player_team == kCsTeamCT && !cur_has_kit) {
                can_take = true;
                cur_has_kit = true;
            }
        } else if (is_primary_classname(it->classname)) {
            if (!cur_has_primary) {
                can_take = true;
                cur_has_primary = true;
            }
        } else if (is_pistol_classname(it->classname)) {
            if (!cur_has_pistol) {
                can_take = true;
                cur_has_pistol = true;
            }
        } else {
            can_take = true;
        }

        if (can_take) {
            CsPickupResult res{};
            res.classname = it->classname;
            res.display_name = it->display_name;
            res.clip = it->clip;
            res.reserve = it->reserve;
            res.is_c4 = it->is_c4;
            res.is_defuse_kit = it->is_defuse_kit || (it->classname == "item_thighpack");
            res.silenced = it->silenced;
            res.burst_mode = it->burst_mode;
            picked.push_back(res);
            out_events.picked_up_weapons.push_back(std::move(res));
            push_sound(out_events, "items/gunpickup2.wav", it->pos_g, 0.85f, true);
            it = dropped_weapons_.erase(it);
        } else {
            ++it;
        }
    }

    return picked;
}

void CsMatchSystem::throw_grenade(
    CsGrenade::Kind kind,
    Vec3 eye_g,
    Vec3 dir_g,
    u8 team,
    i32 bot_id,
    const physics::BspCollisionWorld* col
) {
    const Vec3 fwd = math::normalize(dir_g);
    CsGrenade g{};
    g.kind = kind;
    const Vec3 desired_pos = vec_add(eye_g, vec_scale(fwd, 16.0f));
    g.pos_g = desired_pos;
    if (col != nullptr && col->valid()) {
        const physics::TraceResult tr = col->trace_hull(eye_g, desired_pos, 0u);
        if (tr.all_solid || tr.start_solid) {
            g.pos_g = eye_g;
        } else if (tr.fraction < 1.0f) {
            g.pos_g = vec_add(tr.end_pos, vec_scale(tr.plane_normal, 1.5f));
        }
    }
    g.vel_g = {
        fwd.x * kGrenadeThrowSpeed,
        fwd.y * kGrenadeThrowSpeed,
        fwd.z * kGrenadeThrowSpeed + 120.0f
    };
    g.fuse_s = (kind == CsGrenade::Kind::Flashbang) ? 1.5f : 1.75f;
    g.smoke_life_s = 0.0f;
    g.detonated = false;
    g.owner_team = team;
    g.owner_bot_id = bot_id;
    grenades_.push_back(g);
}

void CsMatchSystem::step_grenades(
    const physics::BspCollisionWorld& col,
    Vec3 player_eye_g,
    Vec3 player_fwd_g,
    f32 dt,
    CsMatchEvents& out_events,
    bool friendly_fire,
    u8 player_team
) {
    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    if (safe_dt <= 0.0f || grenades_.empty()) {
        return;
    }

    const Vec3 fwd_norm = math::normalize(player_fwd_g);

    for (auto it = grenades_.begin(); it != grenades_.end();) {
        CsGrenade& g = *it;

        if (g.detonated) {
            if (g.kind == CsGrenade::Kind::Smoke) {
                g.smoke_life_s -= safe_dt;
                if (g.smoke_life_s > 0.0f) {
                    ++it;
                    continue;
                }
            }
            it = grenades_.erase(it);
            continue;
        }

        // Physics step with gravity + BSP bounce
        g.vel_g.z -= kGrenadeGravity * safe_dt;
        const Vec3 next_pos = vec_add(g.pos_g, vec_scale(g.vel_g, safe_dt));

        if (col.valid()) {
            const physics::TraceResult tr = col.trace_hull(g.pos_g, next_pos, 0u);
            if (tr.all_solid) {
                g.vel_g = {};
            } else if (tr.fraction < 1.0f) {
                g.pos_g = vec_add(tr.end_pos, vec_scale(tr.plane_normal, 1.5f));
                const f32 vn = math::dot(g.vel_g, tr.plane_normal);
                if (vn < 0.0f) {
                    const f32 impact_speed = -vn;
                    // Reflect with restitution 0.45 and tangential damping
                    const Vec3 refl = math::sub(g.vel_g, vec_scale(tr.plane_normal, 1.45f * vn));
                    g.vel_g = vec_scale(refl, 0.72f);
                    if (tr.plane_normal.z > 0.7f && std::abs(g.vel_g.z) < 40.0f) {
                        g.vel_g.z = 0.0f;
                        g.vel_g.x *= 0.8f;
                        g.vel_g.y *= 0.8f;
                    }
                    if (impact_speed > 65.0f) {
                        push_sound(out_events, "weapons/he_bounce-1.wav", g.pos_g, 0.7f, true);
                    }
                }
            } else {
                g.pos_g = next_pos;
            }
        } else {
            g.pos_g = next_pos;
        }

        g.fuse_s -= safe_dt;
        if (g.fuse_s > 0.0f) {
            ++it;
            continue;
        }

        // Detonate!
        g.detonated = true;
        if (g.kind == CsGrenade::Kind::HE) {
            push_sound(out_events, "weapons/hegrenade-1.wav", g.pos_g, 1.0f, true);
            out_events.he_explosion_positions_g.push_back(g.pos_g);
            notify_hostages_threat(g.pos_g, 480.0f, 0.82f, &col);
            emit_ai_sound(&col, ai::SoundEvent{
                g.pos_g, g.owner_bot_id >= 0 ? g.owner_bot_id : 0, g.owner_team,
                ai::SoundKind::Explosion, 1400.0f, ai_sim_time_s_
            });

            // Damage local player (respect friendly_fire when thrown by a teammate bot!)
            const bool skip_teammate_player =
                !friendly_fire && !deathmatch_ffa_ && g.owner_bot_id >= 0 &&
                player_team != kCsTeamNone && g.owner_team == player_team;
            const f32 p_dist = vec_dist(player_eye_g, g.pos_g);
            if (p_dist < kHeBlastRadius) {
                f32 falloff = 1.0f - (p_dist / kHeBlastRadius);
                if (!has_line_of_sight(col, g.pos_g, player_eye_g)) {
                    falloff *= 0.35f;
                }
                const f32 dmg = kHeMaxDamage * falloff;
                if (dmg > 1.0f && !skip_teammate_player) {
                    out_events.player_damaged = true;
                    out_events.player_damage += dmg;
                    out_events.player_armor_penetration = 0.65f;
                    out_events.last_damage_source_g = g.pos_g;
                    out_events.player_attacker_bot_id = g.owner_bot_id;
                    out_events.player_attacker_team = g.owner_team;
                    out_events.player_attacker_headshot = false;
                    if (g.owner_bot_id >= 0) {
                        if (const CsBot* owner = find_bot(g.owner_bot_id); owner != nullptr) {
                            out_events.player_attacker_name = owner->name;
                        }
                    }
                    out_events.player_attacker_weapon = "HE Grenade";
                    out_events.player_attacker_weapon_classname = "weapon_hegrenade";
                }
                out_events.screen_shake = std::max(out_events.screen_shake, std::clamp(falloff * 0.9f, 0.1f, 0.9f));
            }

            // Damage bots
            std::string killer_label = "HE Grenade";
            if (g.owner_bot_id >= 0) {
                if (const CsBot* owner = find_bot(g.owner_bot_id); owner != nullptr) {
                    killer_label = owner->name;
                }
            } else {
                killer_label = "Player";
            }
            for (auto& bot : bots_) {
                if (!bot.alive) {
                    continue;
                }
                if (!friendly_fire && !deathmatch_ffa_ && g.owner_team != kCsTeamNone && bot.team == g.owner_team) {
                    continue;
                }
                const f32 d = vec_dist(bot.pos_g, g.pos_g);
                if (d < kHeBlastRadius) {
                    f32 falloff = 1.0f - (d / kHeBlastRadius);
                    if (!has_line_of_sight(col, g.pos_g, bot.pos_g)) {
                        falloff *= 0.35f;
                    }
                    const f32 dmg = kHeMaxDamage * falloff;
                    if (dmg > 1.0f) {
                        const bool killed = damage_bot(
                            bot.id, dmg, false, killer_label, "HE Grenade", out_events, 0.65f, g.owner_team, &col, "weapon_hegrenade",
                            g.owner_bot_id >= 0 ? g.owner_bot_id : 0, g.pos_g
                        );
                        if (killed) {
                            if (g.owner_bot_id >= 0) {
                                if (CsBot* owner = find_bot(g.owner_bot_id); owner != nullptr) {
                                    const bool valid_enemy = deathmatch_ffa_
                                        ? (owner->id != bot.id)
                                        : (owner->team != bot.team);
                                    if (valid_enemy) {
                                        owner->kills += 1;
                                        owner->kill_streak += 1;
                                        owner->money = std::min(16000, owner->money + 300);
                                    } else if (!deathmatch_ffa_) {
                                        owner->kills -= 1;
                                        owner->money = std::max(0, owner->money - 3300);
                                    }
                                }
                            } else {
                                if (deathmatch_ffa_ || g.owner_team == kCsTeamNone || g.owner_team != bot.team) {
                                    out_events.player_he_kills += 1;
                                    out_events.cash_delta += 300;
                                } else {
                                    out_events.cash_delta -= 3300;
                                }
                            }
                        }
                    }
                }
            }

            // Damage hostages (require line of sight so blasts through solid walls do not kill hostages)
            const bool he_by_local_player = (g.owner_bot_id < 0);
            for (std::size_t hi = 0; hi < hostages_.size(); ++hi) {
                if (!hostages_[hi].alive || hostages_[hi].rescued) {
                    continue;
                }
                const f32 d = vec_dist(hostages_[hi].origin_g, g.pos_g);
                if (d < kHeBlastRadius && has_line_of_sight(col, g.pos_g, hostages_[hi].origin_g)) {
                    const f32 falloff = 1.0f - (d / kHeBlastRadius);
                    (void)damage_hostage(
                        static_cast<i32>(hi), kHeMaxDamage * falloff * 0.6f, out_events, he_by_local_player
                    );
                }
            }

            it = grenades_.erase(it);
        } else if (g.kind == CsGrenade::Kind::Flashbang) {
            notify_hostages_threat(g.pos_g, 420.0f, 0.65f, &col);
            push_sound(out_events, "weapons/flashbang-1.wav", g.pos_g, 1.0f, true);
            out_events.flash_explosion_positions_g.push_back(g.pos_g);

            const f32 p_dist = vec_dist(player_eye_g, g.pos_g);
            if (p_dist < 1400.0f && has_line_of_sight(col, g.pos_g, player_eye_g)) {
                const Vec3 to_flash = math::normalize(math::sub(g.pos_g, player_eye_g));
                const f32 view_dot = math::dot(fwd_norm, to_flash);
                const f32 dist_factor = std::clamp(1.0f - (p_dist / 1400.0f), 0.0f, 1.0f);
                const f32 angle_factor = (view_dot >= 0.35f)
                                             ? 1.0f
                                             : (view_dot >= -0.15f ? 0.55f : 0.2f);
                const f32 intensity = std::clamp(dist_factor * angle_factor * 1.25f, 0.0f, 1.0f);
                if (intensity > 0.05f) {
                    out_events.flash_blind_intensity = std::max(out_events.flash_blind_intensity, intensity);
                    out_events.flash_blind_duration_s = std::max(out_events.flash_blind_duration_s, 1.0f + intensity * 3.2f);
                }
            }

            emit_ai_sound(&col, ai::SoundEvent{
                g.pos_g, g.owner_bot_id >= 0 ? g.owner_bot_id : 0, g.owner_team,
                ai::SoundKind::Explosion, 1100.0f, ai_sim_time_s_
            });

            // Blind nearby bots with LOS & 3D view_dot angle attenuation (bots turned away aren't full-blinded!)
            for (auto& bot : bots_) {
                if (!bot.alive) {
                    continue;
                }
                const Vec3 bot_eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + kEyeHeightOffset};
                const f32 d = vec_dist(bot_eye, g.pos_g);
                if (d < 1200.0f && has_line_of_sight(col, g.pos_g, bot_eye)) {
                    const Vec3 to_flash = math::normalize(math::sub(g.pos_g, bot_eye));
                    const f32 pitch_rad = -bot.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f);
                    const Vec3 bot_fwd = math::normalize(Vec3{
                        std::cos(pitch_rad) * std::cos(bot.yaw_rad),
                        std::cos(pitch_rad) * std::sin(bot.yaw_rad),
                        std::sin(pitch_rad)
                    });
                    const f32 view_dot = math::dot(bot_fwd, to_flash);
                    const f32 dist_factor = std::clamp(1.0f - (d / 1200.0f), 0.10f, 1.0f);
                    if (view_dot < -0.15f) {
                        // Facing away: brief peripheral flash only when very close
                        if (d < 360.0f) {
                            bot.blind_timer = std::max(bot.blind_timer, 0.35f * dist_factor);
                        }
                    } else {
                        const f32 angle_factor = (view_dot >= 0.35f) ? 1.0f : 0.45f;
                        const f32 eff = dist_factor * angle_factor;
                        if (eff > 0.08f) {
                            bot.blind_timer = std::max(bot.blind_timer, (0.8f + eff * 3.4f) * angle_factor);
                        }
                    }
                }
            }

            it = grenades_.erase(it);
        } else {
            // Smoke grenade
            push_sound(out_events, "weapons/sg_explode.wav", g.pos_g, 0.9f, true);
            g.smoke_life_s = kSmokeLifeS;
            g.vel_g = {};
            ++it;
        }
    }
}

bool CsMatchSystem::is_line_blocked_by_smoke(Vec3 a, Vec3 b) const noexcept {
    for (const auto& g : grenades_) {
        if (g.kind == CsGrenade::Kind::Smoke && g.detonated && g.smoke_life_s > 0.0f) {
            if (segment_intersects_sphere(a, b, g.pos_g, kSmokeRadius)) {
                return true;
            }
        }
    }
    return false;
}


} // namespace gsr::world

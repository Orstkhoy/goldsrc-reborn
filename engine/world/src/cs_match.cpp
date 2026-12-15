#include "gsr/world/cs_match.hpp"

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

namespace {

constexpr f32 kGravityGoldSrc     = 800.0f;
constexpr f32 kGrenadeGravity     = 640.0f;
constexpr f32 kGrenadeThrowSpeed  = 620.0f;
constexpr f32 kStepHeight         = 18.0f;
constexpr f32 kEyeHeightOffset    = 28.0f; // Standing player center (z=0) -> eye (+28u) in GoldSrc hull 1 (-36..+36)
constexpr f32 kPlayerHalfHeight   = 36.0f;
constexpr f32 kPlayerRadius       = 16.0f;
constexpr f32 kHeadMinZ           = 20.0f;
constexpr f32 kHeadMaxZ           = 36.0f;
constexpr f32 kHeadRadius         = 10.5f;
constexpr f32 kHostageUseRange    = 96.0f;
constexpr f32 kHostageFollowDist  = 64.0f;
constexpr f32 kHostageMoveSpeed   = 165.0f;
constexpr f32 kBuyzoneFallbackRad = 260.0f;
constexpr f32 kPickupRadius       = 48.0f;
constexpr f32 kHeBlastRadius      = 350.0f;
constexpr f32 kHeMaxDamage        = 98.0f;
constexpr f32 kC4BlastRadius      = 1750.0f;
constexpr f32 kC4MaxDamage        = 500.0f;
constexpr f32 kNavGridStep        = 112.0f;
constexpr std::size_t kNavMaxNodes = 384u;
constexpr f32 kNavConnectDist     = 170.0f;
constexpr f32 kNavMaxZDiff        = 42.0f;
constexpr f32 kNavGoalThreshold   = 140.0f;
constexpr f32 kNavWaypointReach   = 48.0f;
constexpr f32 kBotReloadDurationS     = 2.1f;
constexpr f32 kRadioCooldownS         = 6.0f;
constexpr f32 kBotMaxSightRange       = 1650.0f;
constexpr f32 kBotMaxSightRangeSq     = kBotMaxSightRange * kBotMaxSightRange;
constexpr f32 kBotLosCheckIntervalS   = 0.075f;
constexpr f32 kBotPathRecalcIntervalS = 0.45f;

constexpr std::array<const char*, 32> kBotRosterNames = {{
    "Cliffe", "Minh", "Gooseman", "Barkman",
    "Vance", "Kowalski", "Volkov", "Sokolov",
    "Maverick", "Reaper", "Viper", "Ghost",
    "Bishop", "Hawke", "Reyes", "Stone",
    "Keller", "Novak", "Orlov", "Mercer",
    "Cruz", "Dante", "Frost", "Kane",
    "Steel", "Blaze", "Echo", "Nomad",
    "Rogue", "Titan", "Wraith", "Zero"
}};

constexpr std::array<const char*, 5> kHostageSounds = {{
    "hostage/hos1.wav",
    "hostage/hos2.wav",
    "hostage/hos3.wav",
    "hostage/hos4.wav",
    "hostage/hos5.wav"
}};

constexpr std::array<const char*, 3> kDeathSounds = {{
    "player/die1.wav",
    "player/die2.wav",
    "player/die3.wav"
}};

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

[[nodiscard]] std::string get_kv_str(
    const std::unordered_map<std::string, std::string>& kv,
    const char* key
) {
    const auto it = kv.find(key);
    return (it != kv.end()) ? it->second : std::string{};
}

[[nodiscard]] f32 get_kv_float(
    const std::unordered_map<std::string, std::string>& kv,
    const char* key,
    f32 fallback
) {
    const auto it = kv.find(key);
    if (it == kv.end()) {
        return fallback;
    }
    try {
        const f32 v = std::stof(it->second);
        return std::isfinite(v) ? v : fallback;
    } catch (...) {
        return fallback;
    }
}

[[nodiscard]] int get_kv_int(
    const std::unordered_map<std::string, std::string>& kv,
    const char* key,
    int fallback
) {
    const auto it = kv.find(key);
    if (it == kv.end()) {
        return fallback;
    }
    try {
        return std::stoi(it->second);
    } catch (...) {
        return fallback;
    }
}

[[nodiscard]] bool parse_vec3(std::string_view s, Vec3& out) {
    std::istringstream iss{std::string(s)};
    Vec3 tmp{};
    if (!(iss >> tmp.x >> tmp.y >> tmp.z)) {
        return false;
    }
    if (!std::isfinite(tmp.x) || !std::isfinite(tmp.y) || !std::isfinite(tmp.z)) {
        return false;
    }
    out = tmp;
    return true;
}

[[nodiscard]] f32 parse_entity_yaw_rad(const std::unordered_map<std::string, std::string>& kv) {
    Vec3 angles{};
    const std::string angles_str = get_kv_str(kv, "angles");
    if (!angles_str.empty() && parse_vec3(angles_str, angles)) {
        return angles.y * (math::kPi / 180.0f);
    }
    const f32 angle_deg = get_kv_float(kv, "angle", 0.0f);
    return angle_deg * (math::kPi / 180.0f);
}

[[nodiscard]] Vec3 vec_add(Vec3 a, Vec3 b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

[[nodiscard]] Vec3 vec_scale(Vec3 v, f32 s) noexcept {
    return {v.x * s, v.y * s, v.z * s};
}

[[nodiscard]] f32 vec_len_sq(Vec3 v) noexcept {
    return v.x * v.x + v.y * v.y + v.z * v.z;
}

[[nodiscard]] f32 vec_len(Vec3 v) noexcept {
    return std::sqrt(vec_len_sq(v));
}

[[nodiscard]] f32 vec_dist(Vec3 a, Vec3 b) noexcept {
    return vec_len(math::sub(a, b));
}

[[nodiscard]] f32 vec_dist_xy(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

[[nodiscard]] bool point_in_aabb(Vec3 p, Vec3 mn, Vec3 mx) noexcept {
    return p.x >= mn.x && p.x <= mx.x &&
           p.y >= mn.y && p.y <= mx.y &&
           p.z >= mn.z && p.z <= mx.z;
}

[[nodiscard]] bool segment_intersects_sphere(Vec3 a, Vec3 b, Vec3 center, f32 radius) noexcept {
    const Vec3 ab = math::sub(b, a);
    const f32 ab_len_sq = vec_len_sq(ab);
    f32 t = 0.0f;
    if (ab_len_sq > 1e-6f) {
        t = math::dot(math::sub(center, a), ab) / ab_len_sq;
        t = std::clamp(t, 0.0f, 1.0f);
    }
    const Vec3 closest = vec_add(a, vec_scale(ab, t));
    return vec_len_sq(math::sub(closest, center)) <= (radius * radius);
}

[[nodiscard]] bool ray_intersects_aabb(
    Vec3 start,
    Vec3 end,
    Vec3 mn,
    Vec3 mx,
    f32& out_fraction
) noexcept {
    const Vec3 d = math::sub(end, start);
    f32 tmin = 0.0f;
    f32 tmax = 1.0f;

    const auto slab = [&](f32 s, f32 dir, f32 lo, f32 hi) -> bool {
        if (std::abs(dir) < 1e-6f) {
            return s >= lo && s <= hi;
        }
        const f32 inv = 1.0f / dir;
        f32 t0 = (lo - s) * inv;
        f32 t1 = (hi - s) * inv;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        tmin = std::max(tmin, t0);
        tmax = std::min(tmax, t1);
        return tmin <= tmax;
    };

    if (!slab(start.x, d.x, mn.x, mx.x)) return false;
    if (!slab(start.y, d.y, mn.y, mx.y)) return false;
    if (!slab(start.z, d.z, mn.z, mx.z)) return false;
    out_fraction = tmin;
    return true;
}

[[nodiscard]] 
ai::WeaponClass weapon_class_for(std::string_view cls) noexcept {
    if (cls == "weapon_knife" || cls == "weapon_crowbar") return ai::WeaponClass::Melee;
    if (cls == "weapon_awp" || cls == "weapon_scout" || cls == "weapon_crossbow") return ai::WeaponClass::Sniper;
    if (cls == "weapon_m3" || cls == "weapon_xm1014" || cls == "weapon_shotgun") return ai::WeaponClass::Shotgun;
    if (cls == "weapon_rpg" || cls == "weapon_handgrenade") return ai::WeaponClass::Explosive;
    if (cls == "weapon_glock18" || cls == "weapon_usp" || cls == "weapon_deagle" ||
        cls == "weapon_p228" || cls == "weapon_fiveseven" || cls == "weapon_elite" ||
        cls == "weapon_9mmhandgun" || cls == "weapon_357") {
        return ai::WeaponClass::Pistol;
    }
    return ai::WeaponClass::SmgRifle;
}

class BspAiWorldView final : public ai::IAIWorldView {
public:
    BspAiWorldView(
        const physics::BspCollisionWorld& col,
        f32 sim_time_s,
        std::span<const ai::SmokeVolume> smokes
    ) noexcept : col_(col), sim_time_s_(sim_time_s), smokes_(smokes) {}

    f32 time_seconds() const noexcept override { return sim_time_s_; }

    ai::RayTraceResult trace_line(Vec3 start_g, Vec3 end_g, i32) const noexcept override {
        ai::RayTraceResult r{};
        r.end_pos_g = end_g;
        if (!col_.valid()) return r;
        const auto tr = col_.trace_hull(start_g, end_g, 0u);
        r.hit = tr.all_solid || tr.start_solid || tr.fraction < 0.99f;
        r.start_solid = tr.start_solid;
        r.fraction = tr.fraction;
        r.end_pos_g = tr.end_pos;
        r.plane_normal_g = tr.plane_normal;
        r.hit_entity_id = tr.hit_entity_id;
        return r;
    }

    ai::RayTraceResult trace_hull(Vec3 start_g, Vec3 end_g, bool crouched) const noexcept override {
        ai::RayTraceResult r{};
        r.end_pos_g = end_g;
        if (!col_.valid()) return r;
        const auto tr = col_.trace_hull(start_g, end_g, crouched ? 3u : 1u);
        r.hit = tr.all_solid || tr.start_solid || tr.fraction < 0.99f;
        r.start_solid = tr.start_solid;
        r.fraction = tr.fraction;
        r.end_pos_g = tr.end_pos;
        r.plane_normal_g = tr.plane_normal;
        r.hit_entity_id = tr.hit_entity_id;
        return r;
    }

    i32 count_walls_between(Vec3 a_g, Vec3 b_g) const noexcept override {
        if (!col_.valid()) return 0;
        const auto tr = col_.trace_hull(a_g, b_g, 0u);
        return (tr.fraction < 0.98f) ? 1 : 0;
    }

    f32 sample_light_level(Vec3) const noexcept override { return 0.78f; }
    std::span<const ai::SmokeVolume> smoke_volumes() const noexcept override { return smokes_; }
    std::span<const ai::HazardVolume> hazard_volumes() const noexcept override { return {}; }

private:
    const physics::BspCollisionWorld& col_;
    f32 sim_time_s_ = 0.0f;
    std::span<const ai::SmokeVolume> smokes_;
};

bool is_primary_classname(std::string_view cls) noexcept {
    return cls == "weapon_ak47" || cls == "weapon_m4a1" || cls == "weapon_awp" ||
           cls == "weapon_mp5navy" || cls == "weapon_famas" || cls == "weapon_galil" ||
           cls == "weapon_aug" || cls == "weapon_sg552" || cls == "weapon_scout" ||
           cls == "weapon_p90" || cls == "weapon_ump45" || cls == "weapon_mac10" ||
           cls == "weapon_tmp" || cls == "weapon_m3" || cls == "weapon_xm1014" ||
           cls == "weapon_m249" || cls == "weapon_g3sg1" || cls == "weapon_sg550";
}

[[nodiscard]] bool is_pistol_classname(std::string_view cls) noexcept {
    return cls == "weapon_glock18" || cls == "weapon_usp" || cls == "weapon_deagle" ||
           cls == "weapon_p228" || cls == "weapon_fiveseven" || cls == "weapon_elite";
}

[[nodiscard]] bool has_line_of_sight(
    const physics::BspCollisionWorld& col,
    Vec3 a,
    Vec3 b
) noexcept {
    if (!col.valid()) {
        return true;
    }
    const physics::TraceResult tr = col.trace_hull(a, b, 0u);
    return tr.fraction >= 0.99f && !tr.all_solid;
}

void push_sound(
    CsMatchEvents& events,
    std::string_view path,
    Vec3 pos_g,
    f32 volume = 0.85f,
    bool spatial = true
) {
    CsSoundEvent ev{};
    ev.sound_path = std::string(path);
    ev.pos_g = pos_g;
    ev.volume = volume;
    ev.spatial = spatial;
    events.sounds.push_back(std::move(ev));
}

void push_kill_feed(
    CsMatchEvents& events,
    std::string_view killer,
    std::string_view victim,
    std::string_view weapon,
    bool headshot,
    u8 killer_team,
    u8 victim_team,
    std::string_view weapon_classname = {}
) {
    CsKillFeedEntry entry{};
    entry.killer = std::string(killer);
    entry.victim = std::string(victim);
    entry.weapon = std::string(weapon);
    entry.weapon_classname = std::string(weapon_classname);
    entry.headshot = headshot;
    entry.killer_team = killer_team;
    entry.victim_team = victim_team;
    entry.formatted = entry.killer + " [" + entry.weapon + "]" + (headshot ? " (HS) " : " ") + entry.victim;
    events.kill_feed.push_back(std::move(entry));
}

[[nodiscard]] u64 pack_nav_grid_key(i32 gx, i32 gy, i32 gz) noexcept {
    constexpr i64 kOffset = 1048576; // 2^20
    const u64 ux = static_cast<u64>(static_cast<i64>(gx) + kOffset) & 0x1FFFFFu;
    const u64 uy = static_cast<u64>(static_cast<i64>(gy) + kOffset) & 0x1FFFFFu;
    const u64 uz = static_cast<u64>(static_cast<i64>(gz) + kOffset) & 0x1FFFFFu;
    return (ux << 42u) | (uy << 21u) | uz;
}

} // namespace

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
    const formats::BspWorldMesh& bsp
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
        } else if (cls == "hostage_entity") {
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
                const std::string mdl = get_kv_str(ent.kv, "model");
                h.model_path = (!mdl.empty() && mdl[0] != '*') ? mdl : std::string("models/hostage.mdl");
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
            }
        } else if (cls == "func_plat" || cls == "func_platrot") {
            Vec3 mins{};
            Vec3 maxs{};
            if (extract_brush_volume(ent, 64.0f, mins, maxs)) {
                const f32 cx = 0.5f * (mins.x + maxs.x);
                const f32 cy = 0.5f * (mins.y + maxs.y);
                const f32 height_kv = get_kv_float(ent.kv, "height", 0.0f);
                const f32 travel = (height_kv > 1.0f)
                    ? height_kv
                    : std::max(16.0f, (maxs.z - mins.z) - 8.0f);
                extra_nav_seeds_.push_back({cx, cy, maxs.z + 38.0f});
                extra_nav_seeds_.push_back({cx, cy, maxs.z + travel + 38.0f});
            }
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
    for (const auto& vol : rescue_zones_) {
        if (point_in_aabb(pos_g, vol.mins_g, vol.maxs_g)) {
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

    // 2. Counter-Terrorist defusal logic
    const bool can_defuse = (player_team == kCsTeamCT) &&
                            bomb_.c4_planted &&
                            holding_use &&
                            (vec_dist(player_pos_g, bomb_.c4_pos_g) <= kC4DefuseRange);
    if (can_defuse) {
        if (!bomb_.defusing_active) {
            bomb_.defusing_active = true;
            bomb_.defuse_progress = 0.0f;
            push_sound(out_events, "weapons/c4_disarm.wav", bomb_.c4_pos_g, 0.9f, true);
        }
        const f32 duration = has_defuse_kit ? kC4DefuseKitS : kC4DefuseNoKitS;
        bomb_.defuse_progress += safe_dt / duration;
        if (bomb_.defuse_progress >= 1.0f) {
            bomb_.c4_planted = false;
            bomb_.defusing_active = false;
            bomb_.defuse_progress = 0.0f;
            out_events.bomb_defused = true;
            push_sound(out_events, "radio/bombdef.wav", bomb_.c4_pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been defused!");
            return;
        }
    } else {
        bomb_.defusing_active = false;
        bomb_.defuse_progress = 0.0f;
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
    h.following_player = !h.following_player;
    if (h.following_player) {
        h.following_bot_id = -1;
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

    bool rescued_any_this_tick = false;

    for (auto& h : hostages_) {
        if (!h.alive || h.rescued || h.is_chicken) {
            continue;
        }

        bool has_target = false;
        Vec3 target_g{};
        if (h.following_player) {
            if (!player_alive) {
                h.following_player = false;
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
            }
        }

        bool moved_xy = false;
        if (has_target) {
            const Vec3 diff = math::sub(target_g, h.origin_g);
            const f32 dist_xy = std::sqrt(diff.x * diff.x + diff.y * diff.y);
            if (dist_xy > kHostageFollowDist && dist_xy < 1400.0f) {
                const Vec3 wish_xy{diff.x / dist_xy, diff.y / dist_xy, 0.0f};
                Vec3 h_vel{0.0f, 0.0f, h.vel_z};
                move_actor_with_collision(h.origin_g, h_vel, wish_xy, kHostageMoveSpeed, col, safe_dt);
                h.vel_z = h_vel.z;
                h.yaw_rad = std::atan2(wish_xy.y, wish_xy.x);
                h.anim_phase = std::fmod(h.anim_phase + safe_dt * 3.0f, 1000.0f);
                moved_xy = true;
            }
        }
        if (!moved_xy && col.valid()) {
            Vec3 h_vel{0.0f, 0.0f, h.vel_z};
            move_actor_with_collision(h.origin_g, h_vel, {0.0f, 0.0f, 0.0f}, 0.0f, col, safe_dt);
            h.vel_z = h_vel.z;
        }

        if (is_in_rescue_zone(h.origin_g)) {
            h.rescued = true;
            h.following_player = false;
            h.following_bot_id = -1;
            rescued_any_this_tick = true;
            out_events.hostage_rescued_count += 1;
            out_events.hostage_rescued_reward += 1000;
            if (player_team == kCsTeamCT) {
                out_events.cash_delta += 1000;
                out_events.hud_messages.push_back("Hostage has been rescued! +$1000");
            } else {
                out_events.hud_messages.push_back("Hostage has been rescued!");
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
    const physics::BspCollisionWorld* col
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
    CsMatchEvents& out_events
) {
    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    std::vector<CsPickupResult> picked;

    bool cur_has_primary = has_primary;
    bool cur_has_pistol = has_pistol;

    for (auto it = dropped_weapons_.begin(); it != dropped_weapons_.end();) {
        if (it->pickup_cooldown_s > 0.0f) {
            it->pickup_cooldown_s = std::max(0.0f, it->pickup_cooldown_s - safe_dt);
        }

        const bool in_range = (it->pickup_cooldown_s <= 0.0f) &&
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
    bool friendly_fire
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
            push_sound(out_events, "weapons/explode3.wav", g.pos_g, 1.0f, true);
            out_events.he_explosion_positions_g.push_back(g.pos_g);
            alert_sound(g.pos_g, g.owner_team, 1100.0f);

            // Damage local player
            const f32 p_dist = vec_dist(player_eye_g, g.pos_g);
            if (p_dist < kHeBlastRadius) {
                f32 falloff = 1.0f - (p_dist / kHeBlastRadius);
                if (!has_line_of_sight(col, g.pos_g, player_eye_g)) {
                    falloff *= 0.35f;
                }
                const f32 dmg = kHeMaxDamage * falloff;
                if (dmg > 1.0f) {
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
                            bot.id, dmg, false, killer_label, "HE Grenade", out_events, 0.65f, g.owner_team, &col, "weapon_hegrenade"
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

            // Blind nearby bots with LOS
            for (auto& bot : bots_) {
                if (!bot.alive) {
                    continue;
                }
                const Vec3 bot_eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + kEyeHeightOffset};
                const f32 d = vec_dist(bot_eye, g.pos_g);
                if (d < 1200.0f && has_line_of_sight(col, g.pos_g, bot_eye)) {
                    const f32 factor = std::clamp(1.0f - (d / 1200.0f), 0.15f, 1.0f);
                    bot.blind_timer = std::max(bot.blind_timer, 1.5f + factor * 3.0f);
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

// ============================================================================
// 5. Offline CS Bots & Automatic BSP NavGraph
// ============================================================================

void CsMatchSystem::build_nav_graph(const physics::BspCollisionWorld& col) {
    nav_nodes_.clear();
    ai_nav_graph_.clear();
    {
        std::vector<Vec3> seeds;
        seeds.reserve(
            t_spawns_.size() + ct_spawns_.size() + bomb_sites_.size() +
            rescue_zones_.size() + buy_zones_.size() + hostages_.size() +
            extra_nav_seeds_.size() + dm_pickups_.size()
        );
        for (const auto& sp : t_spawns_) seeds.push_back(sp.origin_g);
        for (const auto& sp : ct_spawns_) seeds.push_back(sp.origin_g);
        for (const auto& bs : bomb_sites_) seeds.push_back(bs.center_g);
        for (const auto& hz : rescue_zones_) seeds.push_back(hz.center_g);
        for (const auto& bz : buy_zones_) seeds.push_back(bz.center_g);
        for (const auto& h : hostages_) seeds.push_back(h.origin_g);
        for (const auto& es : extra_nav_seeds_) seeds.push_back(es);
        for (const auto& pk : dm_pickups_) seeds.push_back(pk.origin_g);
        if (!seeds.empty() && col.valid()) {
            ai::NavGraphConfig cfg{};
            cfg.grid_step = 64.0f;
            cfg.max_nodes = 4096;
            cfg.max_link_dist = 136.0f;
            ai_nav_graph_.build_from_bsp(col, seeds, cfg);
        }
    }
    nav_build_attempted_ = true;

    if (!col.valid()) {
        return;
    }

    const auto try_settle_node = [&](Vec3 probe, Vec3& out_settled) -> bool {
        physics::TraceResult floor_tr = col.trace_hull(
            {probe.x, probe.y, probe.z + 16.0f},
            {probe.x, probe.y, probe.z - 96.0f},
            1u
        );
        if (floor_tr.all_solid || floor_tr.start_solid) {
            floor_tr = col.trace_hull(
                probe,
                {probe.x, probe.y, probe.z - 96.0f},
                1u
            );
        }
        if (floor_tr.all_solid || floor_tr.start_solid || floor_tr.fraction >= 1.0f) {
            return false;
        }
        if (floor_tr.plane_normal.z < 0.65f) {
            return false;
        }
        const Vec3 settled{floor_tr.end_pos.x, floor_tr.end_pos.y, floor_tr.end_pos.z + 1.0f};
        const physics::TraceResult clear_tr = col.trace_hull(settled, settled, 1u);
        if (clear_tr.all_solid || clear_tr.start_solid) {
            return false;
        }
        out_settled = settled;
        return true;
    };

    const auto can_traverse_edge = [&](Vec3 a, Vec3 b) -> bool {
        if (std::abs(a.z - b.z) > kNavMaxZDiff) {
            return false;
        }
        const Vec3 lo = (a.z <= b.z) ? a : b;
        const Vec3 hi = (a.z <= b.z) ? b : a;

        const physics::TraceResult direct = col.trace_hull(lo, hi, 1u);
        if (!direct.all_solid && !direct.start_solid && direct.fraction >= 0.98f) {
            return true;
        }

        const Vec3 lo_up{lo.x, lo.y, lo.z + kStepHeight};
        const Vec3 hi_up{hi.x, hi.y, hi.z + kStepHeight};
        const physics::TraceResult up_tr = col.trace_hull(lo, lo_up, 1u);
        if (up_tr.all_solid || up_tr.start_solid || up_tr.fraction < 0.85f) {
            return false;
        }
        const physics::TraceResult step_tr = col.trace_hull(up_tr.end_pos, hi_up, 1u);
        return !step_tr.all_solid && !step_tr.start_solid && step_tr.fraction >= 0.98f;
    };

    std::unordered_set<u64> visited;
    visited.reserve(kNavMaxNodes * 2u);
    std::queue<std::size_t> bfs_queue;

    const auto add_seed = [&](Vec3 p) -> bool {
        if (nav_nodes_.size() >= kNavMaxNodes) {
            return false;
        }
        Vec3 settled{};
        if (!try_settle_node(p, settled)) {
            return false;
        }
        const i32 gx = static_cast<i32>(std::lround(settled.x / kNavGridStep));
        const i32 gy = static_cast<i32>(std::lround(settled.y / kNavGridStep));
        const i32 gz = static_cast<i32>(std::lround(settled.z / 72.0f));
        const u64 key = pack_nav_grid_key(gx, gy, gz);
        if (!visited.insert(key).second) {
            return false;
        }
        NavNode node{};
        node.pos_g = settled;
        const std::size_t idx = nav_nodes_.size();
        nav_nodes_.push_back(std::move(node));
        bfs_queue.push(idx);
        return true;
    };

    for (const auto& sp : ct_spawns_) {
        (void)add_seed(sp.origin_g);
    }
    for (const auto& sp : t_spawns_) {
        (void)add_seed(sp.origin_g);
    }
    for (const auto& vol : bomb_sites_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& h : hostages_) {
        (void)add_seed(h.origin_g);
    }
    for (const auto& vol : rescue_zones_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& vol : buy_zones_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& es : extra_nav_seeds_) {
        if (!add_seed(es)) {
            (void)add_seed({es.x, es.y, es.z + 36.0f});
        }
    }
    if (nav_nodes_.empty()) {
        (void)add_seed({0.0f, 0.0f, 40.0f});
    }

    constexpr std::array<std::array<i32, 2>, 4> kDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};

    while (!bfs_queue.empty() && nav_nodes_.size() < kNavMaxNodes) {
        const std::size_t cur_idx = bfs_queue.front();
        bfs_queue.pop();
        const Vec3 cur = nav_nodes_[cur_idx].pos_g;
        const i32 cur_gx = static_cast<i32>(std::lround(cur.x / kNavGridStep));
        const i32 cur_gy = static_cast<i32>(std::lround(cur.y / kNavGridStep));
        const i32 cur_gz = static_cast<i32>(std::lround(cur.z / 72.0f));

        for (const auto& d : kDirs) {
            if (nav_nodes_.size() >= kNavMaxNodes) {
                break;
            }
            const i32 ngx = cur_gx + d[0];
            const i32 ngy = cur_gy + d[1];
            const u64 pre_key = pack_nav_grid_key(ngx, ngy, cur_gz);
            if (visited.find(pre_key) != visited.end()) {
                continue;
            }

            const Vec3 cand{
                static_cast<f32>(ngx) * kNavGridStep,
                static_cast<f32>(ngy) * kNavGridStep,
                cur.z
            };
            Vec3 settled{};
            if (!try_settle_node(cand, settled)) {
                visited.insert(pre_key);
                continue;
            }
            if (!can_traverse_edge(cur, settled)) {
                continue;
            }

            const i32 settled_gz = static_cast<i32>(std::lround(settled.z / 72.0f));
            const u64 settled_key = pack_nav_grid_key(ngx, ngy, settled_gz);
            if (!visited.insert(settled_key).second) {
                continue;
            }
            visited.insert(pre_key);

            NavNode node{};
            node.pos_g = settled;
            const std::size_t new_idx = nav_nodes_.size();
            nav_nodes_.push_back(std::move(node));
            bfs_queue.push(new_idx);
        }
    }

    // Connect nearby walkable nodes with clear horizontal + 18u-step traces
    const std::size_t count = nav_nodes_.size();
    const f32 connect_dist_sq = kNavConnectDist * kNavConnectDist;
    for (std::size_t i = 0; i < count; ++i) {
        const Vec3 pi = nav_nodes_[i].pos_g;
        for (std::size_t j = i + 1u; j < count; ++j) {
            const Vec3 pj = nav_nodes_[j].pos_g;
            if (std::abs(pi.z - pj.z) > kNavMaxZDiff) {
                continue;
            }
            const f32 d2 = vec_len_sq(math::sub(pi, pj));
            if (d2 > connect_dist_sq || d2 < 1.0f) {
                continue;
            }
            if (can_traverse_edge(pi, pj)) {
                nav_nodes_[i].neighbors.push_back(static_cast<u16>(j));
                nav_nodes_[j].neighbors.push_back(static_cast<u16>(i));
            }
        }
    }

    // Pre-reserve A* scratch buffers so subsequent find_nav_path() calls perform zero heap allocations
    nav_g_score_.reserve(count);
    nav_came_from_.reserve(count);
    nav_closed_.reserve(count);
    nav_open_.reserve(count * 2u);
    nav_chain_.reserve(count);
}

bool CsMatchSystem::find_nav_path(Vec3 from_g, Vec3 to_g, std::vector<Vec3>& out_path) const {
    out_path.clear();
    if (!ai_nav_graph_.empty()) {
        const i32 start_n = ai_nav_graph_.nearest_node(from_g, nullptr, 384.0f);
        const i32 goal_n = ai_nav_graph_.nearest_node(to_g, nullptr, 384.0f);
        if (start_n >= 0 && goal_n >= 0) {
            std::vector<i32> node_ids;
            if (ai_nav_graph_.find_path({start_n, goal_n, 0u, 0.5f, false, {}}, node_ids)) {
                out_path.reserve(node_ids.size() + 1u);
                for (i32 nid : node_ids) {
                    out_path.push_back(ai_nav_graph_.node(nid).origin_g);
                }
                out_path.push_back(to_g);
                return true;
            }
        }
    }
    if (nav_nodes_.empty()) {
        return false;
    }

    const auto nearest_node = [&](Vec3 p) -> std::size_t {
        std::size_t best_idx = 0u;
        f32 best_score = std::numeric_limits<f32>::max();
        for (std::size_t i = 0; i < nav_nodes_.size(); ++i) {
            const Vec3 d = math::sub(nav_nodes_[i].pos_g, p);
            const f32 score = d.x * d.x + d.y * d.y + 4.0f * d.z * d.z;
            if (score < best_score) {
                best_score = score;
                best_idx = i;
            }
        }
        return best_idx;
    };

    const std::size_t start_idx = nearest_node(from_g);
    const std::size_t goal_idx = nearest_node(to_g);
    if (start_idx == goal_idx) {
        out_path.push_back(to_g);
        return true;
    }

    const std::size_t n = nav_nodes_.size();
    constexpr u16 kInvalidParent = 0xFFFFu;
    nav_g_score_.assign(n, std::numeric_limits<f32>::max());
    nav_came_from_.assign(n, kInvalidParent);
    nav_closed_.assign(n, 0u);
    nav_open_.clear();

    const auto open_cmp = [](const NavOpenEntry& a, const NavOpenEntry& b) noexcept {
        return a.f > b.f;
    };

    const Vec3 goal_pos = nav_nodes_[goal_idx].pos_g;
    nav_g_score_[start_idx] = 0.0f;
    nav_open_.push_back(NavOpenEntry{vec_dist(nav_nodes_[start_idx].pos_g, goal_pos), static_cast<u16>(start_idx)});
    std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);

    bool reached = false;
    while (!nav_open_.empty()) {
        std::pop_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
        const NavOpenEntry cur = nav_open_.back();
        nav_open_.pop_back();
        const std::size_t u = static_cast<std::size_t>(cur.idx);
        if (nav_closed_[u] != 0u) {
            continue;
        }
        if (u == goal_idx) {
            reached = true;
            break;
        }
        nav_closed_[u] = 1u;

        const Vec3 pu = nav_nodes_[u].pos_g;
        for (const u16 nb_u16 : nav_nodes_[u].neighbors) {
            const std::size_t v = static_cast<std::size_t>(nb_u16);
            if (v >= n || nav_closed_[v] != 0u) {
                continue;
            }
            const f32 tentative_g = nav_g_score_[u] + vec_dist(pu, nav_nodes_[v].pos_g);
            if (tentative_g < nav_g_score_[v]) {
                nav_came_from_[v] = static_cast<u16>(u);
                nav_g_score_[v] = tentative_g;
                const f32 f = tentative_g + vec_dist(nav_nodes_[v].pos_g, goal_pos);
                nav_open_.push_back(NavOpenEntry{f, nb_u16});
                std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
            }
        }
    }

    if (!reached) {
        return false;
    }

    nav_chain_.clear();
    std::size_t cur = goal_idx;
    while (cur != start_idx && nav_chain_.size() <= n) {
        nav_chain_.push_back(static_cast<u16>(cur));
        const u16 p = nav_came_from_[cur];
        if (p == kInvalidParent) {
            return false;
        }
        cur = static_cast<std::size_t>(p);
    }
    nav_chain_.push_back(static_cast<u16>(start_idx));
    std::reverse(nav_chain_.begin(), nav_chain_.end());

    std::size_t first_idx = 0u;
    if (nav_chain_.size() > 1u && vec_dist_xy(from_g, nav_nodes_[nav_chain_[0]].pos_g) <= kNavWaypointReach) {
        first_idx = 1u;
    }
    out_path.reserve(nav_chain_.size() - first_idx + 1u);
    for (std::size_t i = first_idx; i < nav_chain_.size(); ++i) {
        out_path.push_back(nav_nodes_[nav_chain_[i]].pos_g);
    }
    if (out_path.empty() || vec_dist_xy(out_path.back(), to_g) > 24.0f) {
        out_path.push_back(to_g);
    }
    return true;
}

void CsMatchSystem::assign_bot_goal(CsBot& bot, Vec3 goal_g, bool force_repath) {
    bot.goal_g = goal_g;
    if ((!ai_nav_graph_.empty() || !nav_nodes_.empty()) && vec_dist_xy(bot.pos_g, goal_g) > kNavGoalThreshold) {
        if (force_repath || bot.nav_path.empty() || bot.path_recalc_timer <= 0.0f) {
            bot.nav_path.clear();
            bot.nav_path_idx = 0u;
            (void)find_nav_path(bot.pos_g, goal_g, bot.nav_path);
            bot.path_recalc_timer = kBotPathRecalcIntervalS;
        }
    } else {
        bot.nav_path.clear();
        bot.nav_path_idx = 0u;
    }
}

void CsMatchSystem::alert_sound(Vec3 pos_g, u8 source_team, f32 hear_radius) {
    if (hear_radius <= 0.0f) {
        return;
    }
    for (auto& bot : bots_) {
        if (!bot.alive || bot.blind_timer > 0.0f || bot.has_active_target) {
            continue;
        }
        if (!deathmatch_ffa_ && source_team != kCsTeamNone && bot.team == source_team) {
            continue;
        }
        if (vec_dist(bot.pos_g, pos_g) <= hear_radius) {
            bot.investigate_pos_g = pos_g;
            bot.investigate_timer = 4.5f;
            bot.los_check_timer = 0.0f;
            assign_bot_goal(bot, pos_g);
        }
    }
}

void CsMatchSystem::try_play_radio(u8 team, std::string_view wav, Vec3 pos_g, CsMatchEvents& out_events) {
    if (deathmatch_ffa_) {
        return;
    }
    const std::size_t idx = (team < radio_cooldown_s_.size()) ? static_cast<std::size_t>(team) : 0u;
    if (radio_cooldown_s_[idx] > 0.0f) {
        return;
    }
    radio_cooldown_s_[idx] = kRadioCooldownS;
    push_sound(out_events, wav, pos_g, 0.85f, true);
}

CsMatchSystem::BotWeaponStats CsMatchSystem::weapon_stats_for(std::string_view classname) noexcept {
    // Half-Life 1 Deathmatch weapons (used when deathmatch_ffa_ is active)
    if (classname == "weapon_crowbar") {
        return {"weapon_crowbar", "Crowbar", "models/w_crowbar.mdl", "weapons/cbar_miss1.wav",
                0, 0, 0, 25.0f, 0.80f, 0.45f, 0.0f, 68.0f, false, true};
    }
    if (classname == "weapon_9mmhandgun") {
        return {"weapon_9mmhandgun", "9mm Handgun", "models/w_9mmhandgun.mdl", "weapons/pl_gun3.wav",
                0, 17, 68, 12.0f, 0.50f, 0.22f, 2.0f, 1600.0f, false, false};
    }
    if (classname == "weapon_9mmar") {
        return {"weapon_9mmar", "MP5", "models/w_9mmar.mdl", "weapons/hks1.wav",
                0, 50, 150, 14.0f, 0.58f, 0.10f, 2.2f, 2100.0f, true, false};
    }
    if (classname == "weapon_shotgun") {
        return {"weapon_shotgun", "Shotgun", "models/w_shotgun.mdl", "weapons/sbarrel1.wav",
                0, 8, 32, 38.0f, 0.65f, 0.78f, 2.6f, 1200.0f, false, false};
    }
    if (classname == "weapon_357") {
        return {"weapon_357", ".357 Magnum", "models/w_357.mdl", "weapons/357_shot1.wav",
                0, 6, 36, 40.0f, 0.85f, 0.75f, 2.5f, 2400.0f, false, false};
    }
    if (classname == "weapon_crossbow") {
        return {"weapon_crossbow", "Crossbow", "models/w_crossbow.mdl", "weapons/xbow_fire1.wav",
                0, 5, 25, 50.0f, 0.90f, 1.10f, 2.8f, 2800.0f, false, false};
    }
    if (classname == "weapon_gauss") {
        return {"weapon_gauss", "Tau Cannon", "models/w_gauss.mdl", "weapons/gauss2.wav",
                0, 40, 100, 24.0f, 0.80f, 0.20f, 2.2f, 2600.0f, true, false};
    }
    if (classname == "weapon_egon") {
        return {"weapon_egon", "Gluon Gun", "models/w_egon.mdl", "weapons/egon_run3.wav",
                0, 40, 100, 16.0f, 0.82f, 0.12f, 2.2f, 2000.0f, true, false};
    }
    if (classname == "weapon_rpg") {
        return {"weapon_rpg", "RPG", "models/w_rpg.mdl", "weapons/rocketfire1.wav",
                0, 1, 5, 90.0f, 0.90f, 1.45f, 2.5f, 2600.0f, true, false};
    }
    if (classname == "weapon_knife") {
        return {"weapon_knife", "Knife", "models/w_knife.mdl", "weapons/knife_slash1.wav",
                0, 0, 0, 35.0f, 0.85f, 0.50f, 0.0f, 68.0f, false, true};
    }
    if (classname == "weapon_ak47") {
        return {"weapon_ak47", "AK-47", "models/w_ak47.mdl", "weapons/ak47-1.wav",
                2500, 30, 90, 34.0f, 0.775f, 0.105f, 2.5f, 2800.0f, true, false};
    }
    if (classname == "weapon_m4a1") {
        return {"weapon_m4a1", "M4A1", "models/w_m4a1.mdl", "weapons/m4a1_unsil-1.wav",
                3100, 30, 90, 31.0f, 0.70f, 0.095f, 2.6f, 2800.0f, true, false};
    }
    if (classname == "weapon_awp") {
        return {"weapon_awp", "AWP", "models/w_awp.mdl", "weapons/awp1.wav",
                4750, 10, 30, 105.0f, 0.975f, 1.45f, 3.6f, 3600.0f, true, false};
    }
    if (classname == "weapon_mp5navy") {
        return {"weapon_mp5navy", "MP5 Navy", "models/w_mp5.mdl", "weapons/mp5-1.wav",
                1500, 30, 120, 22.0f, 0.55f, 0.085f, 2.4f, 1800.0f, true, false};
    }
    if (classname == "weapon_famas") {
        return {"weapon_famas", "FAMAS", "models/w_famas.mdl", "weapons/famas-1.wav",
                2250, 25, 90, 28.0f, 0.70f, 0.095f, 2.8f, 2400.0f, true, false};
    }
    if (classname == "weapon_galil") {
        return {"weapon_galil", "Galil", "models/w_galil.mdl", "weapons/galil-1.wav",
                2000, 35, 90, 29.0f, 0.775f, 0.095f, 2.6f, 2400.0f, true, false};
    }
    if (classname == "weapon_deagle") {
        return {"weapon_deagle", "Desert Eagle", "models/w_deagle.mdl", "weapons/deagle-1.wav",
                650, 7, 35, 48.0f, 0.93f, 0.26f, 2.2f, 2000.0f, false, false};
    }
    if (classname == "weapon_usp") {
        return {"weapon_usp", "USP .45", "models/w_usp.mdl", "weapons/usp_unsil-1.wav",
                500, 12, 100, 26.0f, 0.52f, 0.16f, 2.3f, 1700.0f, false, false};
    }
    return {"weapon_glock18", "Glock 18", "models/w_glock18.mdl", "weapons/glock18-2.wav",
            400, 20, 120, 21.0f, 0.48f, 0.15f, 2.2f, 1600.0f, false, false};
}

void CsMatchSystem::set_bot_difficulty(int difficulty) noexcept {
    settings_.bot_difficulty = std::clamp(difficulty, 0, 3);
    const auto tier = static_cast<ai::BotDifficulty>(settings_.bot_difficulty);
    for (auto& b : bots_) {
        const i8 saved_morale = b.ai_agent.personality().morale;
        b.ai_agent.personality() = ai::generate_personality(tier, static_cast<u32>(b.id * 977 + 17));
        b.ai_agent.personality().morale = saved_morale;
    }
}

std::string CsMatchSystem::resolve_bot_sound(std::string_view cs_sound) const {
    if (!deathmatch_ffa_) {
        return std::string(cs_sound);
    }
    // Remap CS-only weapon sounds to HL1 equivalents, while preserving authentic HL1 weapon sounds!
    if (cs_sound == "weapons/knife_slash1.wav") return "weapons/cbar_miss1.wav";
    if (cs_sound == "weapons/glock18-2.wav" || cs_sound == "weapons/usp_unsil-1.wav" ||
        cs_sound == "weapons/usp1.wav") return "weapons/pl_gun3.wav";
    if (cs_sound == "weapons/awp1.wav" || cs_sound == "weapons/deagle-1.wav") return "weapons/357_shot1.wav";
    if (cs_sound == "items/9mmclip1.wav") return "weapons/reload1.wav";
    if (cs_sound == "weapons/ak47-1.wav" || cs_sound == "weapons/m4a1_unsil-1.wav" ||
        cs_sound == "weapons/m4a1-1.wav" || cs_sound == "weapons/mp5-1.wav" ||
        cs_sound == "weapons/famas-1.wav" || cs_sound == "weapons/galil-1.wav") {
        return "weapons/hks1.wav";
    }
    if (cs_sound.rfind("player/die", 0) == 0 || cs_sound.rfind("player/death", 0) == 0) {
        static constexpr std::array<const char*, 4> kHl1Pain = {
            "player/pl_pain2.wav", "player/pl_pain4.wav", "player/pl_pain5.wav", "player/pl_pain6.wav"
        };
        return kHl1Pain[static_cast<std::size_t>(rng_state_) % kHl1Pain.size()];
    }
    return std::string(cs_sound);
}

Vec3 CsMatchSystem::pick_dm_spawn(Vec3 avoid_pos_g, f32& out_yaw) noexcept {
    const auto& pool = !t_spawns_.empty() ? t_spawns_ : ct_spawns_;
    if (pool.empty()) {
        out_yaw = 0.0f;
        const f32 ang = static_cast<f32>(dm_spawn_cursor_++) * 1.1f;
        return {std::cos(ang) * 160.0f, std::sin(ang) * 160.0f, 40.0f};
    }
    const std::size_t n = pool.size();
    std::size_t best_idx = (dm_spawn_cursor_++) % n;
    if (n > 1u) {
        // Prefer a rotating spawnpoint that isn't right on top of avoid_pos_g
        f32 best_dist = -1.0f;
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t idx = (best_idx + k) % n;
            const f32 d = vec_dist(pool[idx].origin_g, avoid_pos_g);
            if (d > 96.0f) {
                best_idx = idx;
                dm_spawn_cursor_ = (idx + 1u) % n;
                break;
            }
            if (d > best_dist) {
                best_dist = d;
                best_idx = idx;
            }
        }
    }
    out_yaw = pool[best_idx].yaw_rad;
    return pool[best_idx].origin_g;
}

Vec3 CsMatchSystem::pick_spawn_for_team(u8 team, std::size_t index, f32& out_yaw) const noexcept {
    const auto& primary = (deathmatch_ffa_ || team != kCsTeamCT) ? t_spawns_ : ct_spawns_;
    const auto& fallback = (deathmatch_ffa_ || team != kCsTeamCT) ? ct_spawns_ : t_spawns_;
    if (!primary.empty()) {
        const auto& sp = primary[index % primary.size()];
        out_yaw = sp.yaw_rad;
        return sp.origin_g;
    }
    if (!fallback.empty()) {
        const auto& sp = fallback[index % fallback.size()];
        out_yaw = sp.yaw_rad;
        return sp.origin_g;
    }
    out_yaw = 0.0f;
    const f32 angle = static_cast<f32>(index) * 0.8f;
    const f32 side = (team == kCsTeamCT) ? 160.0f : -160.0f;
    return {side + std::cos(angle) * 48.0f, std::sin(angle) * 48.0f, 40.0f};
}

void CsMatchSystem::equip_bot_for_round(CsBot& bot) {
    const auto apply_weapon = [&](const BotWeaponStats& st) {
        bot.weapon_classname = st.classname;
        bot.weapon_name = st.display_name;
        bot.weapon_worldmodel = st.worldmodel;
        bot.clip = static_cast<i32>(st.clip_size);
        bot.max_clip = static_cast<i32>(st.clip_size);
    };

    bot.saving_weapon = false;
    bot.fake_defuse_timer = 0.0f;
    bot.last_fake_defuse_s = -100.0f;
    bot.tactical_intent = BotTacticalIntent::None;
    if (deathmatch_ffa_) {
        bot.has_he = false;
        bot.has_flash = false;
        bot.has_smoke = false;
        bot.has_defuse_kit = false;
        bot.has_satchel = !settings_.bot_knives_only && !settings_.bot_pistols_only && ((next_rand() % 3u) == 0u);
        bot.active_satchels = 0;
        bot.satchel_cooldown = 0.0f;
        if (settings_.bot_knives_only) {
            apply_weapon(weapon_stats_for("weapon_crowbar"));
            return;
        }
        if (settings_.bot_pistols_only) {
            apply_weapon(weapon_stats_for("weapon_9mmhandgun"));
            return;
        }
        static constexpr std::array<const char*, 6> kHl1DmWeapons = {
            "weapon_9mmar",
            "weapon_shotgun",
            "weapon_357",
            "weapon_crossbow",
            "weapon_gauss",
            "weapon_9mmhandgun"
        };
        const char* chosen = kHl1DmWeapons[next_rand() % kHl1DmWeapons.size()];
        apply_weapon(weapon_stats_for(chosen));
        return;
    }

    // v0.10.0 Phase 3: Team-aware CS 1.6 economy planner (FullBuy / Eco / ForceBuy)
    i32 team_money_sum = 0;
    i32 team_count = 0;
    i32 team_kits = 0;
    for (const auto& mate : bots_) {
        if (mate.team == bot.team) {
            team_money_sum += mate.money;
            ++team_count;
            if (mate.has_defuse_kit) ++team_kits;
        }
    }
    const i32 team_avg_money = (team_count > 0) ? (team_money_sum / team_count) : bot.money;
    const i32 loss_streak = (bot.team == kCsTeamT) ? t_loss_streak_ : ct_loss_streak_;
    u32 buy_rng = next_rand();
    const bool map_has_bomb_sites = has_bomb_sites();
    const ai::CsBuyPlan plan = ai::plan_cs_buy(
        bot.team,
        bot.money,
        team_avg_money,
        loss_streak,
        is_primary_classname(bot.weapon_classname),
        bot.armor >= 80.0f,
        bot.has_helmet,
        bot.has_defuse_kit || !map_has_bomb_sites,
        map_has_bomb_sites ? team_kits : 99,
        settings_.bot_knives_only,
        settings_.bot_pistols_only,
        bot.ai_agent.personality(),
        buy_rng,
        bot.has_he,
        bot.has_flash,
        bot.has_smoke
    );
    bot.money = std::max(0, bot.money - plan.total_cost);
    if (plan.buy_armor) bot.armor = 100.0f;
    if (plan.buy_helmet) bot.has_helmet = true;
    if (plan.buy_defuse_kit && has_bomb_sites()) bot.has_defuse_kit = true;
    if (plan.buy_he) bot.has_he = true;
    if (plan.buy_flash) bot.has_flash = true;
    if (plan.buy_smoke) bot.has_smoke = true;
    if (plan.weapon_classname != nullptr) {
        apply_weapon(weapon_stats_for(plan.weapon_classname));
    } else if (bot.weapon_classname.empty()) {
        apply_weapon(weapon_stats_for(bot.team == kCsTeamCT ? "weapon_usp" : "weapon_glock18"));
    } else {
        apply_weapon(weapon_stats_for(bot.weapon_classname));
    }
    if (settings_.bot_knives_only) {
        bot.has_he = false;
        bot.has_flash = false;
        bot.has_smoke = false;
    }
}

i32 CsMatchSystem::add_bot(u8 team, u8 player_team, bool spawn_alive) {
    if (static_cast<int>(bots_.size()) >= kMaxBots) {
        return -1;
    }

    u8 assigned_team = team;
    if (assigned_team != kCsTeamT && assigned_team != kCsTeamCT) {
        int t_count = (player_team == kCsTeamT) ? 1 : 0;
        int ct_count = (player_team == kCsTeamCT) ? 1 : 0;
        for (const auto& b : bots_) {
            if (b.team == kCsTeamT) ++t_count;
            else if (b.team == kCsTeamCT) ++ct_count;
        }
        assigned_team = (t_count <= ct_count) ? kCsTeamT : kCsTeamCT;
    }

    CsBot bot{};
    bot.id = next_bot_id_++;
    bot.team = assigned_team;

    const std::size_t name_idx = static_cast<std::size_t>(bot.id - 1) % kBotRosterNames.size();
    bot.name = std::string(kBotRosterNames[name_idx]);
    bot.health = spawn_alive ? 100.0f : 0.0f;
    bot.armor = 0.0f;
    bot.alive = spawn_alive;
    bot.crouching = false;
    bot.anim_state = spawn_alive ? CsBotAnimState::Idle : CsBotAnimState::Dead;
    bot.death_timer = 0.0f;
    bot.money = 800;

    std::size_t team_idx = 0;
    for (const auto& b : bots_) {
        if (b.team == assigned_team) {
            ++team_idx;
        }
    }
    bot.model_variant = static_cast<u8>(team_idx % 4u);
    bot.pos_g = deathmatch_ffa_ ? pick_dm_spawn({}, bot.yaw_rad) : pick_spawn_for_team(assigned_team, team_idx, bot.yaw_rad);
    bot.ai_agent.init(
        bot.id,
        static_cast<ai::BotDifficulty>(std::clamp(settings_.bot_difficulty, 0, 3)),
        next_rand(),
        bot.yaw_rad * (180.0f / math::kPi)
    );
    bot.last_pos_g = bot.pos_g;
    equip_bot_for_round(bot);
    assign_bot_goal(bot, pick_bot_goal(bot));
    bot.strafe_dir = ((bot.id & 1) == 0) ? 1.0f : -1.0f;
    bot.steer_dir = ((bot.id & 1) == 0) ? 1.0f : -1.0f;
    bot.detour_timer = 0.0f;
    bot.strafe_timer = rand_range(0.4f, 1.1f);
    bot.burst_timer = 0.0f;
    bot.burst_shots = 0;
    bot.alt_fire_cooldown = 1.2f;
    bot.grenade_cooldown = 8.0f;
    bot.investigate_timer = 0.0f;
    bot.has_active_target = false;
    bot.los_check_timer = static_cast<f32>(bot.id % 5) * 0.016f;
    bot.path_recalc_timer = static_cast<f32>(bot.id % 6) * 0.075f;
    bot.cached_enemy_visible = false;
    bot.cached_enemy_is_player = false;
    bot.cached_enemy_bot_id = -1;
    bot.cached_enemy_pos_g = {};

    bots_.push_back(std::move(bot));
    settings_.bot_quota = static_cast<int>(bots_.size());
    return bots_.back().id;
}

void CsMatchSystem::set_bot_quota(int n, u8 local_team) {
    const int target = std::clamp(n, 0, kMaxBots);
    settings_.bot_quota = target;

    while (static_cast<int>(bots_.size()) > target) {
        if (bots_.back().has_c4 && !bomb_.c4_planted) {
            drop_bot_gear(bots_.back());
        }
        bots_.pop_back();
    }

    while (static_cast<int>(bots_.size()) < target) {
        int t_total = (local_team == kCsTeamT) ? 1 : 0;
        int ct_total = (local_team == kCsTeamCT) ? 1 : 0;
        for (const auto& b : bots_) {
            if (b.team == kCsTeamT) ++t_total;
            else if (b.team == kCsTeamCT) ++ct_total;
        }
        const u8 pick_team = (t_total <= ct_total) ? kCsTeamT : kCsTeamCT;
        (void)add_bot(pick_team);
    }
    settings_.bot_quota = static_cast<int>(bots_.size());
}

int CsMatchSystem::kick_bots(std::string_view filter) {
    const std::string low = to_lower_ascii(filter);
    int kicked = 0;

    if (low.empty() || low == "all") {
        for (auto& b : bots_) {
            if (b.has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(b);
            }
        }
        kicked = static_cast<int>(bots_.size());
        bots_.clear();
        settings_.bot_quota = 0;
        ai_squads_[0].reset();
        ai_squads_[1].reset();
        return kicked;
    }

    for (auto it = bots_.begin(); it != bots_.end();) {
        bool match = false;
        if (low == "t" || low == "terrorist" || low == "terrorists") {
            match = (it->team == kCsTeamT);
        } else if (low == "ct" || low == "counter-terrorist" || low == "counter-terrorists") {
            match = (it->team == kCsTeamCT);
        } else {
            const std::string bname = to_lower_ascii(it->name);
            match = (bname.find(low) != std::string::npos);
        }

        if (match) {
            if (it->has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(*it);
            }
            it = bots_.erase(it);
            ++kicked;
        } else {
            ++it;
        }
    }

    settings_.bot_quota = static_cast<int>(bots_.size());
    return kicked;
}

int CsMatchSystem::kill_all_bots() {
    int killed = 0;
    for (auto& b : bots_) {
        if (b.alive) {
            b.alive = false;
            b.health = 0.0f;
            b.crouching = false;
            b.anim_state = CsBotAnimState::Dead;
            b.death_timer = 0.0f;
            b.has_active_target = false;
            b.cached_enemy_visible = false;
            b.cached_enemy_is_player = false;
            b.cached_enemy_bot_id = -1;
            b.investigate_timer = 0.0f;
            b.nav_path.clear();
            b.nav_path_idx = 0u;
            if (b.has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(b);
            }
            b.has_c4 = false;
            ++killed;
        }
    }
    return killed;
}

void CsMatchSystem::reset_bots_for_new_round(
    bool reset_scores,
    int start_money,
    u8 winning_team,
    int t_loss_streak,
    int ct_loss_streak
) {
    t_loss_streak_ = std::max(0, t_loss_streak);
    ct_loss_streak_ = std::max(0, ct_loss_streak);
    dropped_weapons_.clear();
    grenades_.clear();
    radio_cooldown_s_ = {{0.0f, 0.0f, 0.0f}};

    // Reset hostages back to their home positions
    for (auto& h : hostages_) {
        h.origin_g = h.home_origin_g;
        h.health = h.is_chicken ? 15.0f : 100.0f;
        h.alive = true;
        h.rescued = false;
        h.following_player = false;
        h.following_bot_id = -1;
        h.anim_phase = 0.0f;
        h.vel_z = 0.0f;
    }

    const bool keep_player_c4 = bomb_.player_has_c4;
    reset_bomb_state(keep_player_c4);

    // Reserve spawn slot 0 on each team for the local player so teammates never spawn inside you
    std::size_t t_idx = (t_spawns_.size() > 1u) ? 1u : 0u;
    std::size_t ct_idx = (ct_spawns_.size() > 1u) ? 1u : 0u;
    std::vector<std::size_t> t_bot_indices;

    for (std::size_t i = 0; i < bots_.size(); ++i) {
        auto& b = bots_[i];
        if (reset_scores) {
            b.kills = 0;
            b.deaths = 0;
            b.money = std::clamp(start_money, 0, 16000);
            b.weapon_classname = (b.team == kCsTeamCT) ? "weapon_usp" : "weapon_glock18";
            b.armor = 0.0f;
            b.has_helmet = false;
            b.has_defuse_kit = false;
            b.has_he = false;
            b.has_flash = false;
            b.has_smoke = false;
        } else {
            if (!b.alive) {
                // Dead bots lose primary and gear
                b.weapon_classname = (b.team == kCsTeamCT) ? "weapon_usp" : "weapon_glock18";
                b.armor = 0.0f;
                b.has_helmet = false;
                b.has_defuse_kit = false;
                b.has_he = false;
                b.has_flash = false;
                b.has_smoke = false;
            }
            int round_bonus = b.alive ? 2400 : 1400;
            if (winning_team == kCsTeamT || winning_team == kCsTeamCT) {
                if (b.team == winning_team) {
                    round_bonus = 3250;
                } else {
                    const int streak = std::clamp(
                        (b.team == kCsTeamT) ? t_loss_streak : ct_loss_streak, 0, 4
                    );
                    round_bonus = 1400 + 500 * streak;
                }
            }
            b.money = std::min(16000, b.money + round_bonus);
        }

        b.alive = true;
        b.health = 100.0f;
        b.crouching = false;
        b.anim_state = CsBotAnimState::Idle;
        b.death_timer = 0.0f;
        b.has_c4 = false;
        b.vel_g = {};
        b.fire_cooldown = 0.0f;
        b.reload_timer = 0.0f;
        b.reaction_timer = 0.0f;
        b.burst_timer = 0.0f;
        b.burst_shots = 0;
        b.grenade_cooldown = 8.0f;
        b.investigate_pos_g = {};
        b.investigate_timer = 0.0f;
        b.nav_path.clear();
        b.nav_path_idx = 0u;
        b.stuck_timer = 0.0f;
        b.plant_timer = 0.0f;
        b.defuse_timer = 0.0f;
        b.blind_timer = 0.0f;
        b.detour_timer = 0.0f;
        b.has_active_target = false;
        b.roam_timer = rand_range(2.0f, 5.0f);

        if (deathmatch_ffa_) {
            b.pos_g = pick_dm_spawn(b.pos_g, b.yaw_rad);
        } else {
            const std::size_t sp_idx = (b.team == kCsTeamCT) ? ct_idx++ : t_idx++;
            b.pos_g = pick_spawn_for_team(b.team, sp_idx, b.yaw_rad);
        }
        b.last_pos_g = b.pos_g;
        equip_bot_for_round(b);

        if (b.team == kCsTeamT) {
            t_bot_indices.push_back(i);
        }
    }

    // Give C4 to one Terrorist bot if map has bomb sites and player does not carry C4
    if (has_bomb_sites() && !bomb_.player_has_c4 && !t_bot_indices.empty()) {
        const std::size_t carrier = t_bot_indices[next_rand() % t_bot_indices.size()];
        bots_[carrier].has_c4 = true;
    }

    for (auto& b : bots_) {
        b.cached_enemy_visible = false;
        b.cached_enemy_is_player = false;
        b.cached_enemy_bot_id = -1;
        b.cached_enemy_pos_g = {};
        assign_bot_goal(b, pick_bot_goal(b), true);
        b.los_check_timer = static_cast<f32>(b.id % 5) * 0.016f;
        b.path_recalc_timer = static_cast<f32>(b.id % 6) * 0.075f;
    }
}

Vec3 CsMatchSystem::pick_bot_goal(const CsBot& bot) {
    // HL1 DM Bounty Coalition cooperative search (#30): converge on shared LKP or fan out across uncleared sectors!
    if (deathmatch_ffa_ && bounty_coalition_enabled_ && ai_squads_[0].bounty().active &&
        ai_squads_[0].bounty().target_entity_id != bot.id) {
        const i32 bid = ai_squads_[0].bounty().target_entity_id;
        std::array<ai::SquadThreatRecord, ai::SquadBlackboard::kMaxThreats> threats{};
        const std::size_t n_threats = ai_squads_[0].collect_deliverable_threats(ai_sim_time_s_, threats);
        for (std::size_t ti = 0; ti < n_threats; ++ti) {
            if (threats[ti].target_entity_id == bid &&
                (ai_sim_time_s_ - threats[ti].report_time_s) <= 6.0f &&
                !ai_squads_[0].is_sector_recently_cleared(threats[ti].pos_g, ai_sim_time_s_, 180.0f, 4.0f)) {
                return threats[ti].pos_g;
            }
        }
        // Pick an uncleared nav node (or spawnpoint) spread away from other coalition teammates' goals
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>((bot.id * 37 + next_rand()) % n_graph);
            for (std::size_t probe = 0; probe < std::min<std::size_t>(n_graph, 48u); ++probe) {
                const std::size_t idx = (start + probe * 7u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                if (vec_dist_xy(bot.pos_g, cand) < 220.0f) continue;
                if (ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 260.0f, 12.0f)) continue;
                bool claimed = false;
                for (const auto& ob : bots_) {
                    if (ob.alive && ob.id != bot.id && ob.id != bid &&
                        vec_dist_xy(ob.goal_g, cand) < 220.0f) {
                        claimed = true;
                        break;
                    }
                }
                if (!claimed) return cand;
            }
        }
        if (!t_spawns_.empty()) {
            const std::size_t n = t_spawns_.size();
            for (std::size_t k = 0; k < n; ++k) {
                const Vec3 cand = t_spawns_[(static_cast<std::size_t>(bot.id) + k + next_rand()) % n].origin_g;
                if (!ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 240.0f, 12.0f)) {
                    return cand;
                }
            }
        }
    }

    // When detouring around an obstacle, prefer a reachable nav node over a blind point inside a wall (#31)
    if (bot.detour_timer > 0.0f) {
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>(next_rand() % n_graph);
            for (std::size_t k = 0; k < std::min<std::size_t>(n_graph, 24u); ++k) {
                const std::size_t idx = (start + k * 5u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                const f32 d = vec_dist_xy(bot.pos_g, cand);
                if (d >= 160.0f && d <= 520.0f && std::abs(cand.z - bot.pos_g.z) <= 96.0f) {
                    return cand;
                }
            }
        }
        const f32 ang = bot.yaw_rad + bot.steer_dir * rand_range(1.1f, 2.2f);
        const f32 dist = rand_range(200.0f, 340.0f);
        return {
            bot.pos_g.x + std::cos(ang) * dist,
            bot.pos_g.y + std::sin(ang) * dist,
            bot.pos_g.z
        };
    }

    if (bot.team == kCsTeamT) {
        if (bomb_.c4_planted) {
            // Guard planted C4 from slight offset
            return {
                bomb_.c4_pos_g.x + rand_range(-120.0f, 120.0f),
                bomb_.c4_pos_g.y + rand_range(-120.0f, 120.0f),
                bomb_.c4_pos_g.z + 28.0f
            };
        }
        // Steer T bots toward dropped C4 if nobody is carrying it
        if (!bomb_.player_has_c4) {
            bool any_bot_has_c4 = false;
            for (const auto& other : bots_) {
                if (other.alive && other.has_c4) {
                    any_bot_has_c4 = true;
                    break;
                }
            }
            if (!any_bot_has_c4) {
                for (const auto& dw : dropped_weapons_) {
                    if (dw.is_c4) {
                        return dw.pos_g;
                    }
                }
            }
        }
        if (!bomb_sites_.empty()) {
            const auto& site = bomb_sites_[next_rand() % bomb_sites_.size()];
            return site.center_g;
        }
        if (!hostages_.empty()) {
            std::vector<const CsHostage*> valid_h;
            for (const auto& h : hostages_) {
                if (!h.is_chicken) valid_h.push_back(&h);
            }
            if (!valid_h.empty()) {
                return valid_h[next_rand() % valid_h.size()]->origin_g;
            }
        }
        if (!ct_spawns_.empty()) {
            return ct_spawns_[next_rand() % ct_spawns_.size()].origin_g;
        }
    } else {
        if (bomb_.c4_planted) {
            return {bomb_.c4_pos_g.x, bomb_.c4_pos_g.y, bomb_.c4_pos_g.z + 28.0f};
        }
        if (!hostages_.empty()) {
            // Head toward an unrescued alive hostage, or rescue zone if escorting one
            for (const auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && h.following_bot_id == bot.id && !rescue_zones_.empty()) {
                    return rescue_zones_[0].center_g;
                }
            }
            for (const auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && !h.following_player && h.following_bot_id < 0) {
                    return h.origin_g;
                }
            }
        }
        if (!bomb_sites_.empty()) {
            const auto& site = bomb_sites_[next_rand() % bomb_sites_.size()];
            return site.center_g;
        }
        if (!t_spawns_.empty()) {
            return t_spawns_[next_rand() % t_spawns_.size()].origin_g;
        }
    }

    return {
        bot.pos_g.x + rand_range(-320.0f, 320.0f),
        bot.pos_g.y + rand_range(-320.0f, 320.0f),
        bot.pos_g.z
    };
}

void CsMatchSystem::move_actor_with_collision(
    Vec3& pos_g,
    Vec3& vel_g,
    Vec3 wish_dir_xy,
    f32 speed,
    const physics::BspCollisionWorld& col,
    f32 dt
) const noexcept {
    vel_g.x = wish_dir_xy.x * speed;
    vel_g.y = wish_dir_xy.y * speed;
    vel_g.z -= kGravityGoldSrc * dt;

    if (!col.valid()) {
        pos_g.x += vel_g.x * dt;
        pos_g.y += vel_g.y * dt;
        vel_g.z = 0.0f;
        return;
    }

    // Horizontal move with step-up (18u) and wall slide
    const Vec3 horiz_end{pos_g.x + vel_g.x * dt, pos_g.y + vel_g.y * dt, pos_g.z};
    const physics::TraceResult tr = col.trace_hull(pos_g, horiz_end, 1u);
    if (tr.fraction >= 0.99f && !tr.all_solid) {
        pos_g = tr.end_pos;
    } else {
        // Attempt step-up
        const Vec3 up_pos{pos_g.x, pos_g.y, pos_g.z + kStepHeight};
        const physics::TraceResult up_tr = col.trace_hull(pos_g, up_pos, 1u);
        const Vec3 step_end{up_tr.end_pos.x + vel_g.x * dt, up_tr.end_pos.y + vel_g.y * dt, up_tr.end_pos.z};
        const physics::TraceResult step_tr = col.trace_hull(up_tr.end_pos, step_end, 1u);
        if (step_tr.fraction > tr.fraction + 0.05f && !step_tr.all_solid) {
            const Vec3 down_end{step_tr.end_pos.x, step_tr.end_pos.y, step_tr.end_pos.z - kStepHeight - 2.0f};
            const physics::TraceResult down_tr = col.trace_hull(step_tr.end_pos, down_end, 1u);
            pos_g = down_tr.end_pos;
        } else {
            // 2-pass wall slide so bots glide smoothly off 90-degree corners instead of snagging (#31)
            pos_g = tr.end_pos;
            f32 remain = (1.0f - tr.fraction) * dt;
            Vec3 cur_vel{vel_g.x, vel_g.y, 0.0f};
            Vec3 hit_n = tr.plane_normal;
            for (int pass = 0; pass < 2 && remain > 1e-4f; ++pass) {
                const f32 vn = cur_vel.x * hit_n.x + cur_vel.y * hit_n.y;
                cur_vel.x -= hit_n.x * vn;
                cur_vel.y -= hit_n.y * vn;
                const Vec3 slide_end{pos_g.x + cur_vel.x * remain, pos_g.y + cur_vel.y * remain, pos_g.z};
                const physics::TraceResult slide_tr = col.trace_hull(pos_g, slide_end, 1u);
                if (!slide_tr.all_solid) {
                    pos_g = slide_tr.end_pos;
                }
                if (slide_tr.fraction >= 0.99f || slide_tr.all_solid) {
                    break;
                }
                remain *= (1.0f - slide_tr.fraction);
                hit_n = slide_tr.plane_normal;
            }
        }
    }

    // Gravity / jump arc / floor snap (do not clamp upward jump velocity into the floor!)
    const f32 snap_down = (vel_g.z > 10.0f) ? 0.0f : 2.0f;
    const Vec3 vert_end{pos_g.x, pos_g.y, pos_g.z + vel_g.z * dt - snap_down};
    const physics::TraceResult floor_tr = col.trace_hull(pos_g, vert_end, 1u);
    if (!floor_tr.all_solid) {
        pos_g = floor_tr.end_pos;
        if (floor_tr.fraction < 1.0f) {
            if (vel_g.z <= 0.0f && floor_tr.plane_normal.z > 0.7f) {
                vel_g.z = 0.0f;
            } else if (vel_g.z > 0.0f && floor_tr.plane_normal.z < -0.5f) {
                vel_g.z = 0.0f; // Hit ceiling
            }
        }
    }
}

void CsMatchSystem::drop_bot_gear(CsBot& bot, const physics::BspCollisionWorld* col) {
    const auto st = weapon_stats_for(bot.weapon_classname);
    if (st.is_primary) {
        (void)drop_weapon(
            st.classname,
            st.display_name,
            st.worldmodel,
            {bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 24.0f},
            static_cast<int>(bot.clip),
            st.reserve_size / 2,
            false,
            0.35f,
            col
        );
    }
    if (bot.has_c4 && !bomb_.c4_planted) {
        bot.has_c4 = false;
        (void)drop_weapon(
            "weapon_c4",
            "C4 Explosive",
            "models/w_backpack.mdl",
            {bot.pos_g.x + 8.0f, bot.pos_g.y, bot.pos_g.z - 24.0f},
            0,
            0,
            true,
            0.35f,
            col
        );
    }
}


bool CsMatchSystem::step_bot_plant(
    CsBot& bot,
    const physics::BspCollisionWorld& col,
    bool nearby_threat,
    f32 dt,
    CsMatchEvents& out_events
) {
    bool in_or_near_site = is_in_bomb_site(bot.pos_g);
    if (!in_or_near_site) {
        for (const auto& site : bomb_sites_) {
            if (bot.pos_g.x >= site.mins_g.x - 32.0f && bot.pos_g.x <= site.maxs_g.x + 32.0f &&
                bot.pos_g.y >= site.mins_g.y - 32.0f && bot.pos_g.y <= site.maxs_g.y + 32.0f &&
                bot.pos_g.z >= site.mins_g.z - 48.0f && bot.pos_g.z <= site.maxs_g.z + 64.0f) {
                in_or_near_site = true;
                break;
            }
        }
    }
    if (bot.team == kCsTeamT && bot.has_c4 && !bomb_.c4_planted && !nearby_threat && in_or_near_site) {
        bot.weapon_worldmodel = "models/w_c4.mdl";
        bot.crouching = true;
        bot.anim_state = CsBotAnimState::Plant;
        if (bot.plant_timer <= 0.0f) {
            push_sound(out_events, "weapons/c4_plant.wav", bot.pos_g, 0.9f, true);
        }
        bot.plant_timer += dt;
        if (bot.plant_timer >= kC4PlantDurationS) {
            bot.plant_timer = 0.0f;
            bot.has_c4 = false;
            bot.crouching = false;
            bot.weapon_worldmodel = weapon_stats_for(bot.weapon_classname).worldmodel;
            bomb_.c4_planted = true;
            Vec3 c4_floor{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 34.0f};
            if (col.valid()) {
                const auto ftr = col.trace_hull(bot.pos_g, {bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 128.0f}, 0u);
                if (ftr.fraction < 1.0f) {
                    c4_floor = {ftr.end_pos.x, ftr.end_pos.y, ftr.end_pos.z + 1.5f};
                }
            }
            bomb_.c4_pos_g = c4_floor;
            bomb_.c4_timer_s = c4_duration_s_;
            bomb_.c4_beep_timer_s = 1.0f;
            out_events.bomb_planted = true;
            push_sound(out_events, "radio/bombpl.wav", bot.pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been planted!");
        }
        return true;
    }
    bot.plant_timer = 0.0f;
    return false;
}

bool CsMatchSystem::step_bot_defuse(
    CsBot& bot,
    bool nearby_threat,
    f32 dt,
    CsMatchEvents& out_events
) {
    if (bot.team == kCsTeamCT && bomb_.c4_planted && !nearby_threat &&
        vec_dist(bot.pos_g, bomb_.c4_pos_g) <= (kC4DefuseRange + 24.0f)) {
        if (bot.fake_defuse_timer > 0.0f) {
            bot.fake_defuse_timer -= dt;
            if (bot.fake_defuse_timer <= 0.0f) {
                bot.fake_defuse_timer = 0.0f;
                bot.defuse_timer = 0.0f;
                bot.crouching = false;
                return false;
            }
            bot.crouching = true;
            bot.anim_state = CsBotAnimState::Defuse;
            bot.tactical_intent = BotTacticalIntent::Defusing;
            return true;
        }

        if (bot.defuse_timer <= 0.0f) {
            const i32 alive_t = alive_t_bots();
            const i32 alive_ct = alive_ct_bots();
            const ai::CsDefuseDecision dplan = ai::evaluate_cs_defuse_mindgame(
                bomb_.c4_timer_s,
                bot.has_defuse_kit,
                alive_t,
                alive_ct,
                bot.has_active_target || bot.investigate_timer > 0.0f,
                ai_sim_time_s_ - bot.last_fake_defuse_s,
                bot.ai_agent.rng_state()
            );
            if (dplan.plan == ai::CsDefusePlan::AbortNoTime) {
                bot.saving_weapon = true;
                bot.tactical_intent = BotTacticalIntent::Saving;
                return false;
            }
            push_sound(out_events, "weapons/c4_disarm.wav", bomb_.c4_pos_g, 0.9f, true);
            if (dplan.plan == ai::CsDefusePlan::FakeDefuse) {
                bot.fake_defuse_timer = dplan.fake_duration_s;
                bot.last_fake_defuse_s = ai_sim_time_s_;
                bot.crouching = true;
                bot.anim_state = CsBotAnimState::Defuse;
                bot.tactical_intent = BotTacticalIntent::Defusing;
                return true;
            }
        }

        bot.crouching = true;
        bot.anim_state = CsBotAnimState::Defuse;
        bot.tactical_intent = BotTacticalIntent::Defusing;
        bot.defuse_timer += dt;
        const f32 needed = bot.has_defuse_kit ? kC4DefuseKitS : kC4DefuseNoKitS;
        if (bot.defuse_timer >= needed) {
            bot.defuse_timer = 0.0f;
            bot.crouching = false;
            bomb_.c4_planted = false;
            bomb_.defusing_active = false;
            bomb_.defuse_progress = 0.0f;
            out_events.bomb_defused = true;
            push_sound(out_events, "radio/bombdef.wav", bomb_.c4_pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been defused!");
        }
        return true;
    }
    bot.defuse_timer = 0.0f;
    bot.fake_defuse_timer = 0.0f;
    return false;
}

void CsMatchSystem::step_bots(
    const physics::BspCollisionWorld& col,
    Vec3 player_pos_g,
    Vec3 player_eye_g,
    u8 player_team,
    bool player_alive,
    bool frozen,
    f32 dt,
    CsMatchEvents& out_events
) {
    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    if (safe_dt <= 0.0f || bots_.empty()) {
        return;
    }

    for (f32& cd : radio_cooldown_s_) {
        if (cd > 0.0f) {
            cd = std::max(0.0f, cd - safe_dt);
        }
    }

    // Always advance death timers for fallen bots so corpse animations/fades progress cleanly
    for (auto& bot : bots_) {
        if (!bot.alive) {
            bot.anim_state = CsBotAnimState::Dead;
            bot.death_timer += safe_dt;
            if (deathmatch_ffa_ && bot.death_timer >= 3.0f) {
                bot.alive = true;
                bot.health = 100.0f;
                bot.armor = 0.0f;
                bot.crouching = false;
                bot.anim_state = CsBotAnimState::Idle;
                bot.death_timer = 0.0f;
                bot.vel_g = {};
                bot.fire_cooldown = 0.25f;
                bot.reload_timer = 0.0f;
                bot.reaction_timer = 0.0f;
                bot.burst_timer = 0.0f;
                bot.burst_shots = 0;
                bot.alt_fire_cooldown = 1.2f;
                bot.has_active_target = false;
                bot.cached_enemy_visible = false;
                bot.cached_enemy_is_player = false;
                bot.cached_enemy_bot_id = -1;
                bot.nav_path.clear();
                bot.nav_path_idx = 0u;
                bot.pos_g = pick_dm_spawn(bot.pos_g, bot.yaw_rad);
                bot.last_pos_g = bot.pos_g;
                equip_bot_for_round(bot);
                assign_bot_goal(bot, pick_bot_goal(bot), true);
            }
        }
    }

    ai_sim_time_s_ += safe_dt;
    ++ai_tick_frame_;
    ai_nav_graph_.decay_danger(safe_dt);
    ai_nav_graph_.decay_reservations(safe_dt);
    ai_squads_[0].tick_prune(ai_sim_time_s_);
    ai_squads_[1].tick_prune(ai_sim_time_s_);
    if (deathmatch_ffa_ && !dm_pickups_.empty()) {
        dm_item_tracker_.sync_from_pickups(dm_pickups_, ai_sim_time_s_);
    }

    if (frozen || settings_.bot_stop) {
        for (auto& bot : bots_) {
            if (bot.alive) {
                bot.vel_g = {};
                bot.anim_state = CsBotAnimState::Idle;
            }
        }
        return;
    }

    // Build shared smoke volumes + AI world view + live target list for Perception & DM Bounty Coalition
    std::vector<ai::SmokeVolume> active_smokes;
    for (const auto& g : grenades_) {
        if (g.kind == CsGrenade::Kind::Smoke && g.detonated && g.smoke_life_s > 0.0f) {
            active_smokes.push_back({g.pos_g, kSmokeRadius, std::clamp(g.smoke_life_s / 3.0f, 0.25f, 1.0f)});
        }
    }
    BspAiWorldView ai_world(col, ai_sim_time_s_, active_smokes);

    std::vector<ai::BotTargetView> ai_targets;
    ai_targets.reserve(bots_.size() + 1u);
    {
        ai::BotTargetView pv{};
        pv.entity_id = 0; // Human player sentinel
        pv.team = player_team;
        pv.alive = player_alive;
        pv.origin_g = player_pos_g;
        pv.health = player_alive ? 100.0f : 0.0f;
        pv.weapon_threat = 1.25f;
        pv.frags = player_frags_;
        pv.kill_streak = player_kill_streak_;
        ai_targets.push_back(pv);
    }
    for (const auto& ob : bots_) {
        ai::BotTargetView bv{};
        bv.entity_id = ob.id;
        bv.team = ob.team;
        bv.alive = ob.alive;
        bv.crouched = ob.crouching;
        bv.origin_g = ob.pos_g;
        bv.velocity_g = ob.vel_g;
        bv.health = ob.health;
        bv.armor = ob.armor;
        bv.weapon_threat = (ob.weapon_classname == "weapon_awp" || ob.weapon_classname == "weapon_rpg") ? 1.8f : 1.0f;
        bv.frags = ob.kills;
        bv.kill_streak = ob.kill_streak;
        ai_targets.push_back(bv);
    }

    // HL1 Deathmatch ONLY: Anti-Snowball Bounty Coalition against a dominant top fragger.
    // Strictly disabled in Counter-Strike (!deathmatch_ffa_) and non-HL1 DM modes (#32).
    i32 active_bounty_id = -1;
    f32 coalition_truce = 1.0f;
    if (deathmatch_ffa_ && bounty_coalition_enabled_) {
        ai::BountyCoalitionConfig bcfg{};
        if (ai_squads_[0].update_dm_bounty_coalition(ai_targets, ai_sim_time_s_, bcfg)) {
            const i32 bid = ai_squads_[0].bounty().target_entity_id;
            std::string_view leader_name = player_name_;
            if (bid > 0) {
                if (const CsBot* lb = find_bot(bid)) leader_name = lb->name;
            }
            (void)ai_squads_[0].request_bark(ai::BarkEvent::BountyTarget, -1, bid, ai_sim_time_s_);
            out_events.hud_messages.push_back(
                ai::format_bounty_callout(leader_name, ai_squads_[0].bounty().target_frags)
            );
        }
        if (ai_squads_[0].bounty().active) {
            active_bounty_id = ai_squads_[0].bounty().target_entity_id;
            coalition_truce = bcfg.truce_aggro_scale;
        }
    } else {
        ai_squads_[0].clear_bounty();
        ai_squads_[1].clear_bounty();
    }

    // bot_freeze: freeze movement while allowing human-like spring aim tracking!
    if (settings_.bot_freeze) {
        for (auto& bot : bots_) {
            if (!bot.alive) continue;
            bot.vel_g = {};
            bot.anim_state = CsBotAnimState::Idle;
            const Vec3 eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + kEyeHeightOffset};
            bot.ai_agent.perception().update_vision(
                ai_world, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
                eye, bot.ai_agent.motor().yaw_deg(), bot.ai_agent.motor().pitch_deg(),
                ai_targets, safe_dt, active_bounty_id, coalition_truce
            );
            if (const auto* tm = bot.ai_agent.perception().select_primary_target(ai_sim_time_s_)) {
                bot.ai_agent.motor().step_aim(
                    bot.ai_agent.personality(), eye,
                    {tm->last_known_pos_g.x, tm->last_known_pos_g.y, tm->last_known_pos_g.z + 42.0f},
                    0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
                );
                bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
            }
        }
        return;
    }

    // Lazily build BSP NavGraph on first active tick if not already built
    if (ai_nav_graph_.empty() && nav_nodes_.empty() && !nav_build_attempted_ && col.valid()) {
        build_nav_graph(col);
        if (!ai_nav_graph_.empty() || !nav_nodes_.empty()) {
            for (auto& bot : bots_) {
                if (bot.alive && bot.nav_path.empty() && vec_dist_xy(bot.pos_g, bot.goal_g) > kNavGoalThreshold) {
                    assign_bot_goal(bot, bot.goal_g);
                }
            }
        }
    }

    // Difficulty parameters: Easy(0), Normal(1), Hard(2), Expert(3)
    constexpr std::array<f32, 4> kReactionTimes = {{0.45f, 0.28f, 0.16f, 0.08f}};
    constexpr std::array<f32, 4> kBaseAccuracy  = {{0.24f, 0.40f, 0.58f, 0.76f}};
    constexpr std::array<f32, 4> kHeadshotRate  = {{0.06f, 0.13f, 0.22f, 0.34f}};
    constexpr std::array<f32, 4> kFireRateScale = {{1.55f, 1.25f, 1.05f, 0.92f}};
    constexpr std::array<f32, 4> kCrouchChance  = {{0.00f, 0.25f, 0.40f, 0.55f}};

    const std::size_t diff_idx = static_cast<std::size_t>(std::clamp(settings_.bot_difficulty, 0, 3));
    const f32 reaction_base = kReactionTimes[diff_idx];
    const f32 base_acc = kBaseAccuracy[diff_idx];
    const f32 hs_rate = kHeadshotRate[diff_idx];
    const f32 rof_scale = kFireRateScale[diff_idx];
    const f32 crouch_chance = kCrouchChance[diff_idx];

    for (std::size_t i = 0; i < bots_.size(); ++i) {
        CsBot& bot = bots_[i];
        if (!bot.alive) {
            continue;
        }

        const auto wstats = weapon_stats_for(bot.weapon_classname);
        bot.weapon_worldmodel = wstats.worldmodel;
        if (bot.max_clip <= 0 && wstats.clip_size > 0) {
            bot.max_clip = static_cast<i32>(wstats.clip_size);
        }

        if (bot.fire_cooldown > 0.0f) {
            bot.fire_cooldown = std::max(0.0f, bot.fire_cooldown - safe_dt);
        }
        if (bot.blind_timer > 0.0f) {
            bot.blind_timer = std::max(0.0f, bot.blind_timer - safe_dt);
        }
        if (bot.detour_timer > 0.0f) {
            bot.detour_timer = std::max(0.0f, bot.detour_timer - safe_dt);
        }
        if (bot.burst_timer > 0.0f) {
            bot.burst_timer = std::max(0.0f, bot.burst_timer - safe_dt);
        }
        if (bot.grenade_cooldown > 0.0f) {
            bot.grenade_cooldown = std::max(0.0f, bot.grenade_cooldown - safe_dt);
        }
        if (bot.alt_fire_cooldown > 0.0f) {
            bot.alt_fire_cooldown = std::max(0.0f, bot.alt_fire_cooldown - safe_dt);
        }
        if (bot.satchel_cooldown > 0.0f) {
            bot.satchel_cooldown = std::max(0.0f, bot.satchel_cooldown - safe_dt);
        }
        if (bot.coalition_clear_timer > 0.0f) {
            bot.coalition_clear_timer = std::max(0.0f, bot.coalition_clear_timer - safe_dt);
        }
        if (bot.investigate_timer > 0.0f) {
            bot.investigate_timer = std::max(0.0f, bot.investigate_timer - safe_dt);
        }
        if (bot.los_check_timer > 0.0f) {
            bot.los_check_timer = std::max(0.0f, bot.los_check_timer - safe_dt);
        }
        if (bot.path_recalc_timer > 0.0f) {
            bot.path_recalc_timer = std::max(0.0f, bot.path_recalc_timer - safe_dt);
        }
        if (bot.reload_timer > 0.0f) {
            bot.reload_timer -= safe_dt;
            if (bot.reload_timer <= 0.0f) {
                bot.reload_timer = 0.0f;
                bot.clip = (bot.max_clip > 0) ? bot.max_clip : static_cast<i32>(wstats.clip_size);
            }
        }

        const Vec3 bot_eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + kEyeHeightOffset};
        if (bot.blind_timer <= 0.0f) {
            bot.ai_agent.perception().update_vision(
                ai_world, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
                bot_eye, bot.ai_agent.motor().yaw_deg(), bot.ai_agent.motor().pitch_deg(),
                ai_targets, safe_dt, active_bounty_id, coalition_truce
            );
        }

        // 1. Staggered target acquisition (~13 Hz LOS scan; live cached tracking between scans)
        bool has_enemy = false;
        bool enemy_is_player = false;
        i32 enemy_bot_id = -1;
        Vec3 enemy_pos{};
        const f32 max_sight_range = std::min(wstats.max_range, kBotMaxSightRange);
        f32 best_enemy_dist = max_sight_range;

        if (bot.blind_timer > 0.0f) {
            bot.cached_enemy_visible = false;
            bot.cached_enemy_is_player = false;
            bot.cached_enemy_bot_id = -1;
        } else if (bot.los_check_timer <= 0.0f) {
            bot.los_check_timer = kBotLosCheckIntervalS;

            const bool coalition_member = (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id);
            if (player_alive && (!coalition_member || active_bounty_id == 0) &&
                (deathmatch_ffa_ || (player_team != kCsTeamNone && player_team != bot.team))) {
                const f32 dist_sq = vec_len_sq(math::sub(bot_eye, player_eye_g));
                if (dist_sq <= kBotMaxSightRangeSq && dist_sq < best_enemy_dist * best_enemy_dist &&
                    !is_line_blocked_by_smoke(bot_eye, player_eye_g) &&
                    has_line_of_sight(col, bot_eye, player_eye_g)) {
                    best_enemy_dist = std::sqrt(dist_sq);
                    has_enemy = true;
                    enemy_is_player = true;
                    enemy_bot_id = -1;
                    enemy_pos = player_pos_g;
                }
            }

            for (const auto& other : bots_) {
                if (!other.alive || other.id == bot.id || (!deathmatch_ffa_ && other.team == bot.team)) {
                    continue;
                }
                if (coalition_member && other.id != active_bounty_id) {
                    continue; // Strict coalition truce: never shoot fellow hunters while bounty is active (#30)
                }
                const Vec3 other_eye{other.pos_g.x, other.pos_g.y, other.pos_g.z + kEyeHeightOffset};
                const f32 dist_sq = vec_len_sq(math::sub(bot_eye, other_eye));
                if (dist_sq > kBotMaxSightRangeSq || dist_sq >= best_enemy_dist * best_enemy_dist) {
                    continue;
                }
                if (!is_line_blocked_by_smoke(bot_eye, other_eye) &&
                    has_line_of_sight(col, bot_eye, other_eye)) {
                    best_enemy_dist = std::sqrt(dist_sq);
                    has_enemy = true;
                    enemy_is_player = false;
                    enemy_bot_id = other.id;
                    enemy_pos = other.pos_g;
                }
            }

            bot.cached_enemy_visible = has_enemy;
            bot.cached_enemy_is_player = enemy_is_player;
            bot.cached_enemy_bot_id = enemy_bot_id;
            bot.cached_enemy_pos_g = enemy_pos;
        } else if (bot.cached_enemy_visible) {
            const f32 max_sight_sq = max_sight_range * max_sight_range;
            const bool coalition_member = (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id);
            if (bot.cached_enemy_is_player) {
                if (player_alive && (!coalition_member || active_bounty_id == 0) &&
                    (deathmatch_ffa_ || (player_team != kCsTeamNone && player_team != bot.team))) {
                    const f32 dist_sq = vec_len_sq(math::sub(bot_eye, player_eye_g));
                    if (dist_sq <= kBotMaxSightRangeSq && dist_sq < max_sight_sq) {
                        has_enemy = true;
                        enemy_is_player = true;
                        enemy_bot_id = -1;
                        enemy_pos = player_pos_g;
                        best_enemy_dist = std::sqrt(dist_sq);
                        bot.cached_enemy_pos_g = enemy_pos;
                    }
                }
            } else if (bot.cached_enemy_bot_id >= 0) {
                const CsBot* target_bot = find_bot(bot.cached_enemy_bot_id);
                if (target_bot != nullptr && target_bot->alive &&
                    (!coalition_member || target_bot->id == active_bounty_id) &&
                    (deathmatch_ffa_ || target_bot->team != bot.team)) {
                    const Vec3 target_eye{target_bot->pos_g.x, target_bot->pos_g.y, target_bot->pos_g.z + kEyeHeightOffset};
                    const f32 dist_sq = vec_len_sq(math::sub(bot_eye, target_eye));
                    if (dist_sq <= kBotMaxSightRangeSq && dist_sq < max_sight_sq) {
                        has_enemy = true;
                        enemy_is_player = false;
                        enemy_bot_id = target_bot->id;
                        enemy_pos = target_bot->pos_g;
                        best_enemy_dist = std::sqrt(dist_sq);
                        bot.cached_enemy_pos_g = enemy_pos;
                    }
                }
            }
            if (!has_enemy) {
                bot.cached_enemy_visible = false;
                bot.cached_enemy_is_player = false;
                bot.cached_enemy_bot_id = -1;
                bot.los_check_timer = 0.0f;
            }
        }

        const bool had_target = bot.has_active_target;
        bot.has_active_target = has_enemy;
        if (has_enemy) {
            bot.investigate_timer = 0.0f;
            if (!had_target) {
                try_play_radio(bot.team, "radio/enemys.wav", bot.pos_g, out_events);
            }
        }

        // 2. Objective interactions (Dropped C4 pickup / bomb plant / defuse / hostage escort)
        bool busy_with_objective = false;

        // T bot picking up dropped C4
        if (bot.team == kCsTeamT && !bot.has_c4 && !bomb_.c4_planted && !bomb_.player_has_c4) {
            for (auto dw_it = dropped_weapons_.begin(); dw_it != dropped_weapons_.end(); ++dw_it) {
                if (dw_it->is_c4 && dw_it->pickup_cooldown_s <= 0.0f &&
                    vec_dist(bot.pos_g, dw_it->pos_g) <= kPickupRadius) {
                    bot.has_c4 = true;
                    push_sound(out_events, "items/gunpickup2.wav", dw_it->pos_g, 0.85f, true);
                    dropped_weapons_.erase(dw_it);
                    if (!bomb_sites_.empty()) {
                        assign_bot_goal(bot, pick_bot_goal(bot));
                    }
                    break;
                }
            }
        }

        const bool nearby_threat = has_enemy && (best_enemy_dist < 420.0f);
        if (step_bot_plant(bot, col, nearby_threat, safe_dt, out_events)) {
            busy_with_objective = true;
        }
        if (step_bot_defuse(bot, nearby_threat, safe_dt, out_events)) {
            busy_with_objective = true;
        }

        // CT bot tagging nearby unrescued hostage
        if (bot.team == kCsTeamCT && !hostages_.empty()) {
            for (auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && !h.following_player && h.following_bot_id < 0 &&
                    vec_dist(bot.pos_g, h.origin_g) <= kHostageUseRange) {
                    h.following_bot_id = bot.id;
                    if (!rescue_zones_.empty()) {
                        assign_bot_goal(bot, rescue_zones_[0].center_g);
                    }
                    push_sound(out_events, kHostageSounds[next_rand() % kHostageSounds.size()], h.origin_g, 0.85f, true);
                    break;
                }
            }
        }

        // 3. Combat engagement (reaction delay, grenades, controlled bursts, reloads)
        bool fired_this_tick = false;
        bool want_counter_strafe = false;
        const u8 sq_slot = (bot.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        // In HL1 DM Bounty Coalition mode, prioritize the runaway leader when visible!
        if (deathmatch_ffa_ && active_bounty_id >= 0 && active_bounty_id != bot.id && bot.blind_timer <= 0.0f) {
            Vec3 bounty_pos{};
            bool bounty_vis = false;
            if (active_bounty_id == 0 && player_alive) {
                bounty_pos = player_pos_g;
                bounty_vis = !is_line_blocked_by_smoke(bot_eye, player_eye_g) && has_line_of_sight(col, bot_eye, player_eye_g);
            } else if (const CsBot* bb = find_bot(active_bounty_id); bb && bb->alive) {
                const Vec3 beye{bb->pos_g.x, bb->pos_g.y, bb->pos_g.z + kEyeHeightOffset};
                bounty_pos = bb->pos_g;
                bounty_vis = !is_line_blocked_by_smoke(bot_eye, beye) && has_line_of_sight(col, bot_eye, beye);
            }
            if (bounty_vis) {
                has_enemy = true;
                enemy_is_player = (active_bounty_id == 0);
                enemy_bot_id = enemy_is_player ? -1 : active_bounty_id;
                enemy_pos = bounty_pos;
                best_enemy_dist = vec_dist(bot.pos_g, bounty_pos);
            }
        }

        if (has_enemy) {
            const i32 target_id = enemy_is_player ? 0 : enemy_bot_id;
            ai_squads_[sq_slot].report_threat(bot.id, target_id, enemy_pos, {}, ai_sim_time_s_, 0.25f);
            bot.ai_agent.motor().push_target_sample(
                {enemy_pos.x, enemy_pos.y, enemy_pos.z + 42.0f}, ai_sim_time_s_, target_id
            );
            const Vec3 lagged = bot.ai_agent.motor().sample_lagged_target(
                ai_sim_time_s_, bot.ai_agent.personality().tracking_lag_s,
                {enemy_pos.x, enemy_pos.y, enemy_pos.z + 42.0f}
            );
            bot.ai_agent.motor().step_aim(
                bot.ai_agent.personality(), bot_eye, lagged,
                0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
            );
            bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
            bot.reaction_timer += safe_dt;
            const Vec3 to_enemy = math::sub(enemy_pos, bot.pos_g);

            // Update SquadBlackboard Engage1 / Trade slot & shadow peek state
            const bool is_engage1 = ai_squads_[sq_slot].reserve_slot(
                bot.id, target_id, ai::TacticalSlot::Engage1, ai_sim_time_s_, 3.5f
            );
            if (is_engage1) {
                const Vec3 fwd_xy{std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.0f};
                ai_squads_[sq_slot].update_engage1_shadow(
                    bot.id, target_id, bot.pos_g, fwd_xy, enemy_pos, ai_sim_time_s_
                );
                bot.tactical_intent = BotTacticalIntent::Engaging;
            } else if (ai_squads_[sq_slot].reserve_slot(
                           bot.id, target_id, ai::TacticalSlot::Trade, ai_sim_time_s_, 3.5f)) {
                bot.tactical_intent = BotTacticalIntent::Trading;
            }

            // v0.10.2 CS 1.6 Utility Lineup Planner (Pop-flash punished/LKP corners, Smoke sniper lanes, HE-flush)
            if (bot.reaction_timer >= reaction_base &&
                bot.reload_timer <= 0.0f &&
                bot.grenade_cooldown <= 0.0f &&
                (bot.has_he || bot.has_flash || bot.has_smoke)) {
                const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
                const bool angle_punished = ai_squads_[sq_slot].is_angle_recently_punished(
                    bot.pos_g, look_yaw_deg, ai_sim_time_s_
                );
                f32 lane_exposure = 0.0f;
                if (!ai_nav_graph_.empty()) {
                    const i32 e_node = ai_nav_graph_.nearest_node(enemy_pos, nullptr, 256.0f);
                    if (e_node >= 0) {
                        lane_exposure = ai::compute_lane_exposure_score(ai_nav_graph_.node(e_node));
                    }
                }
                const bool stationary_or_lkp = ai_squads_[sq_slot].is_grenade_flush_ready(target_id, ai_sim_time_s_) ||
                                               (best_enemy_dist >= 320.0f);
                const Vec3 rough_dir = math::normalize({to_enemy.x, to_enemy.y, to_enemy.z + best_enemy_dist * 0.16f});
                bool throw_clear = true;
                if (col.valid()) {
                    const Vec3 probe_end = vec_add(bot_eye, vec_scale(rough_dir, 150.0f));
                    const physics::TraceResult gtr = col.trace_hull(bot_eye, probe_end, 0u);
                    throw_clear = (!gtr.all_solid && !gtr.start_solid && gtr.fraction >= 0.99f);
                }
                const ai::CsUtilityDecision udec = ai::plan_cs_utility_throw(
                    bot_eye,
                    enemy_pos,
                    best_enemy_dist,
                    bot.has_he,
                    bot.has_flash,
                    bot.has_smoke,
                    angle_punished,
                    lane_exposure,
                    stationary_or_lkp,
                    throw_clear
                );
                if (udec.should_throw) {
                    CsGrenade::Kind kind = CsGrenade::Kind::HE;
                    ai::BarkEvent bark_evt = ai::BarkEvent::ThrowingGrenade;
                    if (udec.kind == ai::CsUtilityKind::PopFlash) {
                        bot.has_flash = false;
                        kind = CsGrenade::Kind::Flashbang;
                        bark_evt = ai::BarkEvent::Flashing;
                        bot.tactical_intent = BotTacticalIntent::Flashing;
                    } else if (udec.kind == ai::CsUtilityKind::SmokeLane) {
                        bot.has_smoke = false;
                        kind = CsGrenade::Kind::Smoke;
                        bark_evt = ai::BarkEvent::Smoking;
                        bot.tactical_intent = BotTacticalIntent::Smoking;
                    } else {
                        bot.has_he = false;
                        kind = CsGrenade::Kind::HE;
                    }
                    throw_grenade(kind, bot_eye, udec.aim_dir_g, bot.team, bot.id, &col);
                    bot.grenade_cooldown = 8.0f;
                    bot.fire_cooldown = 0.65f;
                    (void)ai_squads_[sq_slot].request_bark(bark_evt, bot.id, target_id, ai_sim_time_s_);
                    push_sound(out_events, "radio/fireinhole.wav", bot.pos_g, 0.9f, true);
                    const std::size_t r_idx = (bot.team < radio_cooldown_s_.size())
                                                  ? static_cast<std::size_t>(bot.team)
                                                  : 0u;
                    radio_cooldown_s_[r_idx] = kRadioCooldownS;
                }
            }

            if (bot.reaction_timer >= reaction_base &&
                bot.reload_timer <= 0.0f &&
                bot.fire_cooldown <= 0.0f &&
                bot.burst_timer <= 0.0f) {
                if (wstats.is_melee) {
                    if (best_enemy_dist <= wstats.max_range) {
                        bot.fire_cooldown = wstats.fire_interval * rof_scale;
                        fired_this_tick = true;
                        push_sound(out_events, resolve_bot_sound(wstats.fire_sound), bot.pos_g, 0.8f, true);
                        if (enemy_is_player) {
                            out_events.player_damaged = true;
                            out_events.player_damage += wstats.damage;
                            out_events.player_armor_penetration = wstats.armor_pen;
                            out_events.last_damage_source_g = bot.pos_g;
                            out_events.player_attacker_bot_id = bot.id;
                            out_events.player_attacker_team = bot.team;
                            out_events.player_attacker_headshot = false;
                            out_events.player_attacker_name = bot.name;
                            out_events.player_attacker_weapon = wstats.display_name;
                            out_events.player_attacker_weapon_classname = bot.weapon_classname;
                        } else if (enemy_bot_id >= 0) {
                            if (damage_bot(enemy_bot_id, wstats.damage, false, bot.name, wstats.display_name, out_events, wstats.armor_pen, bot.team, &col, bot.weapon_classname)) {
                                bot.kills += 1;
                                bot.kill_streak += 1;
                                ai::adjust_morale(bot.ai_agent.personality(), 1);
                                bot.money = std::min(16000, bot.money + 300);
                            }
                        }
                    }
                } else {
                    if (bot.clip <= 0) {
                        bot.reload_timer = kBotReloadDurationS;
                        bot.anim_state = CsBotAnimState::Reload;
                        push_sound(out_events, resolve_bot_sound("items/9mmclip1.wav"), bot.pos_g, 0.75f, true);
                    } else {
                        // v0.10.0 Phase 3: Evaluate distance-banded CS 1.6 fire discipline BEFORE consuming ammo
                        const auto cs_fd = ai::evaluate_cs_fire_discipline(
                            best_enemy_dist,
                            bot.ai_agent.motor().aim_error_deg(),
                            bot.vel_g,
                            weapon_class_for(bot.weapon_classname),
                            bot.ai_agent.personality(),
                            bot.reaction_timer >= reaction_base,
                            true,
                            bot.blind_timer,
                            bot.burst_shots
                        );
                        want_counter_strafe = cs_fd.should_counter_strafe;
                        if (cs_fd.burst_pause) {
                            bot.burst_shots = 0;
                            bot.burst_timer = (cs_fd.fire_mode == ai::CsFireMode::Tap) ? 0.34f : 0.24f;
                        }
                        if (cs_fd.should_fire) {
                        // v0.10.0.1 (#27): Tactical Bot ALT-Fire (Shotgun double-blast, MP5 M203 grenade, Gauss charged shot, Crossbow zoom, CS burst)
                        bool used_alt_fire = false;
                        f32 alt_dmg_scale = 1.0f;
                        f32 alt_acc_scale = 1.0f;
                        std::string_view fire_snd = wstats.fire_sound;

                        if (bot.alt_fire_cooldown <= 0.0f) {
                            if (bot.weapon_classname == "weapon_9mmar" &&
                                best_enemy_dist >= 240.0f && best_enemy_dist <= 780.0f) {
                                const Vec3 throw_dir = math::normalize({
                                    to_enemy.x, to_enemy.y, to_enemy.z + best_enemy_dist * 0.14f
                                });
                                bool clear = true;
                                if (col.valid()) {
                                    const auto gtr = col.trace_hull(bot_eye, vec_add(bot_eye, vec_scale(throw_dir, 140.0f)), 0u);
                                    clear = (!gtr.all_solid && !gtr.start_solid && gtr.fraction >= 0.98f);
                                }
                                if (clear) {
                                    throw_grenade(CsGrenade::Kind::HE, bot_eye, throw_dir, bot.team, bot.id, &col);
                                    bot.alt_fire_cooldown = 6.5f;
                                    bot.fire_cooldown = 0.75f;
                                    fired_this_tick = true;
                                    push_sound(out_events, resolve_bot_sound("weapons/glauncher.wav"), bot.pos_g, 0.92f, true);
                                    alert_sound(bot.pos_g, bot.team, 1100.0f);
                                    used_alt_fire = true;
                                }
                            } else if (bot.weapon_classname == "weapon_shotgun" &&
                                       best_enemy_dist <= 280.0f && bot.clip >= 2) {
                                bot.clip -= 2;
                                bot.fire_cooldown = 1.25f * rof_scale;
                                bot.alt_fire_cooldown = 2.0f;
                                alt_dmg_scale = 1.85f;
                                fire_snd = "weapons/dbarrel1.wav";
                                used_alt_fire = true;
                            } else if (bot.weapon_classname == "weapon_gauss" &&
                                       best_enemy_dist >= 260.0f && best_enemy_dist <= 1300.0f && bot.clip >= 4) {
                                bot.clip -= 4;
                                bot.fire_cooldown = 0.95f * rof_scale;
                                bot.alt_fire_cooldown = 3.5f;
                                alt_dmg_scale = 2.25f;
                                alt_acc_scale = 1.25f;
                                fire_snd = "weapons/electro4.wav";
                                used_alt_fire = true;
                            } else if (bot.weapon_classname == "weapon_crossbow" && best_enemy_dist > 450.0f) {
                                bot.clip -= 1;
                                bot.fire_cooldown = wstats.fire_interval * rof_scale;
                                bot.alt_fire_cooldown = 1.4f;
                                alt_acc_scale = 1.35f;
                                used_alt_fire = true;
                            } else if ((bot.weapon_classname == "weapon_glock18" || bot.weapon_classname == "weapon_famas") &&
                                       best_enemy_dist <= 520.0f && bot.clip >= 3) {
                                bot.clip -= 3;
                                bot.fire_cooldown = 0.55f * rof_scale;
                                bot.alt_fire_cooldown = 1.6f;
                                alt_dmg_scale = 1.85f;
                                used_alt_fire = true;
                            }
                        }

                        if (!used_alt_fire) {
                            bot.clip -= 1;
                            bot.fire_cooldown = wstats.fire_interval * rof_scale;
                        }
                        if (!(used_alt_fire && bot.weapon_classname == "weapon_9mmar")) {
                            fired_this_tick = true;
                            push_sound(out_events, resolve_bot_sound(fire_snd), bot.pos_g, 0.88f, true);
                            alert_sound(bot.pos_g, bot.team, 900.0f);

                        if (wstats.is_primary && bot.weapon_classname != "weapon_awp") {
                            bot.burst_shots += 1;
                            const int burst_limit = std::max(1, cs_fd.recommended_burst_rounds);
                            if (bot.burst_shots >= burst_limit) {
                                bot.burst_shots = 0;
                                bot.burst_timer = (cs_fd.fire_mode == ai::CsFireMode::Tap) ? 0.34f : 0.24f;
                            }
                        }

                        const f32 dist_factor = std::clamp(1.0f - (best_enemy_dist / (wstats.max_range * 1.15f)), 0.15f, 1.0f);
                        const f32 crouch_bonus = bot.crouching ? 1.18f : 1.0f;
                        const f32 hit_prob = std::clamp(base_acc * dist_factor * crouch_bonus * alt_acc_scale, 0.06f, 0.94f);
                        if (rand_unit() < hit_prob) {
                            const bool is_hs = (rand_unit() < hs_rate);
                            const f32 raw_dmg = wstats.damage * alt_dmg_scale * (is_hs ? 2.5f : 1.0f);
                            if (enemy_is_player) {
                                out_events.player_damaged = true;
                                out_events.player_damage += raw_dmg;
                                out_events.player_armor_penetration = wstats.armor_pen;
                                out_events.last_damage_source_g = bot.pos_g;
                                out_events.player_attacker_bot_id = bot.id;
                                out_events.player_attacker_team = bot.team;
                                out_events.player_attacker_headshot = is_hs;
                                out_events.player_attacker_name = bot.name;
                                out_events.player_attacker_weapon = wstats.display_name;
                                out_events.player_attacker_weapon_classname = bot.weapon_classname;
                            } else if (enemy_bot_id >= 0) {
                                if (damage_bot(enemy_bot_id, raw_dmg, is_hs, bot.name, wstats.display_name, out_events, wstats.armor_pen, bot.team, &col, bot.weapon_classname)) {
                                    bot.kills += 1;
                                    bot.kill_streak += 1;
                                    ai::adjust_morale(bot.ai_agent.personality(), 1);
                                    bot.money = std::min(16000, bot.money + 300);
                                }
                            }
                        }

                        if (bot.clip <= 0) {
                            bot.reload_timer = kBotReloadDurationS;
                            bot.anim_state = CsBotAnimState::Reload;
                            push_sound(out_events, resolve_bot_sound("items/9mmclip1.wav"), bot.pos_g, 0.75f, true);
                        }
                        }
                        }
                    }
                }
            }
        } else {
            // Coalition cooperative search: report cleared sectors so teammates sweep other areas (#30)
            if (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id &&
                bot.coalition_clear_timer <= 0.0f) {
                ai_squads_[0].report_cleared_sector(bot.id, bot.pos_g, ai_sim_time_s_);
                bot.coalition_clear_timer = 1.5f;
            }
            // Reset reaction timer when target is lost so bots never instant-snap on frame 0
            bot.reaction_timer = 0.0f;
            bot.burst_shots = 0;
            bot.burst_timer = 0.0f;
            if (!busy_with_objective) {
                bot.crouching = false;
            }
        }

        // 3b. Per-bot Utility AI evaluation (populates bot_debug 3 Brain Inspector top-3 scores & awareness %)
        {
            ai::UtilityContext uctx{};
            uctx.now_s = ai_sim_time_s_;
            uctx.health_norm = std::clamp(bot.health / 100.0f, 0.0f, 1.0f);
            uctx.armor_norm = std::clamp(bot.armor / 100.0f, 0.0f, 1.0f);
            uctx.ammo_norm = (bot.max_clip > 0) ? std::clamp(static_cast<f32>(bot.clip) / static_cast<f32>(bot.max_clip), 0.0f, 1.0f) : 1.0f;
            uctx.threat_awareness = has_enemy ? 1.0f : (bot.investigate_timer > 0.0f ? 0.45f : 0.0f);
            uctx.threat_proximity = has_enemy ? std::clamp(1.0f - best_enemy_dist / 1400.0f, 0.0f, 1.0f) : 0.0f;
            uctx.objective_urgency = bomb_.c4_planted ? std::clamp(1.0f - (bomb_.c4_timer_s / 45.0f), 0.35f, 1.0f) : (bot.has_c4 ? 0.85f : 0.40f);
            uctx.aggression = bot.ai_agent.personality().aggression;
            if (bot.blind_timer > 0.0f) uctx.interrupts |= ai::InterruptBits::kGrenadeIncoming;
            if (deathmatch_ffa_ && dm_hazard_monitor_.is_siren_active(dm_hazards_, ai_sim_time_s_)) {
                uctx.interrupts |= ai::InterruptBits::kHazardShelter;
            }
            if (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id) {
                uctx.interrupts |= ai::InterruptBits::kBountyActivated;
                uctx.bounty_urgency = 0.95f;
            }
            const auto actions = deathmatch_ffa_ ? ai::dm_arena_actions() : ai::cs_tactical_actions();
            (void)bot.ai_agent.brain().evaluate(uctx, actions);
            bot.last_awareness_pct = uctx.threat_awareness * 100.0f;

            std::array<BotUtilityTop3Entry, 3> top3{};
            for (const auto& act : actions) {
                const f32 sc = ai::UtilityBrain::score_action(act, uctx, 0.0f);
                if (sc > top3[0].score) {
                    top3[2] = top3[1];
                    top3[1] = top3[0];
                    top3[0] = {act.name, sc};
                } else if (sc > top3[1].score) {
                    top3[2] = top3[1];
                    top3[1] = {act.name, sc};
                } else if (sc > top3[2].score) {
                    top3[2] = {act.name, sc};
                }
            }
            bot.top3_utility = top3;
        }

        // 3c. CS 1.6 Save-Weapon evaluation when retake is unwinnable
        if (!deathmatch_ffa_ && bot.team == kCsTeamCT && bomb_.c4_planted && !busy_with_objective) {
            const f32 dist_to_c4 = vec_dist(bot.pos_g, bomb_.c4_pos_g);
            const i32 alive_t = alive_t_bots();
            const i32 alive_ct = alive_ct_bots();
            const bool valuable = is_primary_classname(bot.weapon_classname);
            if (ai::should_save_weapon(bot.team, bomb_.c4_planted, bomb_.c4_timer_s, bot.has_defuse_kit,
                                       dist_to_c4, alive_ct, alive_t, valuable, bot.ai_agent.personality())) {
                if (!bot.saving_weapon) {
                    bot.saving_weapon = true;
                    (void)ai_squads_[1].request_bark(ai::BarkEvent::Saving, bot.id, -1, ai_sim_time_s_);
                    if (!ct_spawns_.empty()) {
                        assign_bot_goal(bot, ct_spawns_[0].origin_g, true);
                    }
                }
                bot.tactical_intent = BotTacticalIntent::Saving;
            }
        }

        // 3d. True Trade double-peek shadow coordination & Anti-Pattern Death Memory avoidance
        if (!deathmatch_ffa_ && !has_enemy && !bot.saving_weapon && !busy_with_objective) {
            Vec3 shadow_goal{};
            bool swing_now = false;
            Vec3 swing_target{};
            if (ai_squads_[sq_slot].compute_trade_shadow_goal(
                    bot.id, bot.pos_g, ai_sim_time_s_, shadow_goal, swing_now, swing_target)) {
                bot.tactical_intent = BotTacticalIntent::Trading;
                if (vec_dist_xy(bot.goal_g, shadow_goal) > 48.0f) {
                    assign_bot_goal(bot, shadow_goal, swing_now);
                }
                if (swing_now) {
                    (void)ai_squads_[sq_slot].request_bark(ai::BarkEvent::TradeSwing, bot.id, -1, ai_sim_time_s_);
                    bot.investigate_pos_g = swing_target;
                    bot.investigate_timer = 1.5f;
                }
            } else {
                const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
                if (ai_squads_[sq_slot].is_angle_recently_punished(bot.pos_g, look_yaw_deg, ai_sim_time_s_)) {
                    if (bot.has_flash && bot.grenade_cooldown <= 0.0f) {
                        const Vec3 flash_dir = math::normalize({std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.22f});
                        throw_grenade(CsGrenade::Kind::Flashbang, bot_eye, flash_dir, bot.team, bot.id, &col);
                        bot.has_flash = false;
                        bot.grenade_cooldown = 8.0f;
                        bot.tactical_intent = BotTacticalIntent::Flashing;
                        (void)ai_squads_[sq_slot].request_bark(ai::BarkEvent::Flashing, bot.id, -1, ai_sim_time_s_);
                    } else if (bot.detour_timer <= 0.0f) {
                        bot.detour_timer = 2.5f;
                        bot.tactical_intent = BotTacticalIntent::Rotating;
                        (void)ai_squads_[sq_slot].request_bark(ai::BarkEvent::Rotating, bot.id, -1, ai_sim_time_s_);
                        assign_bot_goal(bot, pick_bot_goal(bot), true);
                    }
                }
            }
        }

        // 3e. HL1 DM: Crossfire Bunker Rush & Blast-Door Button Priority, Item Timing & Satchel Traps
        if (deathmatch_ffa_) {
            bool inside_bunker = false;
            for (const auto& hv : dm_hazards_) {
                if (hv.is_shelter && point_in_aabb(bot.pos_g, hv.mins_g, hv.maxs_g)) {
                    inside_bunker = true;
                    break;
                }
            }
            const ai::BunkerRushDirective br = dm_hazard_monitor_.evaluate_bunker_rush(
                dm_hazards_, bot.pos_g, inside_bunker, dm_bunker_door_closed_, ai_sim_time_s_
            );
            if (br.siren_active && (br.should_rush_bunker || br.should_press_button)) {
                bot.tactical_intent = BotTacticalIntent::BunkerRush;
                (void)ai_squads_[0].request_bark(ai::BarkEvent::BunkerRush, bot.id, -1, ai_sim_time_s_);
                if (vec_dist_xy(bot.goal_g, br.target_pos_g) > 40.0f) {
                    assign_bot_goal(bot, br.target_pos_g, true);
                }
                if (br.should_press_button && vec_dist(bot.pos_g, br.target_pos_g) <= 84.0f) {
                    dm_bunker_door_closed_ = true;
                    push_sound(out_events, "buttons/button3.wav", br.target_pos_g, 0.9f, true);
                }
            } else {
                // Item respawn timing: pre-position for Gauss/Gluon/RPG/100-armor/Medkit
                ai::DmTrackedItem imminent{};
                if (!has_enemy && dm_item_tracker_.find_imminent_power_item(bot.pos_g, ai_sim_time_s_, 4.5f, imminent)) {
                    if (vec_dist_xy(bot.goal_g, imminent.origin_g) > 56.0f) {
                        assign_bot_goal(bot, imminent.origin_g, false);
                    }
                }

                // weapon_satchel chokepoint trap placement & remote detonation
                i32 nearest_choke = -1;
                f32 choke_dist = 9999.0f;
                if (!ai_nav_graph_.empty()) {
                    const i32 bn = ai_nav_graph_.nearest_node(bot.pos_g, nullptr, 384.0f);
                    if (bn >= 0 && (ai_nav_graph_.node(bn).flags & ai::NavNodeFlags::kChokepoint) != 0u) {
                        nearest_choke = bn;
                        choke_dist = vec_dist(bot.pos_g, ai_nav_graph_.node(bn).origin_g);
                    }
                }
                const ai::DmSatchelAction sact = ai::evaluate_satchel_trap(
                    bot.id, bot.pos_g, bot.has_satchel, bot.active_satchels, choke_dist,
                    dm_satchel_traps_, ai_targets, ai_sim_time_s_
                );
                if (sact == ai::DmSatchelAction::PlaceTrap && bot.satchel_cooldown <= 0.0f) {
                    dm_satchel_traps_.push_back({bot.id, bot.pos_g, nearest_choke, ai_sim_time_s_, true});
                    bot.active_satchels += 1;
                    bot.satchel_cooldown = 4.0f;
                    push_sound(out_events, "weapons/g_bounce1.wav", bot.pos_g, 0.7f, true);
                } else if (sact == ai::DmSatchelAction::DetonateTrap) {
                    for (auto it = dm_satchel_traps_.begin(); it != dm_satchel_traps_.end();) {
                        if (it->armed && it->owner_bot_id == bot.id) {
                            const Vec3 tpos = it->pos_g;
                            push_sound(out_events, "weapons/explode3.wav", tpos, 1.0f, true);
                            out_events.he_explosion_positions_g.push_back(tpos);
                            const f32 pdist = vec_dist(player_pos_g, tpos);
                            if (player_alive && pdist < 240.0f) {
                                out_events.player_damaged = true;
                                out_events.player_damage += 135.0f * (1.0f - pdist / 240.0f);
                                out_events.last_damage_source_g = tpos;
                                out_events.player_attacker_bot_id = bot.id;
                                out_events.player_attacker_team = bot.team;
                                out_events.player_attacker_headshot = false;
                                out_events.player_attacker_name = bot.name;
                                out_events.player_attacker_weapon = "Satchel Charge";
                                out_events.player_attacker_weapon_classname = "weapon_satchel";
                            }
                            for (auto& ob : bots_) {
                                if (!ob.alive || ob.id == bot.id) continue;
                                const f32 bdist = vec_dist(ob.pos_g, tpos);
                                if (bdist < 240.0f) {
                                    const f32 sdmg = 135.0f * (1.0f - bdist / 240.0f);
                                    if (damage_bot(ob.id, sdmg, false, bot.name, "Satchel Charge", out_events, 0.75f, bot.team, &col, "weapon_satchel")) {
                                        bot.kills += 1;
                                        bot.kill_streak += 1;
                                    }
                                }
                            }
                            it = dm_satchel_traps_.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    bot.active_satchels = 0;
                    bot.satchel_cooldown = 3.0f;
                }
            }
        }

        // 4. Navigation, A* waypoint following & tactical combat movement
        if (busy_with_objective) {
            bot.vel_g.x = 0.0f;
            bot.vel_g.y = 0.0f;
            continue;
        }

        bot.strafe_timer -= safe_dt;
        if (bot.strafe_timer <= 0.0f) {
            bot.strafe_dir = -bot.strafe_dir;
            bot.strafe_timer = rand_range(0.55f, 1.35f);
            if (has_enemy && !wstats.is_melee && diff_idx >= 1u && best_enemy_dist > 200.0f) {
                bot.crouching = (rand_unit() < crouch_chance);
            } else {
                bot.crouching = false;
            }
        }

        // Clear sound investigation once reached
        if (bot.investigate_timer > 0.0f && vec_dist_xy(bot.pos_g, bot.investigate_pos_g) < 64.0f) {
            bot.investigate_timer = 0.0f;
        }

        bot.roam_timer -= safe_dt;
        const bool nav_finished = (bot.nav_path_idx >= bot.nav_path.size());
        if (bot.investigate_timer <= 0.0f &&
            ((vec_dist_xy(bot.pos_g, bot.goal_g) < 64.0f && nav_finished) || bot.roam_timer <= 0.0f)) {
            if (bot.team == kCsTeamCT && is_in_bomb_site(bot.pos_g)) {
                try_play_radio(kCsTeamCT, "radio/ct_inpos.wav", bot.pos_g, out_events);
            }
            assign_bot_goal(bot, pick_bot_goal(bot));
            if (bot.team == kCsTeamT) {
                try_play_radio(kCsTeamT, "radio/stormfront.wav", bot.pos_g, out_events);
            }
            bot.roam_timer = rand_range(4.0f, 8.5f);
        }

        // Re-check planted C4 urgency for CT bots (respect detour_timer & saving_weapon)
        if (bot.team == kCsTeamCT && bomb_.c4_planted && bot.detour_timer <= 0.0f && !bot.saving_weapon) {
            const Vec3 c4_goal{bomb_.c4_pos_g.x, bomb_.c4_pos_g.y, bomb_.c4_pos_g.z + 28.0f};
            if (vec_dist_xy(bot.goal_g, c4_goal) > 48.0f) {
                bot.investigate_timer = 0.0f;
                assign_bot_goal(bot, c4_goal);
            }
        }

        // Refresh stale A* path once path_recalc_timer expires
        if ((!ai_nav_graph_.empty() || !nav_nodes_.empty()) && bot.path_recalc_timer <= 0.0f &&
            vec_dist_xy(bot.pos_g, bot.goal_g) > kNavGoalThreshold &&
            (bot.nav_path.empty() || vec_dist_xy(bot.nav_path.back(), bot.goal_g) > 48.0f)) {
            assign_bot_goal(bot, bot.goal_g, true);
        }

        Vec3 wish_xy{};
        f32 move_speed = 210.0f;
        if (has_enemy && !wstats.is_melee) {
            if (want_counter_strafe) {
                wish_xy = {};
                move_speed = 0.0f;
            } else {
            // Tactical combat strafe perpendicular to enemy with side clearance check
            const Vec3 to_e = math::sub(enemy_pos, bot.pos_g);
            const f32 len_xy = std::sqrt(to_e.x * to_e.x + to_e.y * to_e.y);
            if (len_xy > 1e-3f) {
                const f32 nx = to_e.x / len_xy;
                const f32 ny = to_e.y / len_xy;
                wish_xy = {-ny * bot.strafe_dir, nx * bot.strafe_dir, 0.0f};
                move_speed = bot.crouching ? 65.0f : 135.0f;

                if (col.valid()) {
                    const Vec3 side_probe{
                        bot.pos_g.x + wish_xy.x * 42.0f,
                        bot.pos_g.y + wish_xy.y * 42.0f,
                        bot.pos_g.z
                    };
                    if (col.trace_hull(bot.pos_g, side_probe, 1u).fraction < 0.75f) {
                        bot.strafe_dir = -bot.strafe_dir;
                        wish_xy = {-ny * bot.strafe_dir, nx * bot.strafe_dir, 0.0f};
                        const Vec3 opp_probe{
                            bot.pos_g.x + wish_xy.x * 42.0f,
                            bot.pos_g.y + wish_xy.y * 42.0f,
                            bot.pos_g.z
                        };
                        if (col.trace_hull(bot.pos_g, opp_probe, 1u).fraction < 0.75f) {
                            wish_xy = {};
                            move_speed = 0.0f;
                        }
                    }
                }
            }
            }
        } else {
            // Advance along A* nav_path waypoints when within 48u
            while (bot.nav_path_idx < bot.nav_path.size() &&
                   vec_dist_xy(bot.pos_g, bot.nav_path[bot.nav_path_idx]) <= kNavWaypointReach &&
                   std::abs(bot.pos_g.z - bot.nav_path[bot.nav_path_idx].z) <= 64.0f) {
                bot.nav_path_idx += 1u;
            }
            if (bot.nav_path_idx >= bot.nav_path.size() && !bot.nav_path.empty()) {
                bot.nav_path.clear();
                bot.nav_path_idx = 0u;
            }

            Vec3 target_pt = bot.goal_g;
            if (has_enemy && wstats.is_melee) {
                target_pt = enemy_pos;
            } else if (bot.nav_path_idx < bot.nav_path.size()) {
                target_pt = bot.nav_path[bot.nav_path_idx];
            } else if (bot.investigate_timer > 0.0f) {
                target_pt = bot.investigate_pos_g;
            }

            const Vec3 to_g = math::sub(target_pt, bot.pos_g);
            const f32 len_xy = std::sqrt(to_g.x * to_g.x + to_g.y * to_g.y);
            if (len_xy > 1e-3f) {
                wish_xy = {to_g.x / len_xy, to_g.y / len_xy, 0.0f};
            }
            if (!has_enemy && len_xy > 1e-3f) {
                bot.yaw_rad = std::atan2(wish_xy.y, wish_xy.x);
            }

            // Jump over ledges/crates when next waypoint is 18..54u higher and bot is grounded (#31)
            const f32 dz_target = target_pt.z - bot.pos_g.z;
            if (dz_target > 18.0f && dz_target <= 56.0f && len_xy < 120.0f && std::abs(bot.vel_g.z) < 5.0f) {
                bot.vel_g.z = 275.0f;
            }

            // 4-ray local obstacle steering fallback when a wall/corner/door blocks the edge (#31)
            if (col.valid() && (std::abs(wish_xy.x) > 1e-3f || std::abs(wish_xy.y) > 1e-3f)) {
                const Vec3 probe_end{
                    bot.pos_g.x + wish_xy.x * 46.0f,
                    bot.pos_g.y + wish_xy.y * 46.0f,
                    bot.pos_g.z + 8.0f
                };
                const physics::TraceResult ahead = col.trace_hull({bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + 8.0f}, probe_end, 1u);
                if (ahead.fraction < 0.88f) {
                    const f32 base_ang = std::atan2(wish_xy.y, wish_xy.x);
                    constexpr std::array<f32, 4> kOffsets = {{0.62f, -0.62f, 1.30f, -1.30f}};
                    f32 best_frac = -1.0f;
                    f32 steer_ang = base_ang + ((bot.steer_dir >= 0.0f) ? 0.85f : -0.85f);
                    for (f32 off : kOffsets) {
                        const f32 cand_ang = base_ang + off;
                        const Vec3 cand_end{
                            bot.pos_g.x + std::cos(cand_ang) * 64.0f,
                            bot.pos_g.y + std::sin(cand_ang) * 64.0f,
                            bot.pos_g.z + 8.0f
                        };
                        const f32 cf = col.trace_hull({bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + 8.0f}, cand_end, 1u).fraction;
                        const f32 bias = ((off > 0.0f) == (bot.steer_dir >= 0.0f)) ? 0.02f : 0.0f;
                        if (cf + bias > best_frac) {
                            best_frac = cf + bias;
                            steer_ang = cand_ang;
                        }
                    }
                    wish_xy = {std::cos(steer_ang), std::sin(steer_ang), 0.0f};
                    if (!has_enemy) {
                        bot.yaw_rad = steer_ang;
                    }
                }
            }
        }

        move_actor_with_collision(bot.pos_g, bot.vel_g, wish_xy, move_speed, col, safe_dt);
        if (move_speed > 1.0f) {
            bot.anim_phase = std::fmod(bot.anim_phase + safe_dt * (move_speed / 65.0f), 1000.0f);
        }

        // Tiered stuck recovery: jump first, then flip steering bias & re-path to a reachable nav node (#31)
        const f32 moved = vec_dist_xy(bot.pos_g, bot.last_pos_g);
        if (move_speed > 20.0f && moved < move_speed * safe_dt * 0.18f) {
            bot.stuck_timer += safe_dt;
            if (bot.stuck_timer > 0.25f && bot.stuck_timer < 0.35f && std::abs(bot.vel_g.z) < 5.0f) {
                bot.vel_g.z = 275.0f;
            }
            if (bot.stuck_timer > 0.55f) {
                bot.stuck_timer = 0.0f;
                bot.strafe_dir = -bot.strafe_dir;
                bot.steer_dir = -bot.steer_dir;
                bot.detour_timer = 2.0f;
                assign_bot_goal(bot, pick_bot_goal(bot), true);
            }
        } else {
            bot.stuck_timer = 0.0f;
        }
        bot.last_pos_g = bot.pos_g;

        // 5. Update animation state for renderer
        if (bot.reload_timer > 0.0f) {
            bot.anim_state = CsBotAnimState::Reload;
        } else if (fired_this_tick ||
                   (has_enemy && bot.reaction_timer >= reaction_base &&
                    bot.burst_timer <= 0.0f && bot.fire_cooldown > 0.0f)) {
            bot.anim_state = CsBotAnimState::Shoot;
        } else if (bot.crouching) {
            bot.anim_state = CsBotAnimState::Crouch;
        } else if (moved > 0.25f || (std::abs(bot.vel_g.x) + std::abs(bot.vel_g.y) > 20.0f)) {
            bot.anim_state = CsBotAnimState::Run;
        } else {
            bot.anim_state = CsBotAnimState::Idle;
        }
    }
}

bool CsMatchSystem::damage_bot(
    i32 bot_id,
    f32 dmg,
    bool headshot,
    std::string_view killer_name,
    std::string_view weapon_name,
    CsMatchEvents& out_events,
    f32 armor_penetration,
    u8 attacker_team,
    const physics::BspCollisionWorld* col,
    std::string_view weapon_classname
) {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr || !bot->alive || dmg <= 0.0f) {
        return false;
    }

    f32 effective_dmg = dmg;
    if (bot->armor > 0.0f && (!headshot || bot->has_helmet)) {
        const f32 pen = std::clamp(std::isfinite(armor_penetration) ? armor_penetration : 0.75f, 0.0f, 1.0f);
        f32 hp_dmg = dmg * pen;
        f32 armor_dmg = (dmg - hp_dmg) * 0.5f;
        if (armor_dmg > bot->armor) {
            armor_dmg = bot->armor;
            hp_dmg = dmg - armor_dmg * 2.0f;
        }
        bot->armor = std::max(0.0f, bot->armor - armor_dmg);
        effective_dmg = std::max(1.0f, hp_dmg);
    }

    bot->health -= effective_dmg;
    bot->los_check_timer = 0.0f;
    bot->last_damage_taken_s = ai_sim_time_s_;
    {
        const u8 d_slot = (bot->team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        ai_squads_[d_slot].report_engage1_damaged(bot->id, -1, bot->pos_g, bot->cached_enemy_pos_g, ai_sim_time_s_);
    }
    if (bot->health > 0.0f) {
        push_sound(out_events, deathmatch_ffa_ ? "player/pl_pain2.wav" : "player/bhit_flesh-1.wav", bot->pos_g, 0.85f, true);
        return false;
    }

    bot->health = 0.0f;
    bot->alive = false;
    bot->crouching = false;
    bot->anim_state = CsBotAnimState::Dead;
    bot->death_timer = 0.0f;
    bot->has_active_target = false;
    bot->cached_enemy_visible = false;
    bot->cached_enemy_is_player = false;
    bot->cached_enemy_bot_id = -1;
    bot->investigate_timer = 0.0f;
    bot->nav_path.clear();
    bot->nav_path_idx = 0u;
    bot->deaths += 1;
    bot->kill_streak = 0;
    ai::adjust_morale(bot->ai_agent.personality(), -1);
    if (!ai_nav_graph_.empty()) {
        const i32 v_node = ai_nav_graph_.nearest_node(bot->pos_g, col, 384.0f);
        const u8 d_slot = (bot->team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        if (v_node >= 0) {
            ai_nav_graph_.record_death_danger(v_node, -1, d_slot, 1.0f);
        }
        ai_squads_[d_slot].record_teammate_death(-1, bot->pos_g, ai_sim_time_s_);
        ai_squads_[d_slot].report_bot_death(bot->id, -1, bot->pos_g, bot->cached_enemy_pos_g, v_node, ai_sim_time_s_);
    }

    const u8 killer_team = (attacker_team != kCsTeamNone)
                               ? attacker_team
                               : ((bot->team == kCsTeamT) ? kCsTeamCT : kCsTeamT);
    push_kill_feed(
        out_events,
        killer_name.empty() ? "Player" : killer_name,
        bot->name,
        weapon_name.empty() ? "Weapon" : weapon_name,
        headshot,
        killer_team,
        bot->team,
        weapon_classname
    );

    const char* die_snd = kDeathSounds[next_rand() % kDeathSounds.size()];
    push_sound(out_events, resolve_bot_sound(die_snd), bot->pos_g, 0.9f, true);
    drop_bot_gear(*bot, col);
    return true;
}

void CsMatchSystem::record_bot_kill_on_player(
    i32 attacker_bot_id,
    std::string_view player_name,
    u8 player_team,
    std::string_view weapon_name,
    std::string_view weapon_classname,
    bool headshot,
    CsMatchEvents& out_events
) {
    CsBot* attacker = find_bot(attacker_bot_id);
    if (attacker == nullptr) {
        return;
    }
    const bool valid_enemy = deathmatch_ffa_ || (player_team == kCsTeamNone) || (attacker->team != player_team);
    if (valid_enemy) {
        attacker->kills += 1;
        attacker->kill_streak += 1;
        ai::adjust_morale(attacker->ai_agent.personality(), 1);
        attacker->money = std::min(16000, attacker->money + 300);
    } else {
        attacker->kills -= 1;
        attacker->money = std::max(0, attacker->money - 3300);
    }

    const std::string_view w_disp = !weapon_name.empty() ? weapon_name : std::string_view(attacker->weapon_name);
    const std::string_view w_cls = !weapon_classname.empty() ? weapon_classname : std::string_view(attacker->weapon_classname);
    push_kill_feed(
        out_events,
        attacker->name,
        player_name.empty() ? "Player" : player_name,
        w_disp.empty() ? "Weapon" : w_disp,
        headshot,
        deathmatch_ffa_ ? kCsTeamNone : attacker->team,
        deathmatch_ffa_ ? kCsTeamNone : player_team,
        w_cls
    );
}

CsRaycastHit CsMatchSystem::raycast_hit_bot_or_hostage(
    Vec3 start_g,
    Vec3 end_g,
    u8 shooter_team,
    bool friendly_fire
) const noexcept {
    CsRaycastHit best{};
    best.hit = false;
    best.fraction = 1.0f;

    const auto test_humanoid = [&](Vec3 center_g, i32 id, bool is_hostage) {
        // Test head hitbox first for clean headshot priority
        const Vec3 head_min{center_g.x - kHeadRadius, center_g.y - kHeadRadius, center_g.z + kHeadMinZ};
        const Vec3 head_max{center_g.x + kHeadRadius, center_g.y + kHeadRadius, center_g.z + kHeadMaxZ};
        f32 head_frac = 1.0f;
        if (ray_intersects_aabb(start_g, end_g, head_min, head_max, head_frac) && head_frac < best.fraction) {
            best.hit = true;
            best.is_hostage = is_hostage;
            best.target_id = id;
            best.headshot = true;
            best.fraction = head_frac;
            best.hit_pos_g = vec_add(start_g, vec_scale(math::sub(end_g, start_g), head_frac));
            return;
        }

        const Vec3 body_min{center_g.x - kPlayerRadius, center_g.y - kPlayerRadius, center_g.z - kPlayerHalfHeight};
        const Vec3 body_max{center_g.x + kPlayerRadius, center_g.y + kPlayerRadius, center_g.z + kPlayerHalfHeight};
        f32 body_frac = 1.0f;
        if (ray_intersects_aabb(start_g, end_g, body_min, body_max, body_frac) && body_frac < best.fraction) {
            best.hit = true;
            best.is_hostage = is_hostage;
            best.target_id = id;
            best.headshot = false;
            best.fraction = body_frac;
            best.hit_pos_g = vec_add(start_g, vec_scale(math::sub(end_g, start_g), body_frac));
        }
    };

    for (const auto& bot : bots_) {
        if (!bot.alive) {
            continue;
        }
        if (!friendly_fire && !deathmatch_ffa_ && shooter_team != kCsTeamNone && bot.team == shooter_team) {
            continue;
        }
        test_humanoid(bot.pos_g, bot.id, false);
    }

    for (std::size_t i = 0; i < hostages_.size(); ++i) {
        const auto& h = hostages_[i];
        if (!h.alive || h.rescued) {
            continue;
        }
        if (h.is_chicken) {
            const Vec3 cmin{h.origin_g.x - 14.0f, h.origin_g.y - 14.0f, h.origin_g.z - 4.0f};
            const Vec3 cmax{h.origin_g.x + 14.0f, h.origin_g.y + 14.0f, h.origin_g.z + 22.0f};
            f32 frac = 1.0f;
            if (ray_intersects_aabb(start_g, end_g, cmin, cmax, frac) && frac < best.fraction) {
                best.hit = true;
                best.is_hostage = true;
                best.target_id = static_cast<i32>(i);
                best.headshot = false;
                best.fraction = frac;
                best.hit_pos_g = vec_add(start_g, vec_scale(math::sub(end_g, start_g), frac));
            }
        } else {
            test_humanoid(h.origin_g, static_cast<i32>(i), true);
        }
    }

    return best;
}

int CsMatchSystem::alive_ct_bots() const noexcept {
    int count = 0;
    for (const auto& b : bots_) {
        if (b.alive && b.team == kCsTeamCT) {
            ++count;
        }
    }
    return count;
}

int CsMatchSystem::alive_t_bots() const noexcept {
    int count = 0;
    for (const auto& b : bots_) {
        if (b.alive && b.team == kCsTeamT) {
            ++count;
        }
    }
    return count;
}

MapLearningStats CsMatchSystem::map_learning_stats() const noexcept {
    MapLearningStats stats{};
    stats.nav_nodes = ai_nav_graph_.node_count();
    stats.nav_edges = ai_nav_graph_.edge_count();
    for (std::size_t i = 0; i < ai_nav_graph_.node_count(); ++i) {
        const auto& n = ai_nav_graph_.node(static_cast<i32>(i));
        if ((n.flags & ai::NavNodeFlags::kChokepoint) != 0u) ++stats.choke_nodes;
        if ((n.flags & ai::NavNodeFlags::kSniperSpot) != 0u) ++stats.sniper_nodes;
        if ((n.flags & ai::NavNodeFlags::kCoverSpot) != 0u) ++stats.cover_nodes;
        if ((n.flags & ai::NavNodeFlags::kShelter) != 0u) ++stats.bunker_nodes;
        stats.total_danger += std::max(n.danger[0], n.danger[1]);
    }
    stats.death_memories = ai_squads_[0].active_death_memory_count(ai_sim_time_s_) +
                           ai_squads_[1].active_death_memory_count(ai_sim_time_s_);
    return stats;
}

std::vector<SectorCallout> CsMatchSystem::sector_callouts(std::size_t max_count) const {
    std::vector<SectorCallout> out;
    for (std::size_t i = 0; i < ai_nav_graph_.node_count(); ++i) {
        const auto& n = ai_nav_graph_.node(static_cast<i32>(i));
        if ((n.flags & ai::NavNodeFlags::kShelter) != 0u) {
            out.push_back({SectorCalloutKind::Bunker, n.origin_g, 1.0f, "BUNKER"});
        } else if ((n.flags & ai::NavNodeFlags::kSniperSpot) != 0u) {
            out.push_back({SectorCalloutKind::Sniper, n.origin_g, ai::compute_lane_exposure_score(n), "SNIPER"});
        } else if ((n.flags & ai::NavNodeFlags::kChokepoint) != 0u) {
            out.push_back({SectorCalloutKind::Choke, n.origin_g, static_cast<f32>(n.traffic_count), "CHOKE"});
        } else if ((n.flags & ai::NavNodeFlags::kCoverSpot) != 0u) {
            out.push_back({SectorCalloutKind::Cover, n.origin_g, 0.5f, "COVER"});
        }
    }
    for (const auto& pk : dm_pickups_) {
        if (pk.weapon_value >= 1.5f || pk.armor_value >= 50.0f || pk.health_value >= 25.0f) {
            out.push_back({SectorCalloutKind::Item, pk.origin_g, pk.weapon_value + pk.armor_value * 0.02f, "ITEM"});
        }
    }
    std::sort(out.begin(), out.end(), [](const SectorCallout& a, const SectorCallout& b) {
        return a.score > b.score;
    });
    if (out.size() > max_count) {
        out.resize(max_count);
    }
    return out;
}

std::vector<BotDebugColorEdge> CsMatchSystem::collect_bot_debug_edges(Vec3 center_g, f32 radius) const {
    std::vector<BotDebugColorEdge> out;
    if (ai_nav_graph_.empty()) return out;
    std::vector<ai::NavDebugEdge> raw;
    ai_nav_graph_.collect_debug_edges(center_g, radius, raw);
    out.reserve(raw.size());
    for (const auto& e : raw) {
        BotDebugColorEdge ce{};
        ce.a_g = e.a_g;
        ce.b_g = e.b_g;
        ce.flags = e.flags;
        ce.danger = e.max_danger;
        if ((e.flags & ai::NavEdgeFlags::kLadder) != 0u) {
            ce.rgb = {0.95f, 0.25f, 0.95f};
            ce.kind_label = "LADDER";
        } else if ((e.flags & ai::NavEdgeFlags::kDoor) != 0u) {
            ce.rgb = {1.0f, 0.55f, 0.15f};
            ce.kind_label = "DOOR";
        } else if ((e.flags & ai::NavEdgeFlags::kBreakable) != 0u) {
            ce.rgb = {0.95f, 0.35f, 0.35f};
            ce.kind_label = "BREAKABLE";
        } else if ((e.flags & ai::NavEdgeFlags::kCrouchJump) != 0u) {
            ce.rgb = {0.15f, 1.0f, 0.55f};
            ce.kind_label = "LONGJUMP";
        } else if ((e.flags & ai::NavEdgeFlags::kJump) != 0u) {
            ce.rgb = {0.25f, 0.95f, 0.25f};
            ce.kind_label = "JUMP";
        } else if ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u) {
            ce.rgb = {0.95f, 0.90f, 0.20f};
            ce.kind_label = "CROUCH";
        } else {
            const f32 d = std::clamp(e.max_danger * 0.5f, 0.0f, 1.0f);
            ce.rgb = {0.15f + 0.85f * d, 0.85f * (1.0f - d), 0.90f * (1.0f - d)};
            ce.kind_label = "WALK";
        }
        out.push_back(ce);
    }
    return out;
}

std::vector<BotBrainInspector> CsMatchSystem::collect_bot_brain_inspectors() const {
    std::vector<BotBrainInspector> out;
    out.reserve(bots_.size());
    for (const auto& b : bots_) {
        if (!b.alive) continue;
        const u8 sq_slot = (b.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        BotBrainInspector ins{};
        ins.bot_id = b.id;
        ins.top3 = b.top3_utility;
        ins.slot = ai_squads_[sq_slot].bot_slot(b.id, ai_sim_time_s_);
        ins.awareness_pct = b.last_awareness_pct;
        ins.intent = b.tactical_intent;
        out.push_back(ins);
    }
    return out;
}

std::vector<std::string> CsMatchSystem::build_bot_debug_lines(int debug_level) const {
    std::vector<std::string> lines;
    if (debug_level <= 0) return lines;

    const MapLearningStats ml = map_learning_stats();
    char hdr[192];
    std::snprintf(
        hdr, sizeof(hdr),
        "BOT_DEBUG %d | NAV:%zu EDGES:%zu CHOKE:%zu SNIPER:%zu COVER:%zu BUNKER:%zu DEATH_MEM:%zu DANGER:%.1f",
        debug_level, ml.nav_nodes, ml.nav_edges, ml.choke_nodes, ml.sniper_nodes,
        ml.cover_nodes, ml.bunker_nodes, ml.death_memories, ml.total_danger
    );
    lines.emplace_back(hdr);

    if (debug_level >= 2) {
        const auto callouts = sector_callouts(12u);
        for (const auto& c : callouts) {
            char cl[128];
            std::snprintf(cl, sizeof(cl), "SECTOR [%s] (%.0f, %.0f, %.0f) score=%.2f",
                          c.label, c.pos_g.x, c.pos_g.y, c.pos_g.z, c.score);
            lines.emplace_back(cl);
        }
    }

    if (debug_level >= 3) {
        const auto inspectors = collect_bot_brain_inspectors();
        for (const auto& ins : inspectors) {
            char bl[256];
            std::snprintf(
                bl, sizeof(bl),
                "BRAIN #%d INTENT:%s SLOT:%d AWARE:%.0f%% TOP3:[%s:%.2f, %s:%.2f, %s:%.2f]",
                ins.bot_id,
                bot_tactical_intent_name(ins.intent),
                static_cast<int>(ins.slot),
                ins.awareness_pct,
                ins.top3[0].action_name ? ins.top3[0].action_name : "-", ins.top3[0].score,
                ins.top3[1].action_name ? ins.top3[1].action_name : "-", ins.top3[1].score,
                ins.top3[2].action_name ? ins.top3[2].action_name : "-", ins.top3[2].score
            );
            lines.emplace_back(bl);
        }
    }
    return lines;
}

} // namespace gsr::world

#pragma once

#include "gsr/world/cs_match.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace gsr::world::cs_detail {

inline constexpr f32 kGravityGoldSrc     = 800.0f;
inline constexpr f32 kGrenadeGravity     = 640.0f;
inline constexpr f32 kGrenadeThrowSpeed  = 620.0f;
inline constexpr f32 kStepHeight         = 18.0f;
inline constexpr f32 kEyeHeightOffset    = 28.0f; // Standing player center (z=0) -> eye (+28u) in GoldSrc hull 1 (-36..+36)
inline constexpr f32 kPlayerHalfHeight   = 36.0f;
inline constexpr f32 kPlayerRadius       = 16.0f;
inline constexpr f32 kHeadMinZ           = 20.0f;
inline constexpr f32 kHeadMaxZ           = 36.0f;
inline constexpr f32 kHeadRadius         = 10.5f;
inline constexpr f32 kHostageUseRange    = 96.0f;
inline constexpr f32 kHostageFollowDist  = 64.0f;
inline constexpr f32 kHostageMoveSpeed   = 165.0f;
inline constexpr f32 kBuyzoneFallbackRad = 260.0f;
inline constexpr f32 kPickupRadius       = 48.0f;
inline constexpr f32 kHeBlastRadius      = 350.0f;
inline constexpr f32 kHeMaxDamage        = 98.0f;
inline constexpr f32 kC4BlastRadius      = 1750.0f;
inline constexpr f32 kC4MaxDamage        = 500.0f;
inline constexpr f32 kNavGridStep        = 112.0f;
inline constexpr std::size_t kNavMaxNodes = 384u;
inline constexpr f32 kNavConnectDist     = 170.0f;
inline constexpr f32 kNavMaxZDiff        = 42.0f;
inline constexpr f32 kNavGoalThreshold   = 140.0f;
inline constexpr f32 kNavWaypointReach   = 48.0f;
inline constexpr f32 kBotReloadDurationS     = 2.1f;
inline constexpr f32 kRadioCooldownS         = 6.0f;
inline constexpr f32 kBotMaxSightRange       = 1650.0f;
inline constexpr f32 kBotMaxSightRangeSq     = kBotMaxSightRange * kBotMaxSightRange;
inline constexpr f32 kBotLosCheckIntervalS   = 0.075f;
inline constexpr f32 kBotPathRecalcIntervalS = 0.45f;

inline constexpr std::array<const char*, 32> kBotRosterNames = {{
    "Cliffe", "Minh", "Gooseman", "Barkman",
    "Vance", "Kowalski", "Volkov", "Sokolov",
    "Maverick", "Reaper", "Viper", "Ghost",
    "Bishop", "Hawke", "Reyes", "Stone",
    "Keller", "Novak", "Orlov", "Mercer",
    "Cruz", "Dante", "Frost", "Kane",
    "Steel", "Blaze", "Echo", "Nomad",
    "Rogue", "Titan", "Wraith", "Zero"
}};

inline constexpr std::array<const char*, 24> kHlDmBotRosterNames = {{
    "Freeman", "Calhoun", "Shephard", "Cross",
    "Green", "Kleiner", "Eli", "Magnusson",
    "Rosenberg", "Keller", "Colette", "Gina",
    "Sharpe", "Miller", "Lambda", "SectorC",
    "BlackMesa", "Anomalous", "Recon", "HEV_MarkIV",
    "XenRunner", "TauCore", "Crossfire", "Stalkyard"
}};

inline constexpr std::array<const char*, 5> kHostageSounds = {{
    "hostage/hos1.wav",
    "hostage/hos2.wav",
    "hostage/hos3.wav",
    "hostage/hos4.wav",
    "hostage/hos5.wav"
}};

inline constexpr std::array<const char*, 3> kDeathSounds = {{
    "player/die1.wav",
    "player/die2.wav",
    "player/die3.wav"
}};

[[nodiscard]] inline std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

[[nodiscard]] inline std::string get_kv_str(
    const std::unordered_map<std::string, std::string>& kv,
    const char* key
) {
    const auto it = kv.find(key);
    return (it != kv.end()) ? it->second : std::string{};
}

[[nodiscard]] inline f32 get_kv_float(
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

[[nodiscard]] inline int get_kv_int(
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

[[nodiscard]] inline bool parse_vec3(std::string_view s, Vec3& out) {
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

[[nodiscard]] inline f32 parse_entity_yaw_rad(const std::unordered_map<std::string, std::string>& kv) {
    Vec3 angles{};
    const std::string angles_str = get_kv_str(kv, "angles");
    if (!angles_str.empty() && parse_vec3(angles_str, angles)) {
        return angles.y * (math::kPi / 180.0f);
    }
    const f32 angle_deg = get_kv_float(kv, "angle", 0.0f);
    return angle_deg * (math::kPi / 180.0f);
}

[[nodiscard]] inline Vec3 vec_add(Vec3 a, Vec3 b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

[[nodiscard]] inline Vec3 vec_scale(Vec3 v, f32 s) noexcept {
    return {v.x * s, v.y * s, v.z * s};
}

[[nodiscard]] inline f32 vec_len_sq(Vec3 v) noexcept {
    return v.x * v.x + v.y * v.y + v.z * v.z;
}

[[nodiscard]] inline f32 vec_len(Vec3 v) noexcept {
    return std::sqrt(vec_len_sq(v));
}

[[nodiscard]] inline f32 vec_dist(Vec3 a, Vec3 b) noexcept {
    return vec_len(math::sub(a, b));
}

[[nodiscard]] inline f32 vec_dist_xy(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

[[nodiscard]] inline bool point_in_aabb(Vec3 p, Vec3 mn, Vec3 mx) noexcept {
    return p.x >= mn.x && p.x <= mx.x &&
           p.y >= mn.y && p.y <= mx.y &&
           p.z >= mn.z && p.z <= mx.z;
}

[[nodiscard]] inline bool segment_intersects_sphere(Vec3 a, Vec3 b, Vec3 center, f32 radius) noexcept {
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

[[nodiscard]] inline bool ray_intersects_aabb(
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
inline ai::WeaponClass weapon_class_for(std::string_view cls) noexcept {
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
        const Vec3 delta = math::sub(b_g, a_g);
        const f32 total_len = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
        if (total_len < 8.0f) return 0;
        const Vec3 dir{delta.x / total_len, delta.y / total_len, delta.z / total_len};
        i32 walls = 0;
        f32 cursor = 0.0f;
        for (int step = 0; step < 4 && cursor + 8.0f < total_len; ++step) {
            const Vec3 cur_pt{a_g.x + dir.x * cursor, a_g.y + dir.y * cursor, a_g.z + dir.z * cursor};
            const auto tr = col_.trace_hull(cur_pt, b_g, 0u);
            if (!tr.start_solid && !tr.all_solid && tr.fraction >= 0.98f) {
                break;
            }
            ++walls;
            const f32 remain = total_len - cursor;
            cursor += std::max(24.0f, tr.fraction * remain + 24.0f);
            while (cursor + 8.0f < total_len) {
                const Vec3 probe{a_g.x + dir.x * cursor, a_g.y + dir.y * cursor, a_g.z + dir.z * cursor};
                const auto chk = col_.trace_hull(probe, probe, 0u);
                if (!chk.start_solid && !chk.all_solid) break;
                cursor += 16.0f;
            }
        }
        return walls;
    }

    f32 sample_light_level(Vec3) const noexcept override { return 0.78f; }
    std::span<const ai::SmokeVolume> smoke_volumes() const noexcept override { return smokes_; }
    std::span<const ai::HazardVolume> hazard_volumes() const noexcept override { return {}; }

private:
    const physics::BspCollisionWorld& col_;
    f32 sim_time_s_ = 0.0f;
    std::span<const ai::SmokeVolume> smokes_;
};

inline bool is_primary_classname(std::string_view cls) noexcept {
    return cls == "weapon_ak47" || cls == "weapon_m4a1" || cls == "weapon_awp" ||
           cls == "weapon_mp5navy" || cls == "weapon_famas" || cls == "weapon_galil" ||
           cls == "weapon_aug" || cls == "weapon_sg552" || cls == "weapon_scout" ||
           cls == "weapon_p90" || cls == "weapon_ump45" || cls == "weapon_mac10" ||
           cls == "weapon_tmp" || cls == "weapon_m3" || cls == "weapon_xm1014" ||
           cls == "weapon_m249" || cls == "weapon_g3sg1" || cls == "weapon_sg550";
}

[[nodiscard]] inline bool is_pistol_classname(std::string_view cls) noexcept {
    return cls == "weapon_glock18" || cls == "weapon_usp" || cls == "weapon_deagle" ||
           cls == "weapon_p228" || cls == "weapon_fiveseven" || cls == "weapon_elite";
}

[[nodiscard]] inline bool has_line_of_sight(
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

inline void push_sound(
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

inline void push_kill_feed(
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

[[nodiscard]] inline u64 pack_nav_grid_key(i32 gx, i32 gy, i32 gz) noexcept {
    constexpr i64 kOffset = 1048576; // 2^20
    const u64 ux = static_cast<u64>(static_cast<i64>(gx) + kOffset) & 0x1FFFFFu;
    const u64 uy = static_cast<u64>(static_cast<i64>(gy) + kOffset) & 0x1FFFFFu;
    const u64 uz = static_cast<u64>(static_cast<i64>(gz) + kOffset) & 0x1FFFFFu;
    return (ux << 42u) | (uy << 21u) | uz;
}

[[nodiscard]] inline const std::array<formats::MdlBoneMatrix, 1>& identity_single_bone() noexcept {
    static constexpr std::array<formats::MdlBoneMatrix, 1> kIdent = {{
        {{{1.0f, 0.0f, 0.0f, 0.0f},
          {0.0f, 1.0f, 0.0f, 0.0f},
          {0.0f, 0.0f, 1.0f, 0.0f}}}
    }};
    return kIdent;
}

[[nodiscard]] inline const formats::Mdl10Model& canonical_humanoid_hitbox_rig(
    bool crouched,
    CsBotAnimState anim_state = CsBotAnimState::Idle
) {
    const bool hunched = (anim_state == CsBotAnimState::Reload ||
                          anim_state == CsBotAnimState::Plant ||
                          anim_state == CsBotAnimState::Defuse);
    static const formats::Mdl10Model kStandRig = [] {
        formats::Mdl10Model m{};
        formats::MdlBone root{};
        root.name = "Bip01";
        root.parent = -1;
        m.bones.push_back(root);
        // Tightened authentic GoldSrc humanoid OBB hitboxes matching actual character MDL mesh width
        m.hitboxes = {
            {0, formats::kHitGroupHead,     {-5.6f,  -5.6f,  20.5f}, { 5.6f,   5.6f, 33.5f}},
            {0, formats::kHitGroupChest,    {-6.8f,  -9.2f,   4.0f}, { 6.8f,   9.2f, 20.5f}},
            {0, formats::kHitGroupStomach,  {-6.2f,  -8.2f, -10.0f}, { 6.2f,   8.2f,  4.0f}},
            {0, formats::kHitGroupLeftArm,  {-5.2f,   9.2f,   0.0f}, { 6.5f,  14.2f, 19.5f}},
            {0, formats::kHitGroupRightArm, {-5.2f, -14.2f,   0.0f}, { 6.5f,  -9.2f, 19.5f}},
            {0, formats::kHitGroupLeftLeg,  {-6.5f,   0.5f, -36.0f}, { 6.5f,   8.2f,-10.0f}},
            {0, formats::kHitGroupRightLeg, {-6.5f,  -8.2f, -36.0f}, { 6.5f,  -0.5f,-10.0f}}
        };
        return m;
    }();
    static const formats::Mdl10Model kStandReloadRig = [] {
        formats::Mdl10Model m{};
        formats::MdlBone root{};
        root.name = "Bip01";
        root.parent = -1;
        m.bones.push_back(root);
        // Reloading hunched upper-body pose: head pitches forward (+X) & down (-Z), forearms tuck forward
        m.hitboxes = {
            {0, formats::kHitGroupHead,     {-1.8f,  -5.6f,  18.0f}, { 9.4f,   5.6f, 31.0f}},
            {0, formats::kHitGroupChest,    {-5.8f,  -9.2f,   3.5f}, { 7.8f,   9.2f, 19.5f}},
            {0, formats::kHitGroupStomach,  {-6.2f,  -8.2f, -10.0f}, { 6.2f,   8.2f,  3.5f}},
            {0, formats::kHitGroupLeftArm,  { 1.0f,   4.0f,   2.0f}, {13.5f,  12.0f, 16.5f}},
            {0, formats::kHitGroupRightArm, { 1.0f, -12.0f,   2.0f}, {13.5f,  -4.0f, 16.5f}},
            {0, formats::kHitGroupLeftLeg,  {-6.5f,   0.5f, -36.0f}, { 6.5f,   8.2f,-10.0f}},
            {0, formats::kHitGroupRightLeg, {-6.5f,  -8.2f, -36.0f}, { 6.5f,  -0.5f,-10.0f}}
        };
        return m;
    }();
    static const formats::Mdl10Model kCrouchRig = [] {
        formats::Mdl10Model m{};
        formats::MdlBone root{};
        root.name = "Bip01";
        root.parent = -1;
        m.bones.push_back(root);
        // Tightened crouched Hull-3 OBB hitboxes relative to canonical feet+36u origin (feet = -36, head = -11..+2)
        m.hitboxes = {
            {0, formats::kHitGroupHead,     {-5.0f,  -5.6f, -11.0f}, { 6.2f,   5.6f,   2.0f}},
            {0, formats::kHitGroupChest,    {-6.8f,  -9.2f, -21.0f}, { 6.8f,   9.2f, -11.0f}},
            {0, formats::kHitGroupStomach,  {-6.2f,  -8.2f, -27.5f}, { 6.2f,   8.2f, -21.0f}},
            {0, formats::kHitGroupLeftArm,  {-4.8f,   9.2f, -22.0f}, { 6.8f,  14.2f, -11.5f}},
            {0, formats::kHitGroupRightArm, {-4.8f, -14.2f, -22.0f}, { 6.8f,  -9.2f, -11.5f}},
            {0, formats::kHitGroupLeftLeg,  {-7.5f,   0.5f, -36.0f}, { 7.5f,   8.5f, -27.5f}},
            {0, formats::kHitGroupRightLeg, {-7.5f,  -8.5f, -36.0f}, { 7.5f,  -0.5f, -27.5f}}
        };
        return m;
    }();
    static const formats::Mdl10Model kCrouchReloadRig = [] {
        formats::Mdl10Model m{};
        formats::MdlBone root{};
        root.name = "Bip01";
        root.parent = -1;
        m.bones.push_back(root);
        m.hitboxes = {
            {0, formats::kHitGroupHead,     {-1.5f,  -5.6f, -13.5f}, { 9.7f,   5.6f,  -0.5f}},
            {0, formats::kHitGroupChest,    {-5.8f,  -9.2f, -21.5f}, { 7.8f,   9.2f, -12.0f}},
            {0, formats::kHitGroupStomach,  {-6.2f,  -8.2f, -27.5f}, { 6.2f,   8.2f, -21.5f}},
            {0, formats::kHitGroupLeftArm,  { 1.0f,   4.0f, -21.0f}, {13.5f,  12.0f, -12.5f}},
            {0, formats::kHitGroupRightArm, { 1.0f, -12.0f, -21.0f}, {13.5f,  -4.0f, -12.5f}},
            {0, formats::kHitGroupLeftLeg,  {-7.5f,   0.5f, -36.0f}, { 7.5f,   8.5f, -27.5f}},
            {0, formats::kHitGroupRightLeg, {-7.5f,  -8.5f, -36.0f}, { 7.5f,  -0.5f, -27.5f}}
        };
        return m;
    }();
    if (crouched) {
        return hunched ? kCrouchReloadRig : kCrouchRig;
    }
    return hunched ? kStandReloadRig : kStandRig;
}

} // namespace gsr::world::cs_detail

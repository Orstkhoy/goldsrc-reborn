#pragma once

#include "gsr/world/world_simulation.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace gsr::world::sim_detail {

inline std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

inline bool aabb_overlaps(Vec3 a_min, Vec3 a_max, Vec3 b_min, Vec3 b_max) noexcept {
    return a_min.x <= b_max.x && a_max.x >= b_min.x &&
           a_min.y <= b_max.y && a_max.y >= b_min.y &&
           a_min.z <= b_max.z && a_max.z >= b_min.z;
}

inline bool segment_intersects_aabb(Vec3 p0, Vec3 p1, Vec3 mn, Vec3 mx, f32& out_t) noexcept {
    f32 tmin = 0.0f;
    f32 tmax = 1.0f;
    const f32 d[3] = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
    const f32 s[3] = {p0.x, p0.y, p0.z};
    const f32 bmin[3] = {mn.x, mn.y, mn.z};
    const f32 bmax[3] = {mx.x, mx.y, mx.z};
    for (int i = 0; i < 3; ++i) {
        if (std::abs(d[i]) < 1e-6f) {
            if (s[i] < bmin[i] || s[i] > bmax[i]) return false;
        } else {
            const f32 inv = 1.0f / d[i];
            f32 t1 = (bmin[i] - s[i]) * inv;
            f32 t2 = (bmax[i] - s[i]) * inv;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
    }
    out_t = tmin;
    return true;
}

inline void rotate_aabb_xy(
    Vec3 base_mins,
    Vec3 base_maxs,
    Vec3 pivot,
    f32 yaw_rad,
    Vec3 ofs,
    Vec3& out_mins,
    Vec3& out_maxs
) noexcept {
    const f32 c = std::cos(yaw_rad);
    const f32 s = std::sin(yaw_rad);
    const f32 xs[2] = {base_mins.x - pivot.x, base_maxs.x - pivot.x};
    const f32 ys[2] = {base_mins.y - pivot.y, base_maxs.y - pivot.y};
    f32 mn_x = 1e9f, mn_y = 1e9f, mx_x = -1e9f, mx_y = -1e9f;
    for (f32 rx : xs) {
        for (f32 ry : ys) {
            const f32 wx = pivot.x + rx * c - ry * s + ofs.x;
            const f32 wy = pivot.y + rx * s + ry * c + ofs.y;
            mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
            mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
        }
    }
    out_mins = {mn_x, mn_y, base_mins.z + ofs.z};
    out_maxs = {mx_x, mx_y, base_maxs.z + ofs.z};
}

inline f32 get_kv_float(const std::unordered_map<std::string, std::string>& kv, const char* key, f32 fallback) {
    const auto it = kv.find(key);
    if (it == kv.end()) return fallback;
    try {
        return std::stof(it->second);
    } catch (...) {
        return fallback;
    }
}

inline std::string get_kv_str(const std::unordered_map<std::string, std::string>& kv, const char* key) {
    const auto it = kv.find(key);
    return (it != kv.end()) ? it->second : std::string{};
}

inline bool parse_vec3(std::string_view s, Vec3& out) {
    std::istringstream iss{std::string(s)};
    return static_cast<bool>(iss >> out.x >> out.y >> out.z);
}

inline Vec3 movedir_from_angle(f32 angle_deg) noexcept {
    if (std::abs(angle_deg - (-1.0f)) < 0.5f) return {0.0f, 0.0f, 1.0f};   // UP
    if (std::abs(angle_deg - (-2.0f)) < 0.5f) return {0.0f, 0.0f, -1.0f};  // DOWN
    const f32 rad = angle_deg * math::kPi / 180.0f;
    return {std::cos(rad), std::sin(rad), 0.0f};
}

inline std::string strip_leading_bang(std::string s) {
    if (!s.empty() && s[0] == '!') {
        s.erase(0, 1);
    }
    return s;
}

// The solid box of a character, and its id in the list of solid boxes.
constexpr i32 npc_solid_id(i32 npc_id) noexcept { return -10000 - npc_id; }
inline i32 npc_solid_id(const NpcEntity& npc) noexcept { return npc_solid_id(npc.id); }
inline f32 npc_speed(const NpcEntity& npc, bool runs) noexcept { // As fast as the feet of its model go
    const f32 pace = runs && npc.run_pace > 0.0f ? npc.run_pace : npc.walk_pace;
    return pace > 0.0f ? pace : npc.move_speed;
}
inline f32 npc_solid_radius(const NpcEntity& npc) noexcept { return std::max(12.0f, npc.radius); }
inline f32 npc_solid_height(const NpcEntity& npc) noexcept { return std::max(24.0f, npc.height); }

inline Vec3 rot_axis_from_spawnflags(int flags) noexcept {
    if ((flags & 64) != 0) return {1.0f, 0.0f, 0.0f};
    if ((flags & 128) != 0) return {0.0f, 1.0f, 0.0f};
    return {0.0f, 0.0f, 1.0f};
}

inline Vec3 parse_movedir_from_kv(const std::unordered_map<std::string, std::string>& kv) {
    Vec3 ang_vec{};
    const std::string angles_str = get_kv_str(kv, "angles");
    const bool has_angles = !angles_str.empty() && parse_vec3(angles_str, ang_vec);
    const bool angles_is_zero = has_angles &&
        std::abs(ang_vec.x) < 1e-4f &&
        std::abs(ang_vec.y) < 1e-4f &&
        std::abs(ang_vec.z) < 1e-4f;
    const bool has_angle_kv = (kv.find("angle") != kv.end());
    if (has_angles && !(angles_is_zero && has_angle_kv)) {
        const f32 pr = ang_vec.x * math::kPi / 180.0f;
        const f32 yr = ang_vec.y * math::kPi / 180.0f;
        const f32 cp = std::cos(pr);
        return {cp * std::cos(yr), cp * std::sin(yr), -std::sin(pr)};
    }
    const f32 ang = get_kv_float(kv, "angle", 0.0f);
    return movedir_from_angle(ang);
}

inline void parse_rendercolor(const std::unordered_map<std::string, std::string>& kv, u8& r, u8& g, u8& b) {
    Vec3 col{};
    if (parse_vec3(get_kv_str(kv, "rendercolor"), col)) {
        r = static_cast<u8>(std::clamp(static_cast<int>(col.x), 0, 255));
        g = static_cast<u8>(std::clamp(static_cast<int>(col.y), 0, 255));
        b = static_cast<u8>(std::clamp(static_cast<int>(col.z), 0, 255));
    }
}

inline bool try_map_pickup_classname(std::string_view cls, PickupEvent& out) {
    if (cls == "item_healthkit") { out = {PickupKind::Health, WeaponId::Handgun9mm, 25}; return true; }
    if (cls == "item_battery") { out = {PickupKind::Battery, WeaponId::Handgun9mm, 15}; return true; }
    if (cls == "item_longjump") { out = {PickupKind::LongJump, WeaponId::Handgun9mm, 1}; return true; }
    if (cls == "item_suit") { out = {PickupKind::Suit, WeaponId::Handgun9mm, 1}; return true; }
    if (cls == "weapon_crowbar") { out = {PickupKind::Weapon, WeaponId::Crowbar, 0}; return true; }
    if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") { out = {PickupKind::Weapon, WeaponId::Handgun9mm, 17}; return true; }
    if (cls == "weapon_357" || cls == "weapon_python") { out = {PickupKind::Weapon, WeaponId::Magnum357, 6}; return true; }
    if (cls == "weapon_shotgun") { out = {PickupKind::Weapon, WeaponId::Shotgun, 8}; return true; }
    if (cls == "weapon_9mmar" || cls == "weapon_mp5") { out = {PickupKind::Weapon, WeaponId::Mp5, 25}; return true; }
    if (cls == "weapon_handgrenade") { out = {PickupKind::Weapon, WeaponId::HandGrenade, 5}; return true; }
    if (cls == "weapon_satchel") { out = {PickupKind::Weapon, WeaponId::Satchel, 2}; return true; }
    if (cls == "weapon_tripmine") { out = {PickupKind::Weapon, WeaponId::Tripmine, 1}; return true; }
    if (cls == "weapon_snark" || cls == "weapon_squeak") { out = {PickupKind::Weapon, WeaponId::Snark, 5}; return true; }
    if (cls == "weapon_crossbow") { out = {PickupKind::Weapon, WeaponId::Crossbow, 5}; return true; }
    if (cls == "weapon_rpg") { out = {PickupKind::Weapon, WeaponId::Rpg, 2}; return true; }
    if (cls == "weapon_gauss") { out = {PickupKind::Weapon, WeaponId::Gauss, 20}; return true; }
    if (cls == "weapon_egon") { out = {PickupKind::Weapon, WeaponId::Egon, 20}; return true; }
    if (cls == "weapon_hornetgun") { out = {PickupKind::Weapon, WeaponId::Hornetgun, 8}; return true; }
    if (cls == "ammo_9mmclip" || cls == "ammo_glockclip") { out = {PickupKind::Ammo, WeaponId::Handgun9mm, 17}; return true; }
    if (cls == "ammo_9mmbox" || cls == "ammo_9mmar" || cls == "ammo_mp5clip" || cls == "ammo_9mmarclip") { out = {PickupKind::Ammo, WeaponId::Mp5, 50}; return true; }
    if (cls == "ammo_357") { out = {PickupKind::Ammo, WeaponId::Magnum357, 6}; return true; }
    if (cls == "ammo_buckshot") { out = {PickupKind::Ammo, WeaponId::Shotgun, 12}; return true; }
    if (cls == "ammo_argrenades" || cls == "ammo_mp5grenades") { out = {PickupKind::Mp5GrenadeAmmo, WeaponId::Mp5, 2}; return true; }
    if (cls == "ammo_crossbow") { out = {PickupKind::Ammo, WeaponId::Crossbow, 5}; return true; }
    if (cls == "ammo_rpgclip") { out = {PickupKind::Ammo, WeaponId::Rpg, 1}; return true; }
    if (cls == "ammo_gaussclip") { out = {PickupKind::Ammo, WeaponId::Gauss, 20}; return true; }
    if (cls == "ammo_egonclip") { out = {PickupKind::Ammo, WeaponId::Egon, 20}; return true; }
    return false;
}

// A pickup with this `respawn_timer` does not come back.
inline constexpr f32 kPickupTaken = 1e9f;

// What a crate can hold, by the number that map makers choose (`spawnobject`, 0 = nothing).
inline const char* breakable_spawn_object_classname(int spawn_object) noexcept {
    static constexpr const char* kSpawnObjects[22] = {
        nullptr,               // 0: nothing
        "item_battery",        // 1
        "item_healthkit",      // 2
        "weapon_9mmhandgun",   // 3
        "ammo_9mmclip",        // 4
        "weapon_9mmar",        // 5
        "ammo_9mmar",          // 6
        "ammo_argrenades",     // 7
        "weapon_shotgun",      // 8
        "ammo_buckshot",       // 9
        "weapon_crossbow",     // 10
        "ammo_crossbow",       // 11
        "weapon_357",          // 12
        "ammo_357",            // 13
        "weapon_rpg",          // 14
        "ammo_rpgclip",        // 15
        "ammo_gaussclip",      // 16
        "weapon_handgrenade",  // 17
        "weapon_tripmine",     // 18
        "weapon_satchel",      // 19
        "weapon_snark",        // 20
        "weapon_hornetgun"     // 21
    };
    if (spawn_object <= 0 || spawn_object >= 22) return nullptr;
    return kSpawnObjects[spawn_object];
}

// Maps a `weaponbox` key/value pair (HL1 ammo-name keys from weapons.cpp:1246-1395 or weapon_*/ammo_* names).
inline bool try_map_weaponbox_kv(std::string_view key_lower, int qty, PickupEvent& out) {
    if (qty <= 0) return false;
    if (key_lower == "9mm") { out = {PickupKind::Ammo, WeaponId::Handgun9mm, qty}; return true; }
    if (key_lower == "357") { out = {PickupKind::Ammo, WeaponId::Magnum357, qty}; return true; }
    if (key_lower == "buckshot") { out = {PickupKind::Ammo, WeaponId::Shotgun, qty}; return true; }
    if (key_lower == "bolts") { out = {PickupKind::Ammo, WeaponId::Crossbow, qty}; return true; }
    if (key_lower == "rockets") { out = {PickupKind::Ammo, WeaponId::Rpg, qty}; return true; }
    if (key_lower == "uranium") { out = {PickupKind::Ammo, WeaponId::Gauss, qty}; return true; }
    if (key_lower == "argrenades") { out = {PickupKind::Mp5GrenadeAmmo, WeaponId::Mp5, qty}; return true; }
    if (key_lower == "hornets") { out = {PickupKind::Ammo, WeaponId::Hornetgun, qty}; return true; }
    if (key_lower == "hand grenade") { out = {PickupKind::Weapon, WeaponId::HandGrenade, qty}; return true; }
    if (key_lower == "satchel charge") { out = {PickupKind::Weapon, WeaponId::Satchel, qty}; return true; }
    if (key_lower == "trip mine") { out = {PickupKind::Weapon, WeaponId::Tripmine, qty}; return true; }
    if (key_lower == "snarks") { out = {PickupKind::Weapon, WeaponId::Snark, qty}; return true; }
    if (try_map_pickup_classname(key_lower, out)) {
        if (out.kind == PickupKind::Ammo || out.kind == PickupKind::Mp5GrenadeAmmo) {
            out.amount = qty;
        }
        return true;
    }
    return false;
}

constexpr i32 kFirstWaterId = 9000; // Below the ids of NPCs, and above those of all other brushes

// The NPC that a monster_* entity describes. Empty when the class is unknown or the entity has no origin.
[[nodiscard]] std::optional<NpcEntity> make_npc(const formats::BspEntityData& ent, i32 id);
[[nodiscard]] Vec3 npc_eye(const NpcEntity& npc) noexcept;
[[nodiscard]] inline f32 length_xy(Vec3 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }
void set_up_soldier(NpcEntity& npc); // Its gun, head and senses, by the keys of the map

// Everybody fights the other side. Soldiers and aliens also fight each other.
[[nodiscard]] bool are_enemies(const NpcEntity& a, const NpcEntity& b) noexcept;

inline void move_pickup(WorldSimulation::PickupItem& pk, Vec3 to_goldsrc) {
    const Vec3 by = physics::BspCollisionWorld::goldsrc_to_yup(math::sub(to_goldsrc, pk.origin_goldsrc));
    pk.origin_goldsrc = to_goldsrc;
    for (auto& v : pk.base_vertices) {
        v.pos[0] += by.x;
        v.pos[1] += by.y;
        v.pos[2] += by.z;
    }
}
// The same for things that only stand there, like plants and cockroaches
[[nodiscard]] std::optional<NpcEntity> make_scenery(const formats::BspEntityData& ent, i32 id);

[[nodiscard]] inline Vec3 scaled(Vec3 v, f32 k) noexcept { return {v.x * k, v.y * k, v.z * k}; }

[[nodiscard]] inline Vec3 npc_middle(const NpcEntity& npc) noexcept {
    return {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.5f};
}

[[nodiscard]] inline Vec3 feet_below(Vec3 middle) noexcept { return {middle.x, middle.y, middle.z - 36.0f}; }

// The hull of the map in which an NPC moves, and half the height of that hull
[[nodiscard]] inline u32 npc_hull(const NpcEntity& npc) noexcept { return npc.radius > 32.0f ? 2u : (npc.height <= 40.0f ? 3u : 1u); }
[[nodiscard]] inline f32 npc_hull_half_height(u32 hull) noexcept { return hull == 2u ? 32.0f : (hull == 3u ? 18.0f : 36.0f); }

// Keys that a companion from another map has on top of those of its own map
inline constexpr const char* kKeyHome = "gsr_home";       // Its `origin` in the map it comes from
inline constexpr const char* kKeyHealth = "gsr_health";
inline constexpr const char* kKeyFollows = "gsr_follows";
inline constexpr const char* kKeyAtNode = "gsr_at_node"; // A Gonarch that arrives at its next node, not where it stood

inline constexpr int kGlobalDead = 2; // In `global_states_`, like the state of an env_global
inline constexpr f32 kSoldierMemorySeconds = 12.0f;
inline constexpr f32 kEnemyMemorySeconds = 6.0f; // How long an NPC looks for an enemy that it does not see any more
inline constexpr std::size_t kMaxNpcShots = 64;
inline constexpr f32 kTentacleHeight = 640.0f; // While it stands. In its pit almost nothing is left to hit

} // namespace gsr::world::sim_detail

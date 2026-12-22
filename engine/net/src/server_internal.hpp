#pragma once
#include "gsr/net/server.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/net/bitbuf.hpp"
#include "gsr/net/voice.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <random>
#include <sstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <sys/random.h>
#else
#include <cstdlib>
#endif

namespace gsr::net {

namespace server_detail {

inline constexpr i32 kNetHitGroupGeneric  = 0;
inline constexpr i32 kNetHitGroupHead     = 1;
inline constexpr i32 kNetHitGroupChest    = 2;
inline constexpr i32 kNetHitGroupStomach  = 3;
inline constexpr i32 kNetHitGroupLeftArm  = 4;
inline constexpr i32 kNetHitGroupRightArm = 5;
inline constexpr i32 kNetHitGroupLeftLeg  = 6;
inline constexpr i32 kNetHitGroupRightLeg = 7;
inline constexpr i32 kNetHitGroupShield   = 8;

inline f32 lerp_angle_rad(f32 a, f32 b, f32 t) noexcept {
    constexpr f32 kTwoPi = 6.28318530717958647692f;
    const f32 diff = std::remainder(b - a, kTwoPi);
    return a + diff * t;
}

inline bool ray_intersects_aabb(Vec3 start, Vec3 end, Vec3 mn, Vec3 mx, f32& out_t) noexcept {
    const Vec3 d{end.x - start.x, end.y - start.y, end.z - start.z};
    f32 tmin = 0.0f;
    f32 tmax = 1.0f;

    const f32 s[3] = {start.x, start.y, start.z};
    const f32 dv[3] = {d.x, d.y, d.z};
    const f32 bmn[3] = {mn.x, mn.y, mn.z};
    const f32 bmx[3] = {mx.x, mx.y, mx.z};

    for (int i = 0; i < 3; ++i) {
        if (std::abs(dv[i]) < 1e-7f) {
            if (s[i] < bmn[i] || s[i] > bmx[i]) return false;
        } else {
            const f32 inv = 1.0f / dv[i];
            f32 t0 = (bmn[i] - s[i]) * inv;
            f32 t1 = (bmx[i] - s[i]) * inv;
            if (t0 > t1) std::swap(t0, t1);
            tmin = std::max(tmin, t0);
            tmax = std::min(tmax, t1);
            if (tmin > tmax) return false;
        }
    }
    out_t = tmin;
    return true;
}

// Yaw-oriented GoldSrc multi-hitgroup ray test in player-local space:
// Evaluates Head, Chest, Stomach, Left/Right Arms (with CS 1.6 forearm-to-torso re-trace),
// Left/Right Legs, and Tactical Shield (strictly gated behind `allow_shield`).
inline bool trace_player_hitgroups_goldsrc(
    Vec3 start_g,
    Vec3 end_g,
    Vec3 pos_g,
    f32 yaw_yup_rad,
    bool crouching,
    bool allow_shield,
    f32& out_t,
    i32& out_hitgroup
) noexcept {
    // Broadphase against padded player hull first
    const f32 hz = crouching ? 18.0f : 36.0f;
    f32 broad_t = 1.0f;
    if (!ray_intersects_aabb(start_g, end_g,
                             {pos_g.x - 20.0f, pos_g.y - 20.0f, pos_g.z - hz},
                             {pos_g.x + 20.0f, pos_g.y + 20.0f, pos_g.z + hz}, broad_t)) {
        return false;
    }

    // Transform ray into yaw-aligned local space (+X forward, +Y right, +Z up in GoldSrc units)
    // In Y-up view space, forward_y = (sin(yaw), 0, -cos(yaw)) -> GoldSrc (+X = -Z_y, +Y = -X_y):
    // fwd_g = (cos(yaw), -sin(yaw), 0), right_g = (sin(yaw), cos(yaw), 0)
    const f32 c = std::cos(yaw_yup_rad);
    const f32 s = std::sin(yaw_yup_rad);
    auto to_local = [&](Vec3 p) noexcept -> Vec3 {
        const f32 dx = p.x - pos_g.x;
        const f32 dy = p.y - pos_g.y;
        const f32 dz = p.z - pos_g.z;
        return {dx * c - dy * s, dx * s + dy * c, dz};
    };

    const Vec3 ls = to_local(start_g);
    const Vec3 le = to_local(end_g);

    struct SubBox {
        Vec3 mn;
        Vec3 mx;
        i32 hitgroup;
    };

    // Authentic GoldSrc standing (72u tall, [-36..+36]) and crouched (36u tall, [-18..+18]) proportions
    std::array<SubBox, 8> boxes{};
    std::size_t box_count = 0;
    if (crouching) {
        boxes[box_count++] = {{-6.5f, -6.5f,   7.5f}, { 7.5f,  6.5f,  18.0f}, kNetHitGroupHead};
        boxes[box_count++] = {{-9.5f, -9.5f,  -2.0f}, { 9.5f,  9.5f,   7.5f}, kNetHitGroupChest};
        boxes[box_count++] = {{-9.0f, -9.0f, -10.0f}, { 9.0f,  9.0f,  -2.0f}, kNetHitGroupStomach};
        boxes[box_count++] = {{-7.0f, -15.5f, -4.0f}, { 9.0f, -9.5f,   7.5f}, kNetHitGroupLeftArm};
        boxes[box_count++] = {{-7.0f,   9.5f, -4.0f}, { 9.0f, 15.5f,   7.5f}, kNetHitGroupRightArm};
        boxes[box_count++] = {{-9.0f, -10.0f,-18.0f}, { 9.0f, -1.0f, -10.0f}, kNetHitGroupLeftLeg};
        boxes[box_count++] = {{-9.0f,   1.0f,-18.0f}, { 9.0f, 10.0f, -10.0f}, kNetHitGroupRightLeg};
        if (allow_shield) {
            boxes[box_count++] = {{10.5f, -12.0f, -14.0f}, {15.0f, 12.0f, 14.0f}, kNetHitGroupShield};
        }
    } else {
        boxes[box_count++] = {{-6.5f, -6.5f,  20.0f}, { 7.5f,  6.5f,  34.0f}, kNetHitGroupHead};
        boxes[box_count++] = {{-9.5f, -9.5f,   4.0f}, { 9.5f,  9.5f,  20.0f}, kNetHitGroupChest};
        boxes[box_count++] = {{-9.0f, -9.0f,  -8.0f}, { 9.0f,  9.0f,   4.0f}, kNetHitGroupStomach};
        boxes[box_count++] = {{-7.0f, -15.5f,  0.0f}, {10.0f, -9.5f,  19.0f}, kNetHitGroupLeftArm};
        boxes[box_count++] = {{-7.0f,   9.5f,  0.0f}, {10.0f, 15.5f,  19.0f}, kNetHitGroupRightArm};
        boxes[box_count++] = {{-8.5f, -10.0f,-36.0f}, { 8.5f, -1.0f,  -8.0f}, kNetHitGroupLeftLeg};
        boxes[box_count++] = {{-8.5f,   1.0f,-36.0f}, { 8.5f, 10.0f,  -8.0f}, kNetHitGroupRightLeg};
        if (allow_shield) {
            boxes[box_count++] = {{11.0f, -12.0f, -18.0f}, {15.5f, 12.0f, 24.0f}, kNetHitGroupShield};
        }
    }

    f32 best_t = 1.0f;
    i32 best_hg = -1;
    f32 best_vital_t = 1.0f;
    i32 best_vital_hg = -1;

    for (std::size_t i = 0; i < box_count; ++i) {
        f32 t = 1.0f;
        if (ray_intersects_aabb(ls, le, boxes[i].mn, boxes[i].mx, t)) {
            if (t < best_t) {
                best_t = t;
                best_hg = boxes[i].hitgroup;
            }
            if ((boxes[i].hitgroup == kNetHitGroupHead ||
                 boxes[i].hitgroup == kNetHitGroupChest ||
                 boxes[i].hitgroup == kNetHitGroupStomach) &&
                t < best_vital_t) {
                best_vital_t = t;
                best_vital_hg = boxes[i].hitgroup;
            }
        }
    }

    if (best_hg < 0) {
        // Fallback to generous hull hit so edge grazes never ghost through the player box
        out_t = broad_t;
        const f32 hit_z = ls.z + (le.z - ls.z) * broad_t;
        out_hitgroup = (hit_z >= (crouching ? 8.0f : 20.0f)) ? kNetHitGroupHead : kNetHitGroupChest;
        return true;
    }

    // CS 1.6 forearm-to-torso penetration (#99): if the ray enters an arm first and continues directly
    // into Head/Chest/Stomach right behind it, promote the hit to the vital torso/head hitgroup!
    if ((best_hg == kNetHitGroupLeftArm || best_hg == kNetHitGroupRightArm) && best_vital_hg >= 0) {
        best_t = best_vital_t;
        best_hg = best_vital_hg;
    }

    out_t = best_t;
    out_hitgroup = best_hg;
    return true;
}

inline f32 hitgroup_damage_multiplier(i32 hitgroup, bool cs_mode) noexcept {
    switch (hitgroup) {
        case kNetHitGroupHead:     return cs_mode ? 4.0f : 2.5f;
        case kNetHitGroupStomach:  return 1.25f;
        case kNetHitGroupLeftLeg:
        case kNetHitGroupRightLeg: return 0.75f;
        case kNetHitGroupShield:   return 0.0f;
        case kNetHitGroupChest:
        case kNetHitGroupLeftArm:
        case kNetHitGroupRightArm:
        default:                   return 1.0f;
    }
}

inline bool player_state_differs(const PlayerNetState& a, const PlayerNetState& b) noexcept {
    return a.active != b.active ||
           std::abs(a.origin_goldsrc.x - b.origin_goldsrc.x) >= 0.125f ||
           std::abs(a.origin_goldsrc.y - b.origin_goldsrc.y) >= 0.125f ||
           std::abs(a.origin_goldsrc.z - b.origin_goldsrc.z) >= 0.125f ||
           std::abs(a.yaw - b.yaw) >= 0.002f ||
           std::abs(a.pitch - b.pitch) >= 0.002f ||
           a.health != b.health ||
           a.armor != b.armor ||
           a.weapon_id != b.weapon_id ||
           a.flags != b.flags ||
           a.frags != b.frags ||
           a.deaths != b.deaths ||
           a.ping_ms != b.ping_ms ||
           a.team != b.team ||
           a.name != b.name ||
           a.model_name != b.model_name;
}

inline std::string_view trim_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

inline bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

inline const char* team_name_str(TeamId team) noexcept {
    switch (team) {
        case TeamId::Red:       return "Red";
        case TeamId::Blue:      return "Blue";
        case TeamId::Spectator: return "Spectator";
        case TeamId::None:
        default:                return "None";
    }
}

inline u32 csprng_u32() noexcept {
    u32 val = 0u;
#if defined(_WIN32)
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&val), sizeof(val), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 && val != 0u) {
        return val;
    }
#elif defined(__linux__) && !defined(__ANDROID__)
    if (getrandom(&val, sizeof(val), 0) == static_cast<ssize_t>(sizeof(val)) && val != 0u) {
        return val;
    }
#elif defined(__ANDROID__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(&val, sizeof(val));
    if (val != 0u) return val;
#endif
    std::random_device rd;
    val = rd();
    return (val != 0u) ? val : 0x9E3779B9u;
}

inline bool constant_time_equals(std::string_view a, std::string_view b) noexcept {
    const std::size_t max_len = std::max(a.size(), b.size());
    u8 diff = (a.size() == b.size()) ? 0u : 1u;
    for (std::size_t i = 0; i < max_len; ++i) {
        const u8 ca = (i < a.size()) ? static_cast<u8>(a[i]) : 0u;
        const u8 cb = (i < b.size()) ? static_cast<u8>(b[i]) : 0u;
        diff |= static_cast<u8>(ca ^ cb);
    }
    return diff == 0u;
}

inline bool is_valid_map_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64u) return false;
    if (name.size() > 4u && iequals(name.substr(name.size() - 4u), ".bsp")) {
        name.remove_suffix(4u);
    }
    if (name.empty()) return false;
    for (char c : name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isalnum(uc) && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

inline const char* game_mode_str(GameMode mode) noexcept {
    switch (mode) {
        case GameMode::TeamDeathmatch: return "TeamDeathmatch";
        case GameMode::Coop:           return "Coop";
        case GameMode::Deathmatch:
        default:                       return "Deathmatch";
    }
}

} // namespace server_detail

} // namespace gsr::net

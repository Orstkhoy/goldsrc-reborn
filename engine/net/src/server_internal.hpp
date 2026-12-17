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

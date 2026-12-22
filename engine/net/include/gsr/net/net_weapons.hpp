#pragma once

#include "gsr/core/types.hpp"
#include "gsr/world/weapons.hpp"

#include <array>
#include <cctype>
#include <span>
#include <string>
#include <string_view>

namespace gsr::net {

// Unified 44-entry GoldSrc network weapon catalog:
// - IDs  0..13: All 14 Half-Life 1 weapons (exact 1:1 match with world::WeaponId)
// - IDs 14..43: All 30 Counter-Strike 1.6 weapons (exact 1:1 match with build_cstrike_weapon_catalog())
inline constexpr u8 kCs16NetWeaponBase = 14u;
inline constexpr u8 kNetWeaponCount    = 44u;

struct NetWeaponMeta {
    u8 id = 0;
    const char* classname = "weapon_crowbar";
    const char* display_name = "CROWBAR";
    const char* fire_sound = "weapons/cbar_miss1.wav";
    const char* silenced_fire_sound = "";
    bool is_cs16 = false;
};

namespace detail {

inline constexpr std::array<NetWeaponMeta, kNetWeaponCount> kNetWeaponTable = {{
    // Half-Life 1 (0..13)
    {0u,  "weapon_crowbar",     "CROWBAR",         "weapons/cbar_miss1.wav",         "", false},
    {1u,  "weapon_9mmhandgun",  "9MM HANDGUN",     "weapons/pl_gun3.wav",            "", false},
    {2u,  "weapon_357",         ".357 MAGNUM",     "weapons/357_shot1.wav",          "", false},
    {3u,  "weapon_shotgun",     "SPAS-12 SHOTGUN", "weapons/sbarrel1.wav",           "", false},
    {4u,  "weapon_9mmar",       "MP5 9MM AR",      "weapons/hks1.wav",               "", false},
    {5u,  "weapon_handgrenade", "HAND GRENADE",    "weapons/g_bounce1.wav",          "", false},
    {6u,  "weapon_crossbow",    "CROSSBOW",        "weapons/xbow_fire1.wav",         "", false},
    {7u,  "weapon_rpg",         "RPG LAUNCHER",    "weapons/rocketfire1.wav",        "", false},
    {8u,  "weapon_gauss",       "TAU CANNON",      "weapons/gauss2.wav",             "", false},
    {9u,  "weapon_egon",        "GLUON GUN",       "weapons/egon_run3.wav",          "", false},
    {10u, "weapon_satchel",     "SATCHEL CHARGE",  "weapons/g_bounce1.wav",          "", false},
    {11u, "weapon_hornetgun",   "HIVEHAND",        "agrunt/ag_fire1.wav",            "", false},
    {12u, "weapon_tripmine",    "TRIPMINE",        "weapons/mine_deploy.wav",        "", false},
    {13u, "weapon_snark",       "SNARK",           "squeek/sqk_deploy1.wav",         "", false},

    // Counter-Strike 1.6 (14..43)
    {14u, "weapon_knife",        "Knife",               "sound/weapons/knife_slash1.wav", "", true},
    {15u, "weapon_glock18",      "Glock-18",            "sound/weapons/glock18-2.wav",    "", true},
    {16u, "weapon_usp",          "USP .45",             "sound/weapons/usp_unsil-1.wav",  "sound/weapons/usp1.wav", true},
    {17u, "weapon_p228",         "P228",                "sound/weapons/p228-1.wav",       "", true},
    {18u, "weapon_deagle",       "Desert Eagle",        "sound/weapons/deagle-1.wav",     "", true},
    {19u, "weapon_fiveseven",    "Five-SeveN",          "sound/weapons/fiveseven-1.wav",  "", true},
    {20u, "weapon_elite",        "Dual Elites",         "sound/weapons/elite_fire.wav",   "", true},
    {21u, "weapon_m3",           "M3 Super 90",         "sound/weapons/m3-1.wav",         "", true},
    {22u, "weapon_xm1014",       "XM1014",              "sound/weapons/xm1014-1.wav",     "", true},
    {23u, "weapon_tmp",          "TMP",                 "sound/weapons/tmp-1.wav",        "sound/weapons/tmp-1.wav", true},
    {24u, "weapon_mac10",        "MAC-10",              "sound/weapons/mac10-1.wav",      "", true},
    {25u, "weapon_mp5navy",      "MP5-Navy",            "sound/weapons/mp5-1.wav",        "", true},
    {26u, "weapon_ump45",        "UMP-45",              "sound/weapons/ump45-1.wav",      "", true},
    {27u, "weapon_p90",          "ES P90",              "sound/weapons/p90-1.wav",        "", true},
    {28u, "weapon_famas",        "FAMAS",               "sound/weapons/famas-1.wav",      "", true},
    {29u, "weapon_galil",        "Galil",               "sound/weapons/galil-1.wav",      "", true},
    {30u, "weapon_ak47",         "AK-47",               "sound/weapons/ak47-1.wav",       "", true},
    {31u, "weapon_m4a1",         "M4A1",                "sound/weapons/m4a1_unsil-1.wav", "sound/weapons/m4a1-1.wav", true},
    {32u, "weapon_aug",          "Steyr AUG",           "sound/weapons/aug-1.wav",        "", true},
    {33u, "weapon_sg552",        "SG-552",              "sound/weapons/sg552-1.wav",      "", true},
    {34u, "weapon_scout",        "Scout",               "sound/weapons/scout_fire-1.wav", "", true},
    {35u, "weapon_awp",          "AWP",                 "sound/weapons/awp1.wav",         "", true},
    {36u, "weapon_g3sg1",        "G3SG1",               "sound/weapons/g3sg1-1.wav",      "", true},
    {37u, "weapon_sg550",        "SG-550",              "sound/weapons/sg550-1.wav",      "", true},
    {38u, "weapon_m249",         "M249 Para",           "sound/weapons/m249-1.wav",       "", true},
    {39u, "weapon_hegrenade",    "HE Grenade",          "sound/weapons/pinpull.wav",      "", true},
    {40u, "weapon_flashbang",    "Flashbang",           "sound/weapons/pinpull.wav",      "", true},
    {41u, "weapon_smokegrenade", "Smoke Grenade",       "sound/weapons/pinpull.wav",      "", true},
    {42u, "weapon_shield",       "Tactical Shield",     "sound/weapons/usp_unsil-1.wav",  "", true},
    {43u, "weapon_c4",           "C4 Explosive",        "sound/weapons/c4_plant.wav",     "", true},
}};

[[nodiscard]] inline bool ascii_ieq(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace detail

[[nodiscard]] inline const NetWeaponMeta& net_weapon_meta(u8 net_wid) noexcept {
    const std::size_t idx = (net_wid < kNetWeaponCount) ? static_cast<std::size_t>(net_wid) : 1u;
    return detail::kNetWeaponTable[idx];
}

[[nodiscard]] inline bool is_cs16_net_weapon(u8 net_wid) noexcept {
    return net_wid >= kCs16NetWeaponBase && net_wid < kNetWeaponCount;
}

[[nodiscard]] inline u8 net_weapon_id_from_classname(std::string_view classname, bool prefer_cs16 = true) noexcept {
    if (classname.empty()) {
        return prefer_cs16 ? 15u : 1u;
    }
    if (prefer_cs16) {
        for (std::size_t i = kCs16NetWeaponBase; i < kNetWeaponCount; ++i) {
            if (detail::ascii_ieq(detail::kNetWeaponTable[i].classname, classname)) {
                return static_cast<u8>(i);
            }
        }
        for (std::size_t i = 0; i < kCs16NetWeaponBase; ++i) {
            if (detail::ascii_ieq(detail::kNetWeaponTable[i].classname, classname)) {
                return static_cast<u8>(i);
            }
        }
    } else {
        for (std::size_t i = 0; i < kNetWeaponCount; ++i) {
            if (detail::ascii_ieq(detail::kNetWeaponTable[i].classname, classname)) {
                return static_cast<u8>(i);
            }
        }
    }
    return prefer_cs16 ? 15u : 1u;
}

[[nodiscard]] inline const char* net_weapon_classname(u8 net_wid) noexcept {
    return net_weapon_meta(net_wid).classname;
}

[[nodiscard]] inline const char* net_weapon_display_name(u8 net_wid) noexcept {
    return net_weapon_meta(net_wid).display_name;
}

[[nodiscard]] inline const char* net_weapon_fire_sound(u8 net_wid, bool silenced = false) noexcept {
    const auto& m = net_weapon_meta(net_wid);
    if (silenced && m.silenced_fire_sound != nullptr && m.silenced_fire_sound[0] != '\0') {
        return m.silenced_fire_sound;
    }
    return m.fire_sound;
}

// Standard IEEE 802.3 CRC32 (poly 0xEDB88320) for .bsp integrity verification across FastDL and UDP map transfer.
[[nodiscard]] inline u32 crc32_ieee(std::span<const u8> data) noexcept {
    static constexpr auto kTable = []() constexpr {
        std::array<u32, 256> tbl{};
        for (u32 i = 0; i < 256u; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
            }
            tbl[i] = c;
        }
        return tbl;
    }();

    u32 crc = 0xFFFFFFFFu;
    for (u8 b : data) {
        crc = kTable[(crc ^ b) & 0xFFu] ^ (crc >> 8u);
    }
    return crc ^ 0xFFFFFFFFu;
}

// Strict path-traversal-proof sanitizer for downloaded map filenames.
// Rejects '..', '/', '\', ':', control chars, or non-[a-zA-Z0-9_-] basenames; returns "<lower_base>.bsp" or empty.
[[nodiscard]] inline std::string sanitize_download_map_basename(std::string_view raw) {
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);
    if (raw.empty() || raw.size() > 64u) return {};

    // Reject any path separators or parent traversal tokens outright (do not merely strip "../")
    for (char c : raw) {
        if (c == '/' || c == '\\' || c == ':' || c == '\0') {
            return {};
        }
    }
    if (raw.find("..") != std::string_view::npos) {
        return {};
    }

    if (raw.size() > 4u) {
        const std::string_view ext = raw.substr(raw.size() - 4u);
        if (detail::ascii_ieq(ext, ".bsp")) {
            raw.remove_suffix(4u);
        }
    }
    if (raw.empty() || raw.size() > 56u) return {};

    std::string out;
    out.reserve(raw.size() + 4u);
    for (char c : raw) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isalnum(uc) && c != '_' && c != '-') {
            return {};
        }
        out.push_back(static_cast<char>(std::tolower(uc)));
    }
    out.append(".bsp");
    return out;
}

} // namespace gsr::net

#include "gsr/ui/hud_renderer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace gsr::ui {

namespace {

// Clean-room 5x7 uppercase/symbol/digit bitmap glyph table (packed 7 rows x 5 bits).
// Cell 0 in the 16x8 atlas (256x128, 16x16 per cell) is a solid white block for FillRGBA quads!
struct Glyph5x7 {
    char ch;
    u8 rows[7];
};

constexpr Glyph5x7 kGlyphs[] = {
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},

    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x11,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},

    {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
    {'"', {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}},
    {'#', {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}},
    {'$', {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}},
    {'%', {0x19,0x1A,0x02,0x04,0x08,0x0B,0x13}},
    {'&', {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}},
    {'\'',{0x04,0x04,0x08,0x00,0x00,0x00,0x00}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'*', {0x00,0x15,0x0E,0x1F,0x0E,0x15,0x00}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {',', {0x00,0x00,0x00,0x00,0x04,0x04,0x08}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {':', {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}},
    {';', {0x00,0x0C,0x0C,0x00,0x0C,0x04,0x08}},
    {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {'=', {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}},
    {'>', {0x10,0x08,0x04,0x02,0x04,0x08,0x10}},
    {'?', {0x0E,0x11,0x01,0x06,0x04,0x00,0x04}},
    {'@', {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}},
    {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
    {'\\',{0x10,0x08,0x08,0x04,0x02,0x02,0x01}},
    {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}},
    {'^', {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}},
    {'_', {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}},
    {'`', {0x08,0x04,0x02,0x00,0x00,0x00,0x00}},
    {'{', {0x02,0x04,0x04,0x08,0x04,0x04,0x02}},
    {'|', {0x04,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'}', {0x08,0x04,0x04,0x02,0x04,0x04,0x08}},
    {'~', {0x00,0x00,0x08,0x15,0x02,0x00,0x00}}
};

constexpr u32 kAtlasCols = 16;
constexpr u32 kAtlasRows = 8;
constexpr u32 kCellSize    = 16;
constexpr u32 kAtlasCellPx = 32; // 2x supersampled anti-aliased glyph cells (512x256 atlas)

int ascii_to_cell(char c) noexcept {
    const unsigned char uc = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(c)));
    if (uc < 32 || uc >= 127) return -1;
    return static_cast<int>(uc - 31);
}

} // namespace

std::vector<HudSpriteDef> parse_hud_txt(std::string_view text) {
    std::vector<HudSpriteDef> defs;
    std::istringstream iss{std::string(text)};
    std::string line;
    bool first_line = true;

    while (std::getline(iss, line)) {
        if (const auto pos = line.find("//"); pos != std::string::npos) {
            line.erase(pos);
        }
        std::istringstream ls(line);
        std::string first_tok;
        if (!(ls >> first_tok)) continue;

        if (first_line) {
            first_line = false;
            bool all_digits = !first_tok.empty();
            for (char c : first_tok) {
                if (!std::isdigit(static_cast<unsigned char>(c))) all_digits = false;
            }
            if (all_digits) continue;
        }

        HudSpriteDef def{};
        def.name = first_tok;
        if (ls >> def.resolution >> def.sprite_file >> def.x >> def.y >> def.width >> def.height) {
            defs.push_back(std::move(def));
        }
    }
    return defs;
}

HudRenderer::HudRenderer() {
    build_bitmap_font_atlas();
    vertices_.reserve(2048);
    batches_.reserve(16);
}

DeathNoticeWeaponInfo resolve_death_notice_weapon(
    std::string_view weapon_classname_or_name,
    bool is_cstrike
) {
    std::string low;
    low.reserve(weapon_classname_or_name.size());
    for (char c : weapon_classname_or_name) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') low.push_back(static_cast<char>(uc - 'A' + 'a'));
        else low.push_back(static_cast<char>(uc));
    }

    auto has = [&](std::string_view needle) noexcept {
        return low.find(needle) != std::string::npos;
    };

    // Counter-Strike 1.6 death-notice sprites (cstrike/sprites/hud.txt -> 640hud1.spr / 320hud1.spr)
    if (low == "weapon_ak47" || has("ak-47") || has("ak47") || has("cv-47"))
        return {"d_ak47", "d_skull", "AK-47"};
    if (low == "weapon_m4a1" || has("m4a1") || has("maverick"))
        return {"d_m4a1", "d_skull", "M4A1"};
    if (low == "weapon_awp" || has("awp") || has("magnum sniper"))
        return {"d_awp", "d_skull", "AWP"};
    if (low == "weapon_usp" || has("usp") || has("k&m .45"))
        return {"d_usp", "d_skull", "USP"};
    if (low == "weapon_glock18" || has("glock18") || has("glock 18") || (is_cstrike && has("glock")))
        return {"d_glock18", "d_skull", "GLOCK"};
    if (low == "weapon_deagle" || has("deagle") || has("desert eagle") || has("night hawk"))
        return {"d_deagle", "d_skull", "DEAGLE"};
    if (low == "weapon_p228" || has("p228") || has("228 compact"))
        return {"d_p228", "d_skull", "P228"};
    if (low == "weapon_fiveseven" || has("fiveseven") || has("five-seven") || has("5-7"))
        return {"d_fiveseven", "d_skull", "5-7"};
    if (low == "weapon_elite" || has("elite") || has("dual"))
        return {"d_elite", "d_skull", "ELITES"};
    if (low == "weapon_mp5navy" || has("mp5navy") || (is_cstrike && has("mp5")))
        return {"d_mp5navy", "d_skull", "MP5"};
    if (low == "weapon_ump45" || has("ump45") || has("ump"))
        return {"d_ump45", "d_skull", "UMP45"};
    if (low == "weapon_p90" || has("p90") || has("c90"))
        return {"d_p90", "d_skull", "P90"};
    if (low == "weapon_mac10" || has("mac10") || has("mac-10") || has("ingram"))
        return {"d_mac10", "d_skull", "MAC-10"};
    if (low == "weapon_tmp" || has("tmp") || has("schmidt machine"))
        return {"d_tmp", "d_skull", "TMP"};
    if (low == "weapon_famas" || has("famas") || has("clarion"))
        return {"d_famas", "d_skull", "FAMAS"};
    if (low == "weapon_galil" || has("galil") || has("defender"))
        return {"d_galil", "d_skull", "GALIL"};
    if (low == "weapon_aug" || has("aug") || has("bullpup"))
        return {"d_aug", "d_skull", "AUG"};
    if (low == "weapon_sg552" || has("sg552") || has("sg 552") || has("krieg 552"))
        return {"d_sg552", "d_skull", "SG552"};
    if (low == "weapon_scout" || has("scout"))
        return {"d_scout", "d_skull", "SCOUT"};
    if (low == "weapon_sg550" || has("sg550") || has("sg 550") || has("krieg 550"))
        return {"d_sg550", "d_skull", "SG550"};
    if (low == "weapon_g3sg1" || has("g3sg1") || has("d3/au"))
        return {"d_g3sg1", "d_skull", "G3SG1"};
    if (low == "weapon_m3" || has("leone 12") || low == "m3")
        return {"d_m3", "d_skull", "M3"};
    if (low == "weapon_xm1014" || has("xm1014") || has("auto shotgun"))
        return {"d_xm1014", "d_skull", "XM1014"};
    if (low == "weapon_m249" || has("m249") || has("para"))
        return {"d_m249", "d_skull", "M249"};
    if (low == "weapon_knife" || has("knife"))
        return {"d_knife", "d_skull", "KNIFE"};
    if (low == "weapon_hegrenade" || has("hegrenade") || has("he grenade"))
        return {"d_grenade", "d_skull", "HE"};
    if (low == "weapon_c4" || low == "c4" || has("c4 "))
        return {"d_skull", "", "C4"};

    // Half-Life 1 death-notice sprites (valve/sprites/hud.txt -> 640hud*.spr / 320hud*.spr)
    if (low == "weapon_crowbar" || has("crowbar"))
        return {"d_crowbar", "d_skull", "CROWBAR"};
    if (low == "weapon_9mmhandgun" || has("9mmhandgun") || has("9mm handgun") || has("glock"))
        return {"d_9mmhandgun", "d_skull", "9MM"};
    if (low == "weapon_357" || has("357") || has("python") || has("magnum"))
        return {"d_357", "d_skull", ".357"};
    if (low == "weapon_9mmar" || has("9mmar") || has("9mm assault") || has("mp5"))
        return {"d_9mmar", "d_skull", "MP5"};
    if (low == "weapon_shotgun" || has("shotgun"))
        return {"d_shotgun", "d_skull", "SHOTGUN"};
    if (low == "weapon_crossbow" || has("crossbow") || has("bolt"))
        return {"d_crossbow", "d_skull", "CROSSBOW"};
    if (low == "weapon_rpg" || has("rpg") || has("rocket"))
        return {"d_rpg_rocket", "d_rpg", "RPG"};
    if (low == "weapon_gauss" || has("gauss") || has("tau"))
        return {"d_gauss", "d_skull", "GAUSS"};
    if (low == "weapon_egon" || has("egon") || has("gluon"))
        return {"d_egon", "d_skull", "GLUON"};
    if (low == "weapon_hornetgun" || has("hornet") || has("hivehand"))
        return {"d_hornet", "d_hornetgun", "HORNET"};
    if (low == "weapon_handgrenade" || has("handgrenade") || has("hand grenade") || has("grenade"))
        return {"d_grenade", "d_skull", "GRENADE"};
    if (low == "weapon_satchel" || has("satchel"))
        return {"d_satchel", "d_skull", "SATCHEL"};
    if (low == "weapon_tripmine" || has("tripmine"))
        return {"d_tripmine", "d_skull", "TRIPMINE"};
    if (low == "weapon_snark" || has("snark"))
        return {"d_snark", "d_skull", "SNARK"};
    if (has("explosion") || has("blast"))
        return {"d_grenade", "d_skull", "BLAST"};

    // Generic short fallback (strip weapon_ prefix, uppercase, cap at 10 chars)
    std::string short_lbl(weapon_classname_or_name);
    if (short_lbl.rfind("weapon_", 0) == 0) short_lbl = short_lbl.substr(7);
    for (char& c : short_lbl) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    if (short_lbl.size() > 10u) short_lbl.resize(10u);
    if (short_lbl.empty()) short_lbl = "KILL";
    return {"d_skull", "", short_lbl};
}

void sort_scoreboard_entries(std::vector<HudScoreEntry>& entries) noexcept {
    std::stable_sort(entries.begin(), entries.end(), [](const HudScoreEntry& a, const HudScoreEntry& b) {
        if (a.frags != b.frags) return a.frags > b.frags;
        if (a.deaths != b.deaths) return a.deaths < b.deaths;
        if (a.is_local != b.is_local) return a.is_local;
        return a.name < b.name;
    });
}

void HudRenderer::set_hud_sprite_entries(std::vector<formats::HudSpriteAtlasEntry> entries) {
    sprite_entries_ = std::move(entries);
    sprite_index_.clear();
    sprite_index_.reserve(sprite_entries_.size());
    for (std::size_t i = 0; i < sprite_entries_.size(); ++i) {
        const auto& e = sprite_entries_[i];
        std::string key;
        key.reserve(e.name.size());
        for (char c : e.name) {
            const auto uc = static_cast<unsigned char>(c);
            key.push_back((uc >= 'A' && uc <= 'Z') ? static_cast<char>(uc - 'A' + 'a') : static_cast<char>(uc));
        }
        auto [it, inserted] = sprite_index_.emplace(std::move(key), i);
        if (!inserted) {
            const auto& cur = sprite_entries_[it->second];
            if (static_cast<i64>(e.width) * e.height > static_cast<i64>(cur.width) * cur.height) {
                it->second = i;
            }
        }
    }
}

const formats::HudSpriteAtlasEntry* HudRenderer::find_hud_sprite(std::string_view name) const noexcept {
    if (name.empty()) return nullptr;
    if (const auto it = sprite_index_.find(name); it != sprite_index_.end() && it->second < sprite_entries_.size()) {
        return &sprite_entries_[it->second];
    }
    if (name.size() <= 64u) {
        char buf[64];
        for (std::size_t i = 0; i < name.size(); ++i) {
            const auto uc = static_cast<unsigned char>(name[i]);
            buf[i] = (uc >= 'A' && uc <= 'Z') ? static_cast<char>(uc - 'A' + 'a') : static_cast<char>(uc);
        }
        const auto it = sprite_index_.find(std::string_view(buf, name.size()));
        if (it != sprite_index_.end() && it->second < sprite_entries_.size()) {
            return &sprite_entries_[it->second];
        }
    }
    return nullptr;
}

void HudRenderer::build_bitmap_font_atlas() {
    atlas_.width = kAtlasCols * kAtlasCellPx;  // 512
    atlas_.height = kAtlasRows * kAtlasCellPx; // 256
    atlas_.rgba8.assign(static_cast<std::size_t>(atlas_.width) * atlas_.height * 4u, 0u);

    auto set_px = [&](u32 x, u32 y, u8 a) {
        if (x >= atlas_.width || y >= atlas_.height) return;
        const std::size_t idx = (static_cast<std::size_t>(y) * atlas_.width + x) * 4u;
        atlas_.rgba8[idx + 0] = 255u;
        atlas_.rgba8[idx + 1] = 255u;
        atlas_.rgba8[idx + 2] = 255u;
        atlas_.rgba8[idx + 3] = std::max(atlas_.rgba8[idx + 3], a);
    };

    // Cell 0 = solid white block used by draw_rect()
    for (u32 y = 0; y < kAtlasCellPx; ++y) {
        for (u32 x = 0; x < kAtlasCellPx; ++x) {
            set_px(x, y, 255u);
        }
    }

    // Distance from point (px, py) to line segment (ax, ay)-(bx, by)
    auto seg_dist = [](f32 px, f32 py, f32 ax, f32 ay, f32 bx, f32 by) noexcept -> f32 {
        const f32 dx = bx - ax;
        const f32 dy = by - ay;
        const f32 l2 = dx * dx + dy * dy;
        f32 t = 0.0f;
        if (l2 > 1e-6f) {
            t = std::clamp(((px - ax) * dx + (py - ay) * dy) / l2, 0.0f, 1.0f);
        }
        const f32 cx = ax + t * dx;
        const f32 cy = ay + t * dy;
        return std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
    };

    for (const auto& g : kGlyphs) {
        const int cell = ascii_to_cell(g.ch);
        if (cell <= 0) continue;
        const u32 cell_x = (static_cast<u32>(cell) % kAtlasCols) * kAtlasCellPx;
        const u32 cell_y = (static_cast<u32>(cell) / kAtlasCols) * kAtlasCellPx;

        auto bit = [&](int r, int c) noexcept -> bool {
            if (r < 0 || r >= 7 || c < 0 || c >= 5) return false;
            return (g.rows[static_cast<std::size_t>(r)] & (1u << (4u - static_cast<u32>(c)))) != 0u;
        };

        struct Seg { f32 ax, ay, bx, by; };
        std::vector<Seg> segs;
        segs.reserve(32);

        auto to_pt = [](int r, int c) noexcept -> std::pair<f32, f32> {
            return {6.5f + static_cast<f32>(c) * 4.75f, 4.0f + static_cast<f32>(r) * 4.0f};
        };

        for (int r = 0; r < 7; ++r) {
            for (int c = 0; c < 5; ++c) {
                if (!bit(r, c)) continue;
                const auto [x0, y0] = to_pt(r, c);
                bool linked = false;
                // Connect horizontal, vertical, and clean diagonal strokes for smooth non-blocky curves
                const int dirs[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
                for (const auto& d : dirs) {
                    const int nr = r + d[0];
                    const int nc = c + d[1];
                    if (!bit(nr, nc)) continue;
                    // Avoid thickening diagonal bridges when an L-corner already connects them
                    if (d[0] != 0 && d[1] != 0 && (bit(r, nc) || bit(nr, c))) continue;
                    const auto [x1, y1] = to_pt(nr, nc);
                    segs.push_back({x0, y0, x1, y1});
                    linked = true;
                }
                if (!linked) {
                    segs.push_back({x0, y0, x0, y0});
                }
            }
        }

        constexpr f32 kStrokeRadius = 1.75f;
        constexpr f32 kAaSoftness = 1.05f;
        for (u32 ly = 0; ly < kAtlasCellPx; ++ly) {
            for (u32 lx = 0; lx < kAtlasCellPx; ++lx) {
                const f32 px = static_cast<f32>(lx) + 0.5f;
                const f32 py = static_cast<f32>(ly) + 0.5f;
                f32 min_d = 999.0f;
                for (const auto& sg : segs) {
                    const f32 d = seg_dist(px, py, sg.ax, sg.ay, sg.bx, sg.by);
                    if (d < min_d) min_d = d;
                }
                if (min_d < kStrokeRadius + kAaSoftness) {
                    const f32 cov = std::clamp((kStrokeRadius + kAaSoftness - min_d) / (kAaSoftness * 1.45f), 0.0f, 1.0f);
                    // Smoothstep coverage
                    const f32 sm = cov * cov * (3.0f - 2.0f * cov);
                    set_px(cell_x + lx, cell_y + ly, static_cast<u8>(std::clamp(sm * 255.0f, 0.0f, 255.0f)));
                }
            }
        }
    }
}

void HudRenderer::begin_frame(f32 screen_w, f32 screen_h) noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (has_last_frame_tp_) {
        const f32 dt_ms = std::chrono::duration<f32, std::milli>(now - last_frame_tp_).count();
        if (dt_ms > 0.001f && dt_ms < 2000.0f) {
            const f32 inst_fps = 1000.0f / dt_ms;
            smoothed_fps_ = (smoothed_fps_ <= 0.1f) ? inst_fps : (smoothed_fps_ * 0.88f + inst_fps * 0.12f);
            internal_frametimes_ms_[internal_ft_cursor_] = dt_ms;
            internal_ft_cursor_ = (internal_ft_cursor_ + 1u) % 64u;
            if (internal_ft_count_ < 64u) {
                ++internal_ft_count_;
            }
        }
    }
    last_frame_tp_ = now;
    has_last_frame_tp_ = true;

    screen_w_ = std::max(1.0f, screen_w);
    screen_h_ = std::max(1.0f, screen_h);
    vertices_.clear();
    batches_.clear();
    current_vert_limit_ = kMaxHudVerts - kReservedCriticalVerts;
    ++frame_counter_;
}

void HudRenderer::push_quad(
    HudTexSlot slot, bool additive,
    f32 x, f32 y, f32 w, f32 h,
    f32 u0, f32 v0, f32 u1, f32 v1,
    f32 r, f32 g, f32 b, f32 a
) {
    if (vertices_.size() + 6u > current_vert_limit_ || vertices_.size() + 6u > kMaxHudVerts) {
        return;
    }
    const u32 first = static_cast<u32>(vertices_.size());
    const HudVertex v_tl{{x,     y    }, {u0, v0}, {r, g, b, a}};
    const HudVertex v_tr{{x + w, y    }, {u1, v0}, {r, g, b, a}};
    const HudVertex v_br{{x + w, y + h}, {u1, v1}, {r, g, b, a}};
    const HudVertex v_bl{{x,     y + h}, {u0, v1}, {r, g, b, a}};
    vertices_.push_back(v_tl);
    vertices_.push_back(v_tr);
    vertices_.push_back(v_br);
    vertices_.push_back(v_tl);
    vertices_.push_back(v_br);
    vertices_.push_back(v_bl);

    if (!batches_.empty() &&
        batches_.back().texture == slot &&
        batches_.back().additive == additive &&
        batches_.back().first_vertex + batches_.back().vertex_count == first) {
        batches_.back().vertex_count += 6u;
    } else {
        batches_.push_back(HudBatch{first, 6u, slot, additive});
    }
}

void HudRenderer::draw_rect(f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, f32 a) {
    const f32 u = (static_cast<f32>(kAtlasCellPx) * 0.5f) / static_cast<f32>(atlas_.width);
    const f32 v = (static_cast<f32>(kAtlasCellPx) * 0.5f) / static_cast<f32>(atlas_.height);
    push_quad(HudTexSlot::Font, false, x, y, w, h, u, v, u, v, r, g, b, a);
}

void HudRenderer::draw_textured_rect(
    HudTexSlot slot,
    f32 x, f32 y, f32 w, f32 h,
    f32 u0, f32 v0, f32 u1, f32 v1,
    f32 r, f32 g, f32 b, f32 a,
    bool additive
) {
    push_quad(slot, additive, x, y, w, h, u0, v0, u1, v1, r, g, b, a);
}

void HudRenderer::draw_text(f32 x, f32 y, f32 scale, std::string_view text, f32 r, f32 g, f32 b, f32 a) {
    const f32 inv_w = 1.0f / static_cast<f32>(atlas_.width);
    const f32 inv_h = 1.0f / static_cast<f32>(atlas_.height);
    const f32 cell_px = static_cast<f32>(kCellSize) * scale;
    const f32 advance = 11.5f * scale;
    const f32 line_advance = (static_cast<f32>(kCellSize) + 2.0f) * scale;

    f32 cur_x = x;
    f32 cur_y = y;
    for (char ch : text) {
        if (ch == '\r') continue;
        if (ch == '\n') {
            cur_x = x;
            cur_y += line_advance;
            continue;
        }
        if (ch == '\t') {
            const int col = (advance > 1e-4f) ? static_cast<int>((cur_x - x) / advance) : 0;
            const int spaces = 4 - (col % 4);
            cur_x += advance * static_cast<f32>(spaces);
            continue;
        }
        if (ch == ' ') {
            cur_x += advance;
            continue;
        }
        const int cell = ascii_to_cell(ch);
        if (cell > 0) {
            const u32 cx = (static_cast<u32>(cell) % kAtlasCols) * kAtlasCellPx;
            const u32 cy = (static_cast<u32>(cell) / kAtlasCols) * kAtlasCellPx;
            const f32 u0 = (static_cast<f32>(cx) + 0.5f) * inv_w;
            const f32 v0 = (static_cast<f32>(cy) + 0.5f) * inv_h;
            const f32 u1 = (static_cast<f32>(cx + kAtlasCellPx) - 0.5f) * inv_w;
            const f32 v1 = (static_cast<f32>(cy + kAtlasCellPx) - 0.5f) * inv_h;
            push_quad(HudTexSlot::Font, false, cur_x, cur_y, cell_px, cell_px, u0, v0, u1, v1, r, g, b, a);
        }
        cur_x += advance;
    }
}

void HudRenderer::draw_vgui_window(f32 x, f32 y, f32 w, f32 h, f32 ui_s, std::string_view title) {
    const auto& sc = scheme_;
    const f32 b = std::max(1.0f, 1.5f * ui_s);
    const f32 hdr_h = 30.0f * ui_s;

    // Main VGUI2 window fill
    draw_rect(x, y, w, h, sc.window_bg.r, sc.window_bg.g, sc.window_bg.b, sc.window_bg.a);
    // Title bar strip
    draw_rect(x + b, y + b, w - b * 2.0f, hdr_h, sc.title_bg.r, sc.title_bg.g, sc.title_bg.b, 0.98f);
    // Outer 1px raised VGUI2 bevel (bright top/left, dark bottom/right)
    draw_rect(x, y, w, b, sc.border_bright.r, sc.border_bright.g, sc.border_bright.b, 1.0f);
    draw_rect(x, y, b, h, sc.border_bright.r, sc.border_bright.g, sc.border_bright.b, 1.0f);
    draw_rect(x, y + h - b, w, b, sc.border_dark.r, sc.border_dark.g, sc.border_dark.b, 1.0f);
    draw_rect(x + w - b, y, b, h, sc.border_dark.r, sc.border_dark.g, sc.border_dark.b, 1.0f);
    // Title separator line
    draw_rect(x + b, y + hdr_h + b, w - b * 2.0f, b, sc.border_dark.r, sc.border_dark.g, sc.border_dark.b, 0.90f);

    if (!title.empty()) {
        draw_text(x + 12.0f * ui_s, y + 7.0f * ui_s, 0.92f * ui_s, title,
                  sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
    }
}

void HudRenderer::draw_vgui_panel(f32 x, f32 y, f32 w, f32 h, bool sunken) {
    const auto& sc = scheme_;
    const f32 b = 1.0f;
    draw_rect(x, y, w, h, sc.panel_bg.r, sc.panel_bg.g, sc.panel_bg.b, 0.95f);
    const auto& tl = sunken ? sc.border_dark : sc.border_bright;
    const auto& br = sunken ? sc.border_bright : sc.border_dark;
    draw_rect(x, y, w, b, tl.r, tl.g, tl.b, 1.0f);
    draw_rect(x, y, b, h, tl.r, tl.g, tl.b, 1.0f);
    draw_rect(x, y + h - b, w, b, br.r, br.g, br.b, 1.0f);
    draw_rect(x + w - b, y, b, h, br.r, br.g, br.b, 1.0f);
}

void HudRenderer::draw_vgui_button(f32 x, f32 y, f32 w, f32 h, f32 ui_s, std::string_view label, bool selected) {
    const auto& sc = scheme_;
    const f32 b = 1.0f;
    const auto& bg = selected ? sc.button_hover : sc.button_bg;
    draw_rect(x, y, w, h, bg.r, bg.g, bg.b, 0.96f);
    const auto& tl = selected ? sc.accent : sc.border_bright;
    const auto& br = sc.border_dark;
    draw_rect(x, y, w, b, tl.r, tl.g, tl.b, 1.0f);
    draw_rect(x, y, b, h, tl.r, tl.g, tl.b, 1.0f);
    draw_rect(x, y + h - b, w, b, br.r, br.g, br.b, 1.0f);
    draw_rect(x + w - b, y, b, h, br.r, br.g, br.b, 1.0f);

    const auto& tc = selected ? sc.accent : sc.text_normal;
    const f32 text_s = 0.86f * ui_s;
    const f32 char_adv = 11.5f * text_s;
    const f32 cell_extra = (static_cast<f32>(kCellSize) - 11.5f) * text_s;
    const f32 avail_w = std::max(char_adv, w - 20.0f * ui_s - cell_extra);
    const std::size_t max_chars = std::max<std::size_t>(1u, static_cast<std::size_t>(avail_w / char_adv));
    std::string clipped(label);
    if (clipped.size() > max_chars) {
        if (max_chars >= 4u) {
            clipped = clipped.substr(0, max_chars - 2u) + "..";
        } else {
            clipped.resize(max_chars);
        }
    }
    draw_text(x + 10.0f * ui_s, y + (h - 14.0f * ui_s) * 0.5f, text_s, clipped, tc.r, tc.g, tc.b, 1.0f);
}

bool HudRenderer::draw_hud_sprite(
    std::string_view name, f32 x, f32 y, f32 scale, f32 r, f32 g, f32 b, f32 a
) {
    const auto* e = find_hud_sprite(name);
    if (!e || e->width <= 0 || e->height <= 0) return false;
    draw_textured_rect(
        HudTexSlot::HudSprites,
        x, y,
        static_cast<f32>(e->width) * scale,
        static_cast<f32>(e->height) * scale,
        e->u0, e->v0, e->u1, e->v1,
        r, g, b, a,
        e->additive
    );
    return true;
}

void HudRenderer::draw_hud_number(int value, f32 x, f32 y, f32 scale, f32 r, f32 g, f32 b, f32 a) {
    const std::string digits = std::to_string(std::max(0, value));
    const auto* zero = find_hud_sprite("number_0");
    if (zero && zero->width > 0) {
        f32 cx = x;
        for (char c : digits) {
            if (c < '0' || c > '9') continue;
            char sname[16];
            std::snprintf(sname, sizeof(sname), "number_%c", c);
            const auto* d = find_hud_sprite(sname);
            if (d && d->width > 0) {
                draw_textured_rect(
                    HudTexSlot::HudSprites,
                    cx, y,
                    static_cast<f32>(d->width) * scale,
                    static_cast<f32>(d->height) * scale,
                    d->u0, d->v0, d->u1, d->v1,
                    r, g, b, a,
                    d->additive
                );
                cx += static_cast<f32>(d->width) * scale;
            }
        }
        return;
    }
    // Fallback crisp bitmap digits when sprites/hud.txt wasn't loaded
    draw_text(x, y + 3.0f * scale, 1.45f * scale, digits, r, g, b, a);
}

void HudRenderer::draw_crosshair(f32 r, f32 g, f32 b, f32 a) {
    const f32 cx = screen_w_ * 0.5f;
    const f32 cy = screen_h_ * 0.5f;
    const f32 s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.55f, 2.2f);
    const f32 arm = 7.0f * s;
    const f32 gap = 4.0f * s;
    const f32 thick = std::max(2.0f, 2.0f * s);

    draw_rect(cx - gap - arm, cy - thick * 0.5f, arm, thick, r, g, b, a);
    draw_rect(cx + gap,       cy - thick * 0.5f, arm, thick, r, g, b, a);
    draw_rect(cx - thick * 0.5f, cy - gap - arm, thick, arm, r, g, b, a);
    draw_rect(cx - thick * 0.5f, cy + gap,       thick, arm, r, g, b, a);
    draw_rect(cx - 1.0f, cy - 1.0f, 2.0f, 2.0f, r, g, b, a);
}

void HudRenderer::draw_cs_radar(const HudStatusState& state, f32 ui_s) {
    const f32 pad = 16.0f * ui_s;
    const f32 size = 128.0f * ui_s;
    const f32 cx = pad + size * 0.5f;
    const f32 cy = pad + size * 0.5f;
    const f32 rad = size * 0.46f;

    // Prefer authentic sprites/radar640.spr if loaded!
    if (const auto* rspr = find_hud_sprite("radar"); rspr && rspr->width > 0) {
        draw_textured_rect(
            HudTexSlot::HudSprites,
            pad, pad, size, size,
            rspr->u0, rspr->v0, rspr->u1, rspr->v1,
            0.70f, 1.00f, 0.72f, 0.85f,
            false
        );
    } else {
        // Authentic CS 1.6 translucent green circular radar disc approximation
        constexpr int kSteps = 10;
        for (int i = -kSteps; i <= kSteps; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(kSteps + 1);
            const f32 half_w = rad * std::sqrt(std::max(0.0f, 1.0f - t * t));
            const f32 band_h = (rad * 2.0f) / static_cast<f32>(kSteps * 2 + 1) + 1.0f;
            draw_rect(cx - half_w, cy + t * rad - band_h * 0.5f, half_w * 2.0f, band_h, 0.08f, 0.28f, 0.14f, 0.52f);
        }
        // Radar axes
        draw_rect(cx - rad, cy - 0.5f, rad * 2.0f, 1.0f, 0.45f, 0.88f, 0.52f, 0.55f);
        draw_rect(cx - 0.5f, cy - rad, 1.0f, rad * 2.0f, 0.45f, 0.88f, 0.52f, 0.55f);
    }

    // Center player blip (facing-up white marker) + North indicator rotated by player yaw
    draw_rect(cx - 3.0f * ui_s, cy - 3.0f * ui_s, 6.0f * ui_s, 6.0f * ui_s, 0.95f, 1.0f, 0.95f, 0.95f);
    const f32 nx = cx + std::sin(-state.player_yaw_rad) * (rad * 0.82f);
    const f32 ny = cy - std::cos(-state.player_yaw_rad) * (rad * 0.82f);
    draw_text(nx - 4.0f * ui_s, ny - 6.0f * ui_s, 0.58f * ui_s, "N", 0.75f, 1.0f, 0.78f, 0.90f);

    // Live CS 1.6 radar blips aligned with player yaw (yaw=0 faces +Y North, increases CW toward +X East)
    const f32 yaw_cos = std::cos(state.player_yaw_rad);
    const f32 yaw_sin = std::sin(state.player_yaw_rad);
    constexpr f32 kRadarRange = 1200.0f;
    const f32 max_r = rad * 0.90f;
    for (const auto& blip : state.radar_blips) {
        const f32 right = blip.rel_x * yaw_cos - blip.rel_y * yaw_sin;
        const f32 fwd   = blip.rel_x * yaw_sin + blip.rel_y * yaw_cos;
        f32 bx = (right / kRadarRange) * max_r;
        f32 by = (-fwd / kRadarRange) * max_r;
        const f32 dist = std::sqrt(bx * bx + by * by);
        if (dist > max_r && dist > 1e-4f) {
            const f32 clamp_s = max_r / dist;
            bx *= clamp_s;
            by *= clamp_s;
        }
        f32 br = 0.35f;
        f32 bg = 1.00f;
        f32 bb = 0.40f;
        f32 ba = 0.95f;
        f32 bsize = 5.0f * ui_s;
        if (blip.kind == 1u) {
            br = 1.00f;
            bg = 0.18f;
            bb = 0.15f;
            ba = 0.98f;
            bsize = 6.0f * ui_s;
        } else if (blip.kind == 2u) {
            br = 0.30f;
            bg = 0.78f;
            bb = 1.00f;
            ba = 0.95f;
        } else if (blip.kind == 3u) {
            br = 1.00f;
            bg = 0.45f;
            bb = 0.15f;
            ba = 0.96f;
        }
        const f32 px = cx + bx - bsize * 0.5f;
        const f32 py = cy + by - bsize * 0.5f;
        draw_rect(px - 1.0f, py - 1.0f, bsize + 2.0f, bsize + 2.0f, 0.02f, 0.04f, 0.02f, 0.75f);
        draw_rect(px, py, bsize, bsize, br, bg, bb, ba);
    }
}

void HudRenderer::draw_cs_objective_icons(const HudStatusState& state, f32 ui_s) {
    const auto& sc = scheme_;
    const f32 x = 22.0f * ui_s;
    f32 y = screen_h_ * 0.46f;
    const f32 step = 38.0f * ui_s;
    const f32 spr_s = 1.15f * ui_s;

    auto draw_fallback_badge = [&](std::string_view label, f32 r, f32 g, f32 b, f32 a) {
        const f32 text_s = 0.88f * ui_s;
        const f32 pad_x = 7.0f * ui_s;
        const f32 bw = static_cast<f32>(label.size()) * 11.5f * text_s + pad_x * 2.0f;
        const f32 bh = 26.0f * ui_s;
        draw_rect(x, y, bw, bh, 0.04f, 0.06f, 0.04f, 0.72f);
        draw_rect(x, y, 2.5f * ui_s, bh, r, g, b, a);
        draw_text(x + pad_x, y + 6.0f * ui_s, text_s, label, r, g, b, a);
    };

    if (state.in_buyzone) {
        constexpr f32 kGrnR = 0.25f;
        constexpr f32 kGrnG = 0.96f;
        constexpr f32 kGrnB = 0.32f;
        if (!draw_hud_sprite("buyzone", x, y, spr_s, kGrnR, kGrnG, kGrnB, 0.95f)) {
            draw_fallback_badge("BUY", kGrnR, kGrnG, kGrnB, 0.96f);
        }
        y += step;
    }

    if (state.has_c4) {
        f32 cr = sc.hud_primary.r;
        f32 cg = sc.hud_primary.g;
        f32 cb = sc.hud_primary.b;
        f32 ca = 0.95f;
        if (state.in_bomb_site) {
            const f32 pulse = 0.5f + 0.5f * std::sin(static_cast<f32>(frame_counter_) * 0.28f);
            cr = 1.00f;
            cg = 0.16f;
            cb = 0.14f;
            ca = 0.45f + 0.53f * pulse;
        }
        if (!draw_hud_sprite("c4", x, y, spr_s, cr, cg, cb, ca)) {
            draw_fallback_badge("C4", cr, cg, cb, ca);
        }
        y += step;
    }

    if (state.has_defuse_kit) {
        constexpr f32 kGrnR = 0.25f;
        constexpr f32 kGrnG = 0.96f;
        constexpr f32 kGrnB = 0.32f;
        if (!draw_hud_sprite("defuser", x, y, spr_s, kGrnR, kGrnG, kGrnB, 0.95f)) {
            draw_fallback_badge("KIT", kGrnR, kGrnG, kGrnB, 0.96f);
        }
        y += step;
    }

    if (state.hostages_remaining > 0 || state.hostages_rescued > 0) {
        const int rescued = std::max(0, state.hostages_rescued);
        const int total = std::max(0, state.hostages_remaining) + rescued;
        const std::string tag = "H: " + std::to_string(rescued) + "/" + std::to_string(total);
        draw_fallback_badge(tag, 0.35f, 0.82f, 1.00f, 0.92f);
    }
}

void HudRenderer::draw_action_progress_bar(const HudStatusState& state, f32 ui_s) {
    const auto& sc = scheme_;
    const f32 frac = std::clamp(state.action_progress, 0.0f, 1.0f);
    const f32 bar_w = std::min(280.0f * ui_s, screen_w_ * 0.45f);
    const f32 bar_h = 18.0f * ui_s;
    const f32 bar_x = (screen_w_ - bar_w) * 0.5f;
    const f32 bar_y = screen_h_ * 0.62f;

    bool is_defuse = false;
    if (!state.action_progress_label.empty()) {
        std::string upper = state.action_progress_label;
        for (char& ch : upper) {
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        is_defuse = (upper.find("DEFUS") != std::string::npos);
    }
    const f32 fill_r = is_defuse ? 0.30f : sc.hud_primary.r;
    const f32 fill_g = is_defuse ? 0.92f : sc.hud_primary.g;
    const f32 fill_b = is_defuse ? 0.38f : sc.hud_primary.b;

    if (!state.action_progress_label.empty()) {
        const f32 text_s = 0.86f * ui_s;
        const f32 text_w = static_cast<f32>(state.action_progress_label.size()) * 11.5f * text_s;
        const f32 text_x = (screen_w_ - text_w) * 0.5f;
        const f32 text_y = bar_y - 20.0f * ui_s;
        draw_text(text_x + 1.0f, text_y + 1.0f, text_s, state.action_progress_label, 0.0f, 0.0f, 0.0f, 0.85f);
        draw_text(text_x, text_y, text_s, state.action_progress_label, fill_r, fill_g, fill_b, 0.98f);
    }

    draw_vgui_panel(bar_x, bar_y, bar_w, bar_h, true);
    const f32 inset = std::max(2.0f, 2.0f * ui_s);
    const f32 inner_w = std::max(0.0f, (bar_w - inset * 2.0f) * frac);
    const f32 inner_h = std::max(1.0f, bar_h - inset * 2.0f);
    if (inner_w > 0.5f) {
        draw_rect(bar_x + inset, bar_y + inset, inner_w, inner_h, fill_r, fill_g, fill_b, 0.96f);
    }
}

void HudRenderer::draw_voice_indicators(const HudStatusState& state, f32 ui_s, f32 hud_y) {
    const auto& sc = scheme_;
    const f32 pad = 22.0f * ui_s;
    const f32 bw = std::min(248.0f * ui_s, screen_w_ * 0.36f);
    const f32 bh = 22.0f * ui_s;
    const f32 bx = screen_w_ - pad - bw;
    int ng_mode = std::clamp(state.net_graph_mode, 0, 3);
    if (ng_mode == 0 && state.show_net_graph) {
        ng_mode = 3;
    }
    f32 voice_offset = state.show_money ? 98.0f : 66.0f;
    if (ng_mode == 2) {
        voice_offset = state.show_money ? 236.0f : 206.0f;
    } else if (ng_mode == 1) {
        voice_offset = state.show_money ? 200.0f : 170.0f;
    } else if (ng_mode == 3) {
        voice_offset = state.show_money ? 156.0f : 126.0f;
    }
    f32 vy = hud_y - voice_offset * ui_s;
    const f32 text_s = 0.72f * ui_s;
    const f32 char_adv = 11.5f * text_s;
    const f32 avail_w = std::max(char_adv, bw - 18.0f * ui_s);
    const std::size_t max_chars = std::max<std::size_t>(1u, static_cast<std::size_t>(avail_w / char_adv));

    auto draw_badge = [&](std::string label, f32 ar, f32 ag, f32 ab, f32 tr, f32 tg, f32 tb) {
        if (label.size() > max_chars) {
            if (max_chars >= 4u) {
                label = label.substr(0, max_chars - 2u) + "..";
            } else {
                label.resize(max_chars);
            }
        }
        draw_vgui_panel(bx, vy, bw, bh, false);
        draw_rect(bx + 1.0f, vy + 1.0f, 3.0f * ui_s, bh - 2.0f, ar, ag, ab, 0.98f);
        draw_text(bx + 9.0f * ui_s, vy + 5.0f * ui_s, text_s, label, tr, tg, tb, 0.98f);
        vy -= (bh + 4.0f * ui_s);
    };

    if (state.voice_transmitting) {
        draw_badge("[MIC] TRANSMITTING", 0.35f, 0.98f, 0.42f, 0.42f, 1.00f, 0.48f);
    }

    const std::size_t max_speakers = std::min<std::size_t>(state.voice_speakers.size(), 6u);
    for (std::size_t i = 0; i < max_speakers; ++i) {
        draw_badge("[VOICE] " + state.voice_speakers[i],
                   sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b,
                   sc.text_bright.r, sc.text_bright.g, sc.text_bright.b);
    }
}

void HudRenderer::draw_cs_buy_menu_vgui(const HudStatusState& state, f32 ui_s) {
    const auto& sc = scheme_;
    const f32 win_w = std::min(760.0f * ui_s, screen_w_ * 0.88f);
    const f32 win_h = std::min(480.0f * ui_s, screen_h_ * 0.80f);
    const f32 wx = (screen_w_ - win_w) * 0.5f;
    const f32 wy = (screen_h_ - win_h) * 0.5f;

    const std::string title = state.buy_menu_title.empty() ? "BUY EQUIPMENT" : state.buy_menu_title;
    draw_vgui_window(wx, wy, win_w, win_h, ui_s, title);

    // Left column: numbered VGUI2 buy buttons (1..8 + 0 Cancel)
    const f32 left_x = wx + 18.0f * ui_s;
    const f32 left_y = wy + 46.0f * ui_s;
    const f32 left_w = win_w * 0.44f;
    const f32 row_h = 34.0f * ui_s;
    const std::size_t max_rows = std::min<std::size_t>(state.buy_menu_items.size(), 10u);
    for (std::size_t i = 0; i < max_rows; ++i) {
        const bool sel = (static_cast<int>(i) == state.buy_menu_selected);
        draw_vgui_button(left_x, left_y + static_cast<f32>(i) * (row_h + 4.0f * ui_s),
                         left_w, row_h, ui_s, state.buy_menu_items[i], sel);
    }

    // Right column: authentic CS 1.6 sunken weapon preview & specs panel
    const f32 right_x = left_x + left_w + 18.0f * ui_s;
    const f32 right_w = win_w - (right_x - wx) - 18.0f * ui_s;
    const f32 right_h = win_h - 92.0f * ui_s;
    draw_vgui_panel(right_x, left_y, right_w, right_h, true);

    const f32 img_h = right_h * 0.48f;
    if (has_preview_tex_) {
        draw_textured_rect(
            HudTexSlot::Preview,
            right_x + 12.0f * ui_s, left_y + 12.0f * ui_s,
            right_w - 24.0f * ui_s, img_h - 12.0f * ui_s,
            0.0f, 0.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 1.0f,
            false
        );
    } else {
        draw_rect(right_x + 12.0f * ui_s, left_y + 12.0f * ui_s,
                  right_w - 24.0f * ui_s, img_h - 12.0f * ui_s,
                  0.10f, 0.12f, 0.09f, 0.85f);
        draw_text(right_x + 24.0f * ui_s, left_y + img_h * 0.45f, 1.05f * ui_s,
                  state.buy_preview_name.empty() ? "COUNTER-STRIKE 1.6" : state.buy_preview_name,
                  sc.accent.r, sc.accent.g, sc.accent.b, 0.95f);
    }

    f32 sy = left_y + img_h + 14.0f * ui_s;
    const f32 lh = 22.0f * ui_s;
    if (!state.buy_preview_name.empty()) {
        draw_text(right_x + 14.0f * ui_s, sy, 0.96f * ui_s, state.buy_preview_name,
                  sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
        sy += lh + 4.0f * ui_s;
    }
    if (!state.buy_preview_price.empty()) {
        draw_text(right_x + 14.0f * ui_s, sy, 0.84f * ui_s, "PRICE:   " + state.buy_preview_price,
                  sc.hud_money.r, sc.hud_money.g, sc.hud_money.b, 0.98f);
        sy += lh;
    }
    if (!state.buy_preview_clip.empty()) {
        draw_text(right_x + 14.0f * ui_s, sy, 0.80f * ui_s, "CLIP:    " + state.buy_preview_clip,
                  sc.text_normal.r, sc.text_normal.g, sc.text_normal.b, 0.95f);
        sy += lh;
    }
    if (!state.buy_preview_caliber.empty()) {
        draw_text(right_x + 14.0f * ui_s, sy, 0.80f * ui_s, "CALIBER: " + state.buy_preview_caliber,
                  sc.text_normal.r, sc.text_normal.g, sc.text_normal.b, 0.95f);
        sy += lh;
    }
    if (!state.buy_preview_origin.empty()) {
        draw_text(right_x + 14.0f * ui_s, sy, 0.78f * ui_s, "ORIGIN:  " + state.buy_preview_origin,
                  sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.92f);
    }

    draw_text(wx + 18.0f * ui_s, wy + win_h - 28.0f * ui_s, 0.72f * ui_s,
              "1-8 SELECT  |  UP/DOWN + ENTER  |  0 / B / ESC CANCEL",
              sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
}

void HudRenderer::draw_cs_team_menu_vgui(const HudStatusState& state, f32 ui_s) {
    const auto& sc = scheme_;
    const f32 win_w = std::min(520.0f * ui_s, screen_w_ * 0.78f);
    const f32 win_h = 286.0f * ui_s;
    const f32 wx = (screen_w_ - win_w) * 0.5f;
    const f32 wy = (screen_h_ - win_h) * 0.5f;

    draw_vgui_window(wx, wy, win_w, win_h, ui_s, "SELECT TEAM");

    constexpr std::array<std::string_view, 4> kTeams = {
        "1. TERRORIST FORCE",
        "2. COUNTER-TERRORIST FORCE",
        "5. AUTO-ASSIGN",
        "6. SPECTATE"
    };
    for (std::size_t i = 0; i < kTeams.size(); ++i) {
        const bool sel = (static_cast<int>(i) == state.team_menu_selected);
        draw_vgui_button(wx + 20.0f * ui_s, wy + 52.0f * ui_s + static_cast<f32>(i) * 44.0f * ui_s,
                         win_w - 40.0f * ui_s, 36.0f * ui_s, ui_s, kTeams[i], sel);
    }
    draw_text(wx + 20.0f * ui_s, wy + win_h - 30.0f * ui_s, 0.72f * ui_s,
              "PRESS 1, 2, 5, 6 OR ENTER  |  M / ESC CANCEL",
              sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
}

void HudRenderer::draw_scoreboard_vgui(const HudStatusState& state, f32 ui_s) {
    const auto& sc = scheme_;
    const f32 sb_w = std::min(640.0f * ui_s, screen_w_ * 0.88f);
    const f32 row_h = 24.0f * ui_s;
    bool has_cs_spectators = false;
    if (state.is_cstrike) {
        for (const auto& e : state.scoreboard) {
            if (e.team == 3u || e.team == 0u) {
                has_cs_spectators = true;
                break;
            }
        }
    }
    const std::size_t extra_rows = state.is_cstrike
        ? (has_cs_spectators ? 5u : 4u)
        : (state.bounty_coalition_active ? 3u : 2u);
    const f32 raw_sb_h = (static_cast<f32>(state.scoreboard.size() + extra_rows) + 1.5f) * row_h + 26.0f * ui_s;
    const f32 max_sb_h = std::max(140.0f * ui_s, screen_h_ - 48.0f * ui_s);
    const f32 sb_h = std::min(raw_sb_h, max_sb_h);
    const f32 sx = (screen_w_ - sb_w) * 0.5f;
    const f32 sy = (screen_h_ - sb_h) * 0.5f;
    const f32 max_ry = sy + sb_h - 8.0f * ui_s;

    const std::string title = state.map_label.empty()
        ? (state.is_cstrike ? "COUNTER-STRIKE SCOREBOARD" : "HALF-LIFE DEATHMATCH SCOREBOARD")
        : ((state.is_cstrike ? "COUNTER-STRIKE  -  " : "HALF-LIFE DEATHMATCH  -  ") + state.map_label);
    draw_vgui_window(sx, sy, sb_w, sb_h, ui_s, title);

    f32 ry = sy + 40.0f * ui_s;
    if (!state.is_cstrike && state.bounty_coalition_active && ry + row_h <= max_ry) {
        draw_rect(sx + 10.0f * ui_s, ry - 2.0f * ui_s, sb_w - 20.0f * ui_s, row_h, 0.85f, 0.55f, 0.08f, 0.22f);
        draw_text(sx + 16.0f * ui_s, ry + 2.0f * ui_s, 0.74f * ui_s,
                  "BOUNTY COALITION ACTIVE  -  BOTS HUNTING TOP FRAGGER",
                  1.00f, 0.82f, 0.25f, 0.98f);
        ry += row_h;
    }
    draw_text(sx + 16.0f * ui_s, ry, 0.76f * ui_s, "PLAYER", sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
    draw_text(sx + sb_w - 220.0f * ui_s, ry, 0.76f * ui_s, "FRAGS", sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
    draw_text(sx + sb_w - 140.0f * ui_s, ry, 0.76f * ui_s, "DEATHS", sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
    draw_text(sx + sb_w - 64.0f * ui_s, ry, 0.76f * ui_s, "LATENCY", sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
    ry += row_h;

    const f32 row_text_s = 0.80f * ui_s;
    const f32 name_char_adv = 11.5f * row_text_s;
    const f32 name_cell_extra = (static_cast<f32>(kCellSize) - 11.5f) * row_text_s;
    const f32 name_avail_w = std::max(name_char_adv, (sb_w - 220.0f * ui_s) - 26.0f * ui_s - name_cell_extra);
    const std::size_t max_name_chars = std::max<std::size_t>(1u, static_cast<std::size_t>(name_avail_w / name_char_adv));

    auto draw_row = [&](const HudScoreEntry& e, f32 tr, f32 tg, f32 tb) {
        if (ry + row_h > max_ry) return;
        if (e.is_bounty_target) {
            draw_rect(sx + 10.0f * ui_s, ry - 2.0f * ui_s, sb_w - 20.0f * ui_s, row_h,
                      1.00f, 0.72f, 0.12f, 0.22f);
            draw_rect(sx + 10.0f * ui_s, ry - 2.0f * ui_s, 3.0f * ui_s, row_h,
                      1.00f, 0.82f, 0.18f, 0.95f);
        } else if (e.is_local) {
            draw_rect(sx + 10.0f * ui_s, ry - 2.0f * ui_s, sb_w - 20.0f * ui_s, row_h,
                      sc.accent.r, sc.accent.g, sc.accent.b, 0.18f);
        }
        std::string nm = e.name;
        if (e.is_bounty_target) nm += " [BOUNTY]";
        if (e.is_dead) nm += " (DEAD)";
        if (nm.size() > max_name_chars) {
            if (max_name_chars >= 4u) {
                nm = nm.substr(0, max_name_chars - 2u) + "..";
            } else {
                nm.resize(max_name_chars);
            }
        }
        const f32 nr = e.is_bounty_target ? 1.00f : tr;
        const f32 ng = e.is_bounty_target ? 0.86f : tg;
        const f32 nb = e.is_bounty_target ? 0.28f : tb;
        draw_text(sx + 16.0f * ui_s, ry + 2.0f * ui_s, row_text_s, nm, nr, ng, nb, 0.98f);
        draw_text(sx + sb_w - 210.0f * ui_s, ry + 2.0f * ui_s, row_text_s, std::to_string(e.frags), tr, tg, tb, 0.98f);
        draw_text(sx + sb_w - 130.0f * ui_s, ry + 2.0f * ui_s, row_text_s, std::to_string(e.deaths), tr, tg, tb, 0.98f);
        const std::string lat_str = e.is_bot ? "BOT" : std::to_string(e.ping_ms);
        draw_text(sx + sb_w - 60.0f * ui_s, ry + 2.0f * ui_s, row_text_s, lat_str,
                  e.is_bot ? sc.text_dim.r : tr, e.is_bot ? sc.text_dim.g : tg, e.is_bot ? sc.text_dim.b : tb, 0.98f);
        ry += row_h;
    };

    if (state.is_cstrike) {
        // Counter-Terrorists section (classic CS 1.6 light-blue #99CCFF)
        if (ry + row_h <= max_ry) {
            draw_rect(sx + 10.0f * ui_s, ry, sb_w - 20.0f * ui_s, 1.5f * ui_s, 0.60f, 0.80f, 1.0f, 0.85f);
            draw_text(sx + 16.0f * ui_s, ry + 4.0f * ui_s, row_text_s,
                      "COUNTER-TERRORISTS  (SCORE: " + std::to_string(state.cs_ct_score) + ")",
                      0.60f, 0.80f, 1.0f, 1.0f);
            ry += row_h;
        }
        for (const auto& e : state.scoreboard) {
            if (e.team == 2u) draw_row(e, 0.65f, 0.84f, 1.0f);
        }

        // Terrorists section (classic CS 1.6 red #FF4040)
        if (ry + row_h <= max_ry) {
            draw_rect(sx + 10.0f * ui_s, ry, sb_w - 20.0f * ui_s, 1.5f * ui_s, 1.0f, 0.32f, 0.30f, 0.85f);
            draw_text(sx + 16.0f * ui_s, ry + 4.0f * ui_s, row_text_s,
                      "TERRORISTS  (SCORE: " + std::to_string(state.cs_t_score) + ")",
                      1.0f, 0.36f, 0.34f, 1.0f);
            ry += row_h;
        }
        for (const auto& e : state.scoreboard) {
            if (e.team == 1u) draw_row(e, 1.0f, 0.44f, 0.42f);
        }

        // Spectators / Unassigned section
        if (has_cs_spectators) {
            if (ry + row_h <= max_ry) {
                draw_rect(sx + 10.0f * ui_s, ry, sb_w - 20.0f * ui_s, 1.5f * ui_s, 0.65f, 0.70f, 0.75f, 0.85f);
                draw_text(sx + 16.0f * ui_s, ry + 4.0f * ui_s, row_text_s,
                          "SPECTATORS",
                          0.72f, 0.76f, 0.80f, 1.0f);
                ry += row_h;
            }
            for (const auto& e : state.scoreboard) {
                if (e.team == 3u || e.team == 0u) draw_row(e, 0.72f, 0.76f, 0.80f);
            }
        }
        return;
    }

    for (const auto& e : state.scoreboard) {
        f32 tr = e.is_local ? sc.accent.r : sc.text_normal.r;
        f32 tg = e.is_local ? sc.accent.g : sc.text_normal.g;
        f32 tb = e.is_local ? sc.accent.b : sc.text_normal.b;
        if (e.team == 1u) { tr = 1.0f; tg = 0.42f; tb = 0.38f; }
        else if (e.team == 2u) { tr = 0.42f; tg = 0.76f; tb = 1.0f; }
        else if (e.team == 3u) { tr = 0.65f; tg = 0.70f; tb = 0.75f; }
        draw_row(e, tr, tg, tb);
    }
}

void HudRenderer::draw_goldsrc_hud(const HudStatusState& state) {
    const auto& sc = scheme_;
    const f32 kAmbR = sc.hud_primary.r;
    const f32 kAmbG = sc.hud_primary.g;
    const f32 kAmbB = sc.hud_primary.b;
    const f32 kRedR = sc.hud_critical.r;
    const f32 kRedG = sc.hud_critical.g;
    const f32 kRedB = sc.hud_critical.b;

    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 2.0f);
    const bool hide_alive_hud = state.is_dead || state.mp_spectating;

    auto measure_hud_number_w = [&](int value, f32 scale) noexcept -> f32 {
        const std::string digits = std::to_string(std::max(0, value));
        const auto* zero = find_hud_sprite("number_0");
        if (zero && zero->width > 0) {
            f32 total_w = 0.0f;
            for (char c : digits) {
                if (c < '0' || c > '9') continue;
                char sname[16];
                std::snprintf(sname, sizeof(sname), "number_%c", c);
                const auto* d = find_hud_sprite(sname);
                if (d && d->width > 0) {
                    total_w += static_cast<f32>(d->width) * scale;
                }
            }
            return total_w;
        }
        const f32 ts = 1.45f * scale;
        const f32 adv = 11.5f * ts;
        const f32 extra = (static_cast<f32>(kCellSize) - 11.5f) * ts;
        return static_cast<f32>(digits.size()) * adv + extra;
    };

    // Muzzle flash is rendered via 3D dynamic lighting (no 2D HUD square overlay).

    // Authentic Sniper Scope Overlay (AWP / Scout / G3SG1 / Crossbow)
    if (state.is_scoped && !hide_alive_hud) {
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        const f32 scope_r = std::min(screen_w_, screen_h_) * 0.46f;
        // Black side bars outside the circular scope field
        if (cx > scope_r) {
            draw_rect(0.0f, 0.0f, cx - scope_r, screen_h_, 0.0f, 0.0f, 0.0f, 0.98f);
            draw_rect(cx + scope_r, 0.0f, screen_w_ - (cx + scope_r), screen_h_, 0.0f, 0.0f, 0.0f, 0.98f);
        }
        if (cy > scope_r) {
            draw_rect(0.0f, 0.0f, screen_w_, cy - scope_r, 0.0f, 0.0f, 0.0f, 0.98f);
            draw_rect(0.0f, cy + scope_r, screen_w_, screen_h_ - (cy + scope_r), 0.0f, 0.0f, 0.0f, 0.98f);
        }
        // Thin authentic black sniper crosshair + mil-dots
        const f32 thick = std::max(1.5f, 1.6f * ui_s);
        draw_rect(0.0f, cy - thick * 0.5f, screen_w_, thick, 0.01f, 0.01f, 0.01f, 0.94f);
        draw_rect(cx - thick * 0.5f, 0.0f, thick, screen_h_, 0.01f, 0.01f, 0.01f, 0.94f);
        for (int t = -3; t <= 3; ++t) {
            if (t == 0) continue;
            const f32 off = static_cast<f32>(t) * 28.0f * ui_s;
            draw_rect(cx + off - 1.0f, cy - 5.0f * ui_s, 2.0f, 10.0f * ui_s, 0.01f, 0.01f, 0.01f, 0.90f);
            draw_rect(cx - 5.0f * ui_s, cy + off - 1.0f, 10.0f * ui_s, 2.0f, 0.01f, 0.01f, 0.01f, 0.90f);
        }
        draw_rect(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f, 1.0f, 0.20f, 0.12f, 0.95f);
    } else if (state.show_crosshair && !hide_alive_hud) {
        if (state.crosshair_green || state.crosshair_gap_px > 4.5f) {
            const f32 cr = state.crosshair_green ? 0.25f : kAmbR;
            const f32 cg = state.crosshair_green ? 0.96f : kAmbG;
            const f32 cb = state.crosshair_green ? 0.30f : kAmbB;
            const f32 cx = screen_w_ * 0.5f;
            const f32 cy = screen_h_ * 0.5f;
            const f32 gap = std::clamp(state.crosshair_gap_px, 2.0f, 36.0f) * ui_s;
            const f32 len = 8.0f * ui_s;
            const f32 th = std::max(2.0f, 2.0f * ui_s);
            draw_rect(cx - gap - len, cy - th * 0.5f, len, th, cr, cg, cb, 0.90f);
            draw_rect(cx + gap,       cy - th * 0.5f, len, th, cr, cg, cb, 0.90f);
            draw_rect(cx - th * 0.5f, cy - gap - len, th, len, cr, cg, cb, 0.90f);
            draw_rect(cx - th * 0.5f, cy + gap,       th, len, cr, cg, cb, 0.90f);
        } else {
            draw_crosshair(kAmbR, kAmbG, kAmbB, 0.85f);
        }
    }

    // Authentic Counter-Strike 1.6 Top-Left Radar & Left-Edge Objective Icons
    if (!hide_alive_hud) {
        if (state.is_cstrike) {
            draw_cs_radar(state, ui_s);
        }
        draw_cs_objective_icons(state, ui_s);
    }

    // Bottom HUD (Original Half-Life 1 & Counter-Strike 1.6 sprite-driven digits & icons!)
    const f32 pad = 22.0f * ui_s;
    const f32 hud_y = screen_h_ - pad - 34.0f * ui_s;
    const f32 spr_s = 1.15f * ui_s;

    if (!hide_alive_hud) {
        const bool low_hp = state.health <= 25;
        const f32 hp_r = low_hp ? kRedR : kAmbR;
        const f32 hp_g = low_hp ? kRedG : kAmbG;
        const f32 hp_b = low_hp ? kRedB : kAmbB;

        // Health: real `cross` sprite from 640hud7.spr + `number_0..9` sprites!
        if (!draw_hud_sprite("cross", pad, hud_y, spr_s, hp_r, hp_g, hp_b, 0.95f)) {
            draw_text(pad, hud_y + 3.0f * ui_s, 1.45f * ui_s, "+", hp_r, hp_g, hp_b, 0.95f);
        }
        draw_hud_number(state.health, pad + 34.0f * ui_s, hud_y, spr_s, hp_r, hp_g, hp_b, 0.95f);

        // Armor / HEV Suit: real `suit_full` / `suit_empty` / `suithelmet_full` sprite + `number_0..9`!
        const f32 suit_x = pad + 152.0f * ui_s;
        const char* suit_spr = (state.is_cstrike && state.has_helmet)
            ? "suithelmet_full"
            : (state.suit > 0 ? "suit_full" : "suit_empty");
        if (!draw_hud_sprite(suit_spr, suit_x, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.92f)) {
            if (!draw_hud_sprite("suit_empty", suit_x, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.92f)) {
                draw_text(suit_x, hud_y + 5.0f * ui_s, 1.05f * ui_s,
                          state.is_cstrike ? (state.has_helmet ? "K+H" : "KEV") : "HEV",
                          kAmbR, kAmbG, kAmbB, 0.90f);
            }
        }
        draw_hud_number(state.suit, suit_x + 42.0f * ui_s, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.92f);

        // CS 1.6 Bottom-Center Round Timer (`stopwatch` sprite + MM:SS)
        if (state.is_cstrike) {
            const int sec = std::max(0, state.cs_round_time_s);
            char tbuf[16];
            std::snprintf(tbuf, sizeof(tbuf), "%d:%02d", sec / 60, sec % 60);
            const f32 tx = screen_w_ * 0.5f - 48.0f * ui_s;
            const f32 tr = state.cs_bomb_planted ? kRedR : kAmbR;
            const f32 tg = state.cs_bomb_planted ? kRedG : kAmbG;
            const f32 tb = state.cs_bomb_planted ? kRedB : kAmbB;
            if (!draw_hud_sprite(state.cs_bomb_planted ? "c4" : "stopwatch", tx - 28.0f * ui_s, hud_y + 2.0f * ui_s, spr_s, tr, tg, tb, 0.95f)) {
                draw_text(tx - 30.0f * ui_s, hud_y + 6.0f * ui_s, 0.90f * ui_s,
                          state.cs_bomb_planted ? "C4" : "T", tr, tg, tb, 0.95f);
            }
            draw_text(tx + 4.0f * ui_s, hud_y + 4.0f * ui_s, 1.35f * ui_s, tbuf, tr, tg, tb, 0.95f);
        }

        // Bottom-Right Ammo Counter (right-aligned so large reserve/clip digits never clip off-screen)
        const f32 ammo_right = screen_w_ - pad;
        if (!state.is_melee) {
            if (state.is_reloading) {
                const f32 reload_s = 1.00f * ui_s;
                const f32 reload_w = 9.0f * 11.5f * reload_s + (static_cast<f32>(kCellSize) - 11.5f) * reload_s;
                draw_text(ammo_right - reload_w, hud_y + 6.0f * ui_s, reload_s,
                          "RELOADING", kAmbR, kAmbG, kAmbB, 0.92f);
            } else if (!state.has_clip) {
                const bool low = (state.ammo_reserve == 0);
                const f32 res_w = measure_hud_number_w(state.ammo_reserve, spr_s);
                draw_hud_number(state.ammo_reserve, ammo_right - res_w, hud_y, spr_s,
                                low ? kRedR : kAmbR, low ? kRedG : kAmbG, low ? kRedB : kAmbB, 0.95f);
            } else {
                const bool low = (state.ammo_clip == 0);
                const f32 res_w = measure_hud_number_w(state.ammo_reserve, spr_s);
                const f32 res_x = ammo_right - res_w;
                const f32 div_x = res_x - 12.0f * ui_s;
                const f32 clip_w = measure_hud_number_w(state.ammo_clip, spr_s);
                const f32 clip_x = div_x - 10.0f * ui_s - clip_w;
                draw_hud_number(state.ammo_clip, clip_x, hud_y, spr_s,
                                low ? kRedR : kAmbR, low ? kRedG : kAmbG, low ? kRedB : kAmbB, 0.95f);
                draw_rect(div_x, hud_y + 4.0f * ui_s, 2.0f * ui_s, 24.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.55f);
                draw_hud_number(state.ammo_reserve, res_x, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.90f);
                if (state.secondary_ammo >= 0) {
                    const std::string g_str = "G:" + std::to_string(state.secondary_ammo);
                    const f32 gs = 0.90f * ui_s;
                    const f32 g_w = static_cast<f32>(g_str.size()) * 11.5f * gs + (static_cast<f32>(kCellSize) - 11.5f) * gs;
                    draw_text(clip_x - 16.0f * ui_s - g_w, hud_y + 8.0f * ui_s, gs,
                              g_str, kAmbR, kAmbG, kAmbB, 0.92f);
                }
            }
        } else {
            const f32 ws = 0.95f * ui_s;
            const f32 ww = static_cast<f32>(state.weapon_name.size()) * 11.5f * ws + (static_cast<f32>(kCellSize) - 11.5f) * ws;
            draw_text(ammo_right - ww, hud_y + 6.0f * ui_s, ws,
                      state.weapon_name, kAmbR, kAmbG, kAmbB, 0.85f);
        }

        // CS 1.6 Green `$` Cash directly above bottom-right ammo (right-aligned so $16000 never clips!)
        if (state.show_money) {
            const f32 my = hud_y - 38.0f * ui_s;
            const auto& mc = sc.hud_money;
            const f32 num_w = measure_hud_number_w(state.money_amount, spr_s);
            const auto* dollar_spr = find_hud_sprite("dollar");
            const f32 sym_w = (dollar_spr && dollar_spr->width > 0)
                ? (static_cast<f32>(dollar_spr->width) * spr_s + 4.0f * ui_s)
                : (20.0f * ui_s);
            const f32 num_x = ammo_right - num_w;
            const f32 mx = num_x - sym_w;
            if (!draw_hud_sprite("dollar", mx, my, spr_s, mc.r, mc.g, mc.b, 0.95f)) {
                draw_text(mx, my + 3.0f * ui_s, 1.35f * ui_s, "$", mc.r, mc.g, mc.b, 0.95f);
            }
            draw_hud_number(state.money_amount, num_x, my, spr_s, mc.r, mc.g, mc.b, 0.95f);
        }

        if (!state.weapon_mode_tag.empty()) {
            const f32 ty = hud_y - (state.show_money ? 68.0f : 32.0f) * ui_s;
            draw_text(ammo_right - 126.0f * ui_s, ty, 0.78f * ui_s, state.weapon_mode_tag, kAmbR, kAmbG, kAmbB, 0.92f);
        }

        if (state.charge_ratio > 0.01f) {
            const f32 cw = 160.0f * ui_s * std::clamp(state.charge_ratio, 0.0f, 1.0f);
            draw_rect(ammo_right - 166.0f * ui_s, hud_y - 12.0f * ui_s, 160.0f * ui_s, 5.0f * ui_s, 0.05f, 0.06f, 0.08f, 0.70f);
            draw_rect(ammo_right - 166.0f * ui_s, hud_y - 12.0f * ui_s, cw, 5.0f * ui_s, 1.0f, 0.85f, 0.20f, 0.95f);
        }
    }

    // Authentic GoldSrc 1..5 Multi-Weapon Bucket Selector (supports multiple weapons per slot key 1..5!)
    f32 weapon_hud_bottom_y = 0.0f;
    bool has_bucket_items = false;
    for (const auto& bk : state.weapon_buckets) {
        if (!bk.empty()) { has_bucket_items = true; break; }
    }
    if (!hide_alive_hud && has_bucket_items) {
        const f32 active_w = 156.0f * ui_s;
        const f32 compact_w = 38.0f * ui_s;
        const f32 gap_w = 6.0f * ui_s;
        f32 total_w = 0.0f;
        for (std::size_t b = 0; b < 5u; ++b) {
            const bool is_act = (static_cast<int>(b) == state.active_weapon_bucket);
            total_w += (is_act ? active_w : compact_w) + (b + 1u < 5u ? gap_w : 0.0f);
        }
        f32 ix = (screen_w_ - total_w) * 0.5f;
        const f32 sy = state.is_multiplayer ? 46.0f * ui_s : 14.0f * ui_s;
        const f32 hdr_h = 22.0f * ui_s;
        for (std::size_t b = 0; b < 5u; ++b) {
            const auto& items = state.weapon_buckets[b];
            const bool is_act = (static_cast<int>(b) == state.active_weapon_bucket);
            const bool has_any = !items.empty();
            const f32 bw = is_act ? active_w : compact_w;
            const std::string bucket_spr = "bucket" + std::to_string(b + 1u);

            draw_rect(ix, sy, bw, hdr_h, 0.02f, 0.025f, 0.02f, is_act ? 0.72f : (has_any ? 0.44f : 0.22f));
            draw_rect(ix, sy, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, is_act ? 0.94f : (has_any ? 0.48f : 0.18f));
            draw_rect(ix, sy + hdr_h - 1.2f * ui_s, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, is_act ? 0.94f : (has_any ? 0.48f : 0.18f));
            if (const auto* bspr = find_hud_sprite(bucket_spr)) {
                const f32 bsc = (hdr_h - 4.0f * ui_s) / std::max<f32>(1.0f, static_cast<f32>(bspr->height));
                draw_hud_sprite(bucket_spr, ix + 5.0f * ui_s, sy + 2.0f * ui_s, bsc,
                                kAmbR, kAmbG, kAmbB, is_act ? 0.98f : (has_any ? 0.65f : 0.25f));
            } else {
                draw_text(ix + 8.0f * ui_s, sy + 4.5f * ui_s, 0.70f * ui_s,
                          std::to_string(b + 1u), kAmbR, kAmbG, kAmbB, is_act ? 0.98f : (has_any ? 0.72f : 0.28f));
            }
            // Show small item-count pips on buckets holding multiple weapons
            if (items.size() > 1u) {
                const std::string cnt = "x" + std::to_string(items.size());
                draw_text(ix + bw - 18.0f * ui_s, sy + 6.0f * ui_s, 0.50f * ui_s,
                          cnt, kAmbR, kAmbG, kAmbB, is_act ? 0.90f : 0.62f);
            }

            if (is_act && has_any) {
                f32 card_y = sy + hdr_h + 3.0f * ui_s;
                const f32 card_h = 44.0f * ui_s;
                for (const auto& item : items) {
                    const f32 bg_a = item.active ? 0.72f : 0.44f;
                    const f32 bd_a = item.active ? 0.94f : 0.36f;
                    const f32 fg_a = item.active ? 0.98f : 0.58f;
                    draw_rect(ix, card_y, bw, card_h, 0.02f, 0.025f, 0.02f, bg_a);
                    draw_rect(ix, card_y, bw, 1.4f * ui_s, kAmbR, kAmbG, kAmbB, bd_a);
                    draw_rect(ix, card_y + card_h - 1.4f * ui_s, bw, 1.4f * ui_s, kAmbR, kAmbG, kAmbB, bd_a);
                    draw_rect(ix, card_y, 1.4f * ui_s, card_h, kAmbR, kAmbG, kAmbB, bd_a);
                    draw_rect(ix + bw - 1.4f * ui_s, card_y, 1.4f * ui_s, card_h, kAmbR, kAmbG, kAmbB, bd_a);

                    const f32 ammo_r = std::clamp(item.ammo_ratio, 0.0f, 1.0f);
                    draw_rect(ix + 5.0f * ui_s, card_y + 4.0f * ui_s, (bw - 10.0f * ui_s) * ammo_r, 2.8f * ui_s,
                              ammo_r > 0.25f ? 0.22f : kRedR, ammo_r > 0.25f ? 0.86f : kRedG, ammo_r > 0.25f ? 0.30f : kRedB,
                              item.active ? 0.92f : 0.52f);

                    bool drew_sprite = false;
                    if (!item.sprite.empty()) {
                        if (const auto* wspr = find_hud_sprite(item.sprite)) {
                            const f32 max_w = bw - 14.0f * ui_s;
                            const f32 max_h = card_h - 14.0f * ui_s;
                            const f32 scale = std::min(max_w / std::max<f32>(1.0f, static_cast<f32>(wspr->width)),
                                                       max_h / std::max<f32>(1.0f, static_cast<f32>(wspr->height)));
                            const f32 sw = static_cast<f32>(wspr->width) * scale;
                            const f32 sh = static_cast<f32>(wspr->height) * scale;
                            draw_hud_sprite(item.sprite, ix + (bw - sw) * 0.5f, card_y + 8.0f * ui_s + (max_h - sh) * 0.5f,
                                            scale, kAmbR, kAmbG, kAmbB, fg_a);
                            drew_sprite = true;
                        }
                    }
                    if (!drew_sprite) {
                        const f32 ts = 0.58f * ui_s;
                        std::string label = item.label;
                        if (label.size() > 14u) label = label.substr(0, 12u) + "..";
                        draw_text(ix + 7.0f * ui_s, card_y + 17.0f * ui_s, ts, label, kAmbR, kAmbG, kAmbB, fg_a);
                    }
                    card_y += card_h + 3.0f * ui_s;
                }
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, card_y);
            } else {
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, sy + hdr_h);
            }
            ix += bw + gap_w;
        }
    } else if (!hide_alive_hud && !state.weapon_slots_bar.empty()) {
        const std::size_t n = std::min<std::size_t>(state.weapon_slots_bar.size(), 5u);
        const f32 active_w = 152.0f * ui_s;
        const f32 compact_w = 34.0f * ui_s;
        const f32 gap_w = 6.0f * ui_s;
        f32 total_w = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            const bool active = (static_cast<int>(i) == state.active_slot_bar_index);
            total_w += (active ? active_w : compact_w) + (i + 1 < n ? gap_w : 0.0f);
        }
        f32 ix = (screen_w_ - total_w) * 0.5f;
        const f32 sy = state.is_multiplayer ? 46.0f * ui_s : 14.0f * ui_s;
        const f32 hdr_h = 22.0f * ui_s;
        for (std::size_t i = 0; i < n; ++i) {
            const bool active = (static_cast<int>(i) == state.active_slot_bar_index);
            const f32 bw = active ? active_w : compact_w;
            const std::string bucket_spr = "bucket" + std::to_string(i + 1u);
            // Slot number header box (authentic GoldSrc bucket1..5)
            draw_rect(ix, sy, bw, hdr_h, 0.02f, 0.025f, 0.02f, active ? 0.68f : 0.38f);
            draw_rect(ix, sy, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, active ? 0.92f : 0.35f);
            draw_rect(ix, sy + hdr_h - 1.2f * ui_s, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, active ? 0.92f : 0.35f);
            if (const auto* bspr = find_hud_sprite(bucket_spr)) {
                const f32 bsc = (hdr_h - 4.0f * ui_s) / std::max<f32>(1.0f, static_cast<f32>(bspr->height));
                draw_hud_sprite(bucket_spr, ix + 5.0f * ui_s, sy + 2.0f * ui_s, bsc,
                                kAmbR, kAmbG, kAmbB, active ? 0.98f : 0.55f);
            } else {
                draw_text(ix + 8.0f * ui_s, sy + 4.5f * ui_s, 0.70f * ui_s,
                          std::to_string(i + 1u), kAmbR, kAmbG, kAmbB, active ? 0.98f : 0.60f);
            }

            if (active) {
                const f32 card_y = sy + hdr_h + 3.0f * ui_s;
                const f32 card_h = 46.0f * ui_s;
                draw_rect(ix, card_y, bw, card_h, 0.02f, 0.025f, 0.02f, 0.66f);
                draw_rect(ix, card_y, bw, 1.5f * ui_s, kAmbR, kAmbG, kAmbB, 0.88f);
                draw_rect(ix, card_y + card_h - 1.5f * ui_s, bw, 1.5f * ui_s, kAmbR, kAmbG, kAmbB, 0.88f);
                draw_rect(ix, card_y, 1.5f * ui_s, card_h, kAmbR, kAmbG, kAmbB, 0.88f);
                draw_rect(ix + bw - 1.5f * ui_s, card_y, 1.5f * ui_s, card_h, kAmbR, kAmbG, kAmbB, 0.88f);

                // Ammo bar along top of active weapon bucket
                const f32 ammo_r = (i < state.weapon_slots_ammo_ratio.size())
                    ? std::clamp(state.weapon_slots_ammo_ratio[i], 0.0f, 1.0f) : 1.0f;
                draw_rect(ix + 5.0f * ui_s, card_y + 4.0f * ui_s, (bw - 10.0f * ui_s) * ammo_r, 3.0f * ui_s,
                          ammo_r > 0.25f ? 0.22f : kRedR, ammo_r > 0.25f ? 0.86f : kRedG, ammo_r > 0.25f ? 0.30f : kRedB, 0.90f);

                // Draw authentic original 640hud*.spr weapon sprite if available!
                bool drew_sprite = false;
                if (i < state.weapon_slots_sprites.size() && !state.weapon_slots_sprites[i].empty()) {
                    if (const auto* wspr = find_hud_sprite(state.weapon_slots_sprites[i])) {
                        const f32 max_w = bw - 14.0f * ui_s;
                        const f32 max_h = card_h - 14.0f * ui_s;
                        const f32 scale = std::min(max_w / std::max<f32>(1.0f, static_cast<f32>(wspr->width)),
                                                   max_h / std::max<f32>(1.0f, static_cast<f32>(wspr->height)));
                        const f32 sw = static_cast<f32>(wspr->width) * scale;
                        const f32 sh = static_cast<f32>(wspr->height) * scale;
                        draw_hud_sprite(state.weapon_slots_sprites[i], ix + (bw - sw) * 0.5f, card_y + 8.0f * ui_s + (max_h - sh) * 0.5f,
                                        scale, kAmbR, kAmbG, kAmbB, 0.96f);
                        drew_sprite = true;
                    }
                }
                if (!drew_sprite) {
                    const f32 ts = 0.62f * ui_s;
                    std::string label = state.weapon_slots_bar[i];
                    if (label.size() > 14u) label = label.substr(0, 12u) + "..";
                    draw_text(ix + 7.0f * ui_s, card_y + 18.0f * ui_s, ts, label, kAmbR, kAmbG, kAmbB, 0.98f);
                }
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, card_y + card_h + 3.0f * ui_s);
            } else {
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, sy + hdr_h);
            }
            ix += bw + gap_w;
        }
    }

    if (state.mp_spectating) {
        const f32 top_h = 46.0f * ui_s;
        const f32 bot_h = 44.0f * ui_s;
        const f32 top_y = state.is_multiplayer ? (pad + 26.0f * ui_s) : 0.0f;
        const f32 bot_y = screen_h_ - bot_h;
        // Authentic CS 1.6 top & bottom black spectator letterbox bars
        draw_rect(0.0f, top_y, screen_w_, top_h, 0.02f, 0.025f, 0.03f, 0.86f);
        draw_rect(0.0f, top_y + top_h - 1.5f * ui_s, screen_w_, 1.5f * ui_s, sc.accent.r, sc.accent.g, sc.accent.b, 0.75f);

        const std::string mode_lbl = state.spectator_mode_label.empty() ? "FREE LOOK" : state.spectator_mode_label;
        const std::string top_left = std::string(state.is_cstrike ? "CS 1.6 SPECTATOR  -  " : "SPECTATOR  -  ") + mode_lbl;
        draw_text(pad, top_y + 14.0f * ui_s, 0.86f * ui_s, top_left, kAmbR, kAmbG, kAmbB, 0.98f);

        if (state.is_cstrike) {
            const std::string score_str = "CT " + std::to_string(state.cs_ct_score) + "  :  " + std::to_string(state.cs_t_score) + " T";
            const f32 sw = static_cast<f32>(score_str.size()) * 11.5f * (0.86f * ui_s);
            draw_text(screen_w_ - pad - sw - 8.0f * ui_s, top_y + 14.0f * ui_s, 0.86f * ui_s, score_str,
                      0.90f, 0.94f, 0.98f, 0.96f);
        }

        draw_rect(0.0f, bot_y, screen_w_, bot_h, 0.02f, 0.025f, 0.03f, 0.86f);
        draw_rect(0.0f, bot_y, screen_w_, 1.5f * ui_s, sc.accent.r, sc.accent.g, sc.accent.b, 0.75f);

        std::string target_line = state.spectator_target_name.empty()
            ? "FREE CAMERA"
            : (state.spectator_target_name + "  (" + std::to_string(state.spectator_target_hp) + " HP)");
        const f32 tr = (state.spectator_target_team == 1u) ? 1.0f : (state.spectator_target_team == 2u ? 0.55f : kAmbR);
        const f32 tg = (state.spectator_target_team == 1u) ? 0.42f : (state.spectator_target_team == 2u ? 0.78f : kAmbG);
        const f32 tb = (state.spectator_target_team == 1u) ? 0.36f : (state.spectator_target_team == 2u ? 1.0f : kAmbB);
        draw_text(pad, bot_y + 7.0f * ui_s, 0.88f * ui_s, target_line, tr, tg, tb, 0.98f);
        draw_text(pad, bot_y + 25.0f * ui_s, 0.64f * ui_s,
                  "[LMB/RMB] NEXT/PREV PLAYER   |   [SPACE] CAMERA MODE   |   [M] JOIN TEAM",
                  0.76f, 0.80f, 0.84f, 0.90f);
    } else if (state.is_dead) {
        const std::string_view dead_msg = state.is_cstrike
            ? "DEAD - WAITING FOR NEXT ROUND"
            : "DEAD - TAP JUMP TO RESPAWN";
        const f32 text_s = 1.05f * ui_s;
        const f32 text_w = static_cast<f32>(dead_msg.size()) * 11.5f * text_s +
                           (static_cast<f32>(kCellSize) - 11.5f) * text_s;
        const f32 dw = std::min(std::max(360.0f * ui_s, text_w + 44.0f * ui_s), screen_w_ * 0.90f);
        const f32 dh = 54.0f * ui_s;
        const f32 dx = (screen_w_ - dw) * 0.5f;
        const f32 dy = screen_h_ * 0.44f;
        draw_rect(dx, dy, dw, dh, 0.16f, 0.02f, 0.02f, 0.80f);
        draw_rect(dx, dy, dw, 2.0f * ui_s, kRedR, kRedG, kRedB, 0.95f);
        draw_text((screen_w_ - text_w) * 0.5f, dy + 16.0f * ui_s, text_s,
                  dead_msg, 1.0f, 0.85f, 0.85f, 0.98f);
    } else if (state.action_progress > 0.005f) {
        draw_action_progress_bar(state, ui_s);
    } else if (state.show_use_prompt) {
        const f32 pw = 132.0f * ui_s;
        const f32 ph = 30.0f * ui_s;
        const f32 px = (screen_w_ - pw) * 0.5f;
        const f32 py = screen_h_ * 0.64f;
        draw_rect(px, py, pw, ph, 0.04f, 0.08f, 0.05f, 0.72f);
        draw_text(px + 18.0f * ui_s, py + 7.0f * ui_s, 1.00f * ui_s, "[E] USE", kAmbR, kAmbG, kAmbB, 0.98f);
    } else if (state.on_ladder) {
        draw_text(screen_w_ * 0.5f - 46.0f * ui_s, screen_h_ * 0.64f, 0.95f * ui_s, "LADDER", kAmbR, kAmbG, kAmbB, 0.85f);
    } else if (state.water_level >= 2) {
        draw_text(screen_w_ * 0.5f - 54.0f * ui_s, screen_h_ * 0.64f, 0.95f * ui_s, "SWIMMING", 0.35f, 0.82f, 1.0f, 0.88f);
    }

    if (state.hitmarker_alpha > 0.02f) {
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        const f32 a = std::clamp(state.hitmarker_alpha, 0.0f, 1.0f);
        const f32 hr = 1.0f;
        const f32 hg = state.hitmarker_kill ? 0.22f : 0.96f;
        const f32 hb = state.hitmarker_kill ? 0.22f : 0.96f;
        const f32 thick = 2.0f * ui_s;
        const f32 gap = 6.0f * ui_s;
        const f32 seg = 7.0f * ui_s;
        for (int k = 0; k < 4; ++k) {
            const f32 sx = (k & 1) ? 1.0f : -1.0f;
            const f32 sy = (k & 2) ? 1.0f : -1.0f;
            for (int step = 0; step < 3; ++step) {
                const f32 off = gap + static_cast<f32>(step) * (seg * 0.35f);
                draw_rect(cx + sx * off - thick * 0.5f, cy + sy * off - thick * 0.5f, thick, thick, hr, hg, hb, a);
            }
        }
    }

    if (state.is_multiplayer) {
        const int mins = std::max(0, state.mp_time_remaining_s) / 60;
        const int secs = std::max(0, state.mp_time_remaining_s) % 60;
        const std::string time_str = std::to_string(mins) + ":" + (secs < 10 ? "0" : "") + std::to_string(secs);
        std::string hdr = state.mp_mode_label.empty() ? "DM" : state.mp_mode_label;
        hdr += "  " + time_str;
        if (state.mp_mode_label == "TDM") {
            hdr += "  RED " + std::to_string(state.mp_red_score) + " - " + std::to_string(state.mp_blue_score) + " BLU";
        } else if (state.mp_frag_limit > 0 && state.mp_mode_label != "CO-OP") {
            hdr += "  LIM:" + std::to_string(state.mp_frag_limit);
        }
        const f32 top_w = std::min(380.0f * ui_s, screen_w_ * 0.6f);
        const f32 top_x = (screen_w_ - top_w) * 0.5f;
        draw_rect(top_x, pad, top_w, 24.0f * ui_s, 0.04f, 0.05f, 0.06f, 0.68f);
        draw_text(top_x + 12.0f * ui_s, pad + 5.0f * ui_s, 0.84f * ui_s, hdr, 0.96f, 0.94f, 0.88f, 0.98f);

        if (state.mp_intermission) {
            const f32 iw = 440.0f * ui_s;
            const f32 ih = 52.0f * ui_s;
            const f32 ix = (screen_w_ - iw) * 0.5f;
            const f32 iy = screen_h_ * 0.18f;
            draw_vgui_window(ix, iy, iw, ih, ui_s,
                             state.mp_winner_name.empty() ? "MATCH COMPLETE" : ("WINNER: " + state.mp_winner_name));
        }
    }

    // Authentic GoldSrc cl_showfps 1 top-left FPS readout
    if (state.show_fps_counter) {
        f32 fps_val = state.current_fps;
        if (fps_val <= 0.0f && state.net_graph_sample_count > 0u) {
            const u32 n = std::min<u32>(state.net_graph_sample_count, 64u);
            const u32 avg_n = std::min<u32>(n, 16u);
            f32 sum_ms = 0.0f;
            for (u32 i = n - avg_n; i < n; ++i) {
                sum_ms += std::max(0.01f, state.net_graph_frametimes_ms[i]);
            }
            const f32 avg_ms = sum_ms / static_cast<f32>(avg_n);
            if (avg_ms > 0.001f) {
                fps_val = 1000.0f / avg_ms;
            }
        }
        if (fps_val <= 0.0f) {
            fps_val = smoothed_fps_;
        }
        const int fps_int = std::max(0, static_cast<int>(std::lround(fps_val)));
        char fps_buf[32];
        std::snprintf(fps_buf, sizeof(fps_buf), "%d fps", fps_int);

        f32 fr = 1.00f, fg = 0.28f, fb = 0.22f; // red < 30
        if (fps_int >= 60) {
            fr = 0.32f; fg = 1.00f; fb = 0.42f; // green >= 60
        } else if (fps_int >= 30) {
            fr = 1.00f; fg = 0.88f; fb = 0.22f; // yellow 30..59
        }

        // Position cleanly at top-left without colliding with the CS radar or cl_showpos/debug telemetry
        const bool cs_radar_visible = state.is_cstrike && !hide_alive_hud;
        const f32 fx = cs_radar_visible ? (154.0f * ui_s) : (12.0f * ui_s);
        const f32 fy = cs_radar_visible ? (16.0f * ui_s) : (10.0f * ui_s);
        const f32 fs = 0.92f * ui_s;
        draw_text(fx + 1.5f * ui_s, fy + 1.5f * ui_s, fs, fps_buf, 0.0f, 0.0f, 0.0f, 0.85f);
        draw_text(fx, fy, fs, fps_buf, fr, fg, fb, 0.98f);
    }

    // GoldSrc net_graph 1..3 HUD (backwards-compatible with state.show_net_graph)
    {
        int ng_mode = std::clamp(state.net_graph_mode, 0, 3);
        if (ng_mode == 0 && state.show_net_graph) {
            ng_mode = 3;
        }
        if (ng_mode > 0) {
            std::array<f32, 64> samples{};
            u32 sample_count = 0u;
            if (state.net_graph_sample_count > 0u) {
                sample_count = std::min<u32>(state.net_graph_sample_count, 64u);
                for (u32 i = 0u; i < sample_count; ++i) {
                    samples[i] = state.net_graph_frametimes_ms[i];
                }
            } else if (internal_ft_count_ > 0u) {
                sample_count = internal_ft_count_;
                const u32 oldest = (internal_ft_count_ < 64u) ? 0u : internal_ft_cursor_;
                for (u32 i = 0u; i < sample_count; ++i) {
                    samples[i] = internal_frametimes_ms_[(oldest + i) % 64u];
                }
            }

            std::string l1 = state.net_graph_line1;
            const std::string& l2 = state.net_graph_line2;
            const std::string& l3 = state.net_graph_line3;
            if (l1.empty() && (sample_count > 0u || smoothed_fps_ > 0.1f)) {
                const f32 last_ms = (sample_count > 0u) ? samples[sample_count - 1u]
                                                        : (smoothed_fps_ > 0.1f ? 1000.0f / smoothed_fps_ : 0.0f);
                const int fps_i = std::max(0, static_cast<int>(std::lround(
                    state.current_fps > 0.0f ? state.current_fps : (last_ms > 0.01f ? 1000.0f / last_ms : smoothed_fps_)
                )));
                char fb[96];
                std::snprintf(fb, sizeof(fb), "FPS:%d  FRAME:%.2fms", fps_i, last_ms);
                l1 = fb;
            }

            if (!l1.empty() || sample_count > 0u) {
                const f32 ng_bottom = hud_y - (state.show_money ? 74.0f : 44.0f) * ui_s;
                const f32 text_s = 0.68f * ui_s;
                const f32 line_step = 15.0f * ui_s;
                const int num_lines = (!l1.empty() ? 1 : 0) + (!l2.empty() ? 1 : 0) + (!l3.empty() ? 1 : 0);

                auto draw_bars = [&](f32 gx, f32 gy, f32 gw, f32 gh, f32 max_ms) {
                    constexpr u32 kMaxBars = 64u;
                    const f32 slot_w = gw / static_cast<f32>(kMaxBars);
                    const f32 bar_w = std::max(1.0f, slot_w - 0.8f * ui_s);
                    const u32 offset = kMaxBars - sample_count;
                    for (u32 i = 0u; i < sample_count; ++i) {
                        const f32 ms = std::max(0.0f, samples[i]);
                        const f32 norm = std::clamp(ms / max_ms, 0.0f, 1.0f);
                        const f32 bh = std::max(2.0f * ui_s, norm * (gh - 2.0f * ui_s));
                        f32 br = 1.00f, bg = 0.26f, bb = 0.22f; // red >= 16.7ms
                        if (ms < 8.3f) {
                            br = 0.30f; bg = 0.98f; bb = 0.45f; // green < 8.3ms
                        } else if (ms < 16.7f) {
                            br = 1.00f; bg = 0.88f; bb = 0.22f; // yellow < 16.7ms
                        }
                        const f32 bx = gx + static_cast<f32>(offset + i) * slot_w;
                        const f32 by = gy + gh - bh;
                        draw_rect(bx, by, bar_w, bh, br, bg, bb, 0.95f);
                    }
                };

                if (ng_mode == 3) {
                    // Mode 3: Classic GoldSrc compact text-only bottom-right readout
                    const f32 nw = std::min(344.0f * ui_s, screen_w_ - pad * 2.0f);
                    const f32 nh = (10.0f * ui_s) + static_cast<f32>(std::max(1, num_lines)) * line_step;
                    const f32 nx = screen_w_ - pad - nw;
                    const f32 ny = ng_bottom - nh;
                    draw_rect(nx, ny, nw, nh, 0.02f, 0.04f, 0.04f, 0.74f);
                    f32 ty = ny + 5.0f * ui_s;
                    if (!l1.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l1, 0.45f, 1.0f, 0.65f, 0.96f);
                        ty += line_step;
                    }
                    if (!l2.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l2, 0.78f, 0.90f, 0.98f, 0.94f);
                        ty += line_step;
                    }
                    if (!l3.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l3, 0.94f, 0.86f, 0.62f, 0.92f);
                    }
                } else if (ng_mode == 1) {
                    // Mode 1: Text readout + compact live 64-frame bar graph
                    const f32 nw = std::min(344.0f * ui_s, screen_w_ - pad * 2.0f);
                    const f32 graph_h = 34.0f * ui_s;
                    const f32 text_h = static_cast<f32>(std::max(1, num_lines)) * line_step;
                    const f32 nh = graph_h + text_h + 16.0f * ui_s;
                    const f32 nx = screen_w_ - pad - nw;
                    const f32 ny = ng_bottom - nh;
                    draw_rect(nx, ny, nw, nh, 0.02f, 0.04f, 0.04f, 0.76f);
                    draw_rect(nx, ny, nw, 1.5f * ui_s, 0.30f, 0.88f, 0.52f, 0.65f);

                    const f32 gx = nx + 8.0f * ui_s;
                    const f32 gy = ny + 6.0f * ui_s;
                    const f32 gw = nw - 16.0f * ui_s;
                    draw_rect(gx, gy, gw, graph_h, 0.01f, 0.02f, 0.02f, 0.82f);
                    draw_bars(gx, gy, gw, graph_h, 33.33f);

                    f32 ty = gy + graph_h + 5.0f * ui_s;
                    if (!l1.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l1, 0.45f, 1.0f, 0.65f, 0.96f);
                        ty += line_step;
                    }
                    if (!l2.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l2, 0.78f, 0.90f, 0.98f, 0.94f);
                        ty += line_step;
                    }
                    if (!l3.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l3, 0.94f, 0.86f, 0.62f, 0.92f);
                    }
                } else {
                    // Mode 2: Larger detailed live frame-time graph with 60/120 FPS reference lines + 3-line telemetry
                    const f32 nw = std::min(384.0f * ui_s, screen_w_ - pad * 2.0f);
                    const f32 graph_h = 62.0f * ui_s;
                    const f32 text_h = static_cast<f32>(std::max(2, num_lines)) * line_step;
                    const f32 nh = graph_h + text_h + 18.0f * ui_s;
                    const f32 nx = screen_w_ - pad - nw;
                    const f32 ny = ng_bottom - nh;
                    draw_rect(nx, ny, nw, nh, 0.02f, 0.04f, 0.05f, 0.82f);
                    draw_rect(nx, ny, nw, 1.5f * ui_s, 0.42f, 0.82f, 1.00f, 0.75f);

                    const f32 gx = nx + 8.0f * ui_s;
                    const f32 gy = ny + 6.0f * ui_s;
                    const f32 gw = nw - 16.0f * ui_s;
                    draw_rect(gx, gy, gw, graph_h, 0.01f, 0.02f, 0.03f, 0.86f);

                    // 60 FPS (16.67ms) and 120 FPS (8.33ms) reference lines
                    constexpr f32 kMaxMs = 33.33f;
                    const f32 y60 = gy + graph_h - (16.67f / kMaxMs) * graph_h;
                    const f32 y120 = gy + graph_h - (8.33f / kMaxMs) * graph_h;
                    draw_rect(gx, y60, gw, 1.0f, 1.00f, 0.84f, 0.22f, 0.50f);
                    draw_rect(gx, y120, gw, 1.0f, 0.30f, 0.96f, 0.65f, 0.50f);
                    draw_text(gx + 2.0f * ui_s, y60 - 9.0f * ui_s, 0.52f * ui_s, "60", 1.00f, 0.86f, 0.32f, 0.78f);
                    draw_text(gx + 2.0f * ui_s, y120 - 9.0f * ui_s, 0.52f * ui_s, "120", 0.38f, 0.98f, 0.72f, 0.78f);

                    draw_bars(gx, gy, gw, graph_h, kMaxMs);

                    f32 ty = gy + graph_h + 6.0f * ui_s;
                    if (!l1.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l1, 0.45f, 1.0f, 0.65f, 0.96f);
                        ty += line_step;
                    }
                    if (!l2.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l2, 0.78f, 0.90f, 0.98f, 0.94f);
                        ty += line_step;
                    }
                    if (!l3.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l3, 0.94f, 0.86f, 0.62f, 0.94f);
                    }
                }
            }
        }
    }

    // Bottom-right VGUI2 Voice Chat Speaker Indicators
    if (state.voice_transmitting || !state.voice_speakers.empty()) {
        draw_voice_indicators(state, ui_s, hud_y);
    }

    // CS Round Winner / Status Banner (positioned cleanly below the top weapon slot bar)
    if (state.is_cstrike && !state.cs_round_banner.empty()) {
        const f32 banner_s = 0.80f * ui_s;
        const f32 text_w = static_cast<f32>(state.cs_round_banner.size()) * 11.5f * banner_s +
                           (static_cast<f32>(kCellSize) - 11.5f) * banner_s;
        const f32 rx = std::max(pad, (screen_w_ - text_w) * 0.5f);
        const f32 base_ry = (state.is_multiplayer ? 76.0f : 44.0f) * ui_s;
        const f32 ry = (weapon_hud_bottom_y > 0.0f) ? std::max(base_ry, weapon_hud_bottom_y + 10.0f * ui_s) : base_ry;
        draw_text(rx, ry, banner_s, state.cs_round_banner,
                  state.cs_bomb_planted ? kRedR : kAmbR,
                  state.cs_bomb_planted ? kRedG : kAmbG,
                  state.cs_bomb_planted ? kRedB : kAmbB, 0.94f);
    }

    // Live In-Game Chat Input Bar (Y = All Chat, U = Team Chat)
    if (state.chat_input_open) {
        const f32 ci_w = std::min(520.0f * ui_s, screen_w_ * 0.52f);
        const f32 ci_h = 26.0f * ui_s;
        const f32 ci_y = hud_y - ci_h - 16.0f * ui_s;
        draw_rect(pad, ci_y, ci_w, ci_h, 0.04f, 0.05f, 0.06f, 0.84f);
        const std::string prompt = (state.chat_input_team ? "SAY_TEAM: " : "SAY: ") + state.chat_input_text + "_";
        draw_text(pad + 8.0f * ui_s, ci_y + 5.0f * ui_s, 0.82f * ui_s, prompt, kAmbR, kAmbG, kAmbB, 0.98f);
    }

    if (!state.chat_lines.empty()) {
        const f32 line_h = 18.0f * ui_s;
        const std::size_t n = std::min<std::size_t>(state.chat_lines.size(), 5u);
        const f32 ch_h = static_cast<f32>(n) * line_h + 8.0f * ui_s;
        const f32 ch_y = hud_y - ch_h - (state.chat_input_open ? 46.0f : 14.0f) * ui_s;
        const std::size_t start = state.chat_lines.size() - n;
        for (std::size_t i = 0; i < n; ++i) {
            draw_text(pad + 4.0f * ui_s, ch_y + static_cast<f32>(i) * line_h,
                      0.80f * ui_s, state.chat_lines[start + i], 0.96f, 0.92f, 0.72f, 0.95f);
        }
    }

    // Top-right Kill Log (authentic GoldSrc hud.txt d_* weapon sprites + headshot icon,
    // right-aligned inside viewport, team-colored names, smooth fade, zero overlap with spectator bar, #34)
    {
        const f32 spec_bar_bottom = (state.is_multiplayer ? (pad + 26.0f * ui_s) : 0.0f) + 46.0f * ui_s;
        const f32 kf_top_y = state.mp_spectating ? (spec_bar_bottom + 8.0f * ui_s) : (16.0f * ui_s);
        const f32 right_edge = screen_w_ - pad;
        const f32 text_s = 0.76f * ui_s;
        const f32 char_adv = 11.5f * text_s;
        const f32 cell_extra = (static_cast<f32>(kCellSize) - 11.5f) * text_s;
        const f32 line_h = 22.0f * ui_s;
        const f32 row_gap = 4.0f * ui_s;
        const f32 pad_x = 8.0f * ui_s;
        const f32 elem_gap = 7.0f * ui_s;

        auto measure_text_w = [&](std::string_view sv) noexcept -> f32 {
            if (sv.empty()) return 0.0f;
            return static_cast<f32>(sv.size()) * char_adv + cell_extra;
        };
        auto team_rgb = [&](u8 team, bool is_killer) noexcept -> std::array<f32, 3> {
            if (team == 1u) return {1.00f, 0.36f, 0.32f}; // Terrorist red (#FF5C52)
            if (team == 2u) return {0.60f, 0.80f, 1.00f}; // Counter-Terrorist blue (#99CCFF)
            if (is_killer)  return {kAmbR, kAmbG, kAmbB}; // HL1 Deathmatch amber
            return {0.92f, 0.89f, 0.80f};
        };
        auto draw_shadowed = [&](f32 x, f32 y, std::string_view txt, f32 r, f32 g, f32 b, f32 a) {
            draw_text(x + 1.2f * ui_s, y + 1.2f * ui_s, text_s, txt, 0.0f, 0.0f, 0.0f, 0.72f * a);
            draw_text(x, y, text_s, txt, r, g, b, a);
        };
        auto trim_name = [](std::string_view raw, std::size_t max_chars) -> std::string {
            if (raw.size() <= max_chars) return std::string(raw);
            if (max_chars <= 2u) return std::string(raw.substr(0, max_chars));
            return std::string(raw.substr(0, max_chars - 2u)) + "..";
        };

        if (!state.kill_feed_entries.empty()) {
            const std::size_t n = std::min<std::size_t>(state.kill_feed_entries.size(), 5u);
            const std::size_t start = state.kill_feed_entries.size() - n;
            const auto* hs_spr = find_hud_sprite("d_headshot");

            for (std::size_t i = 0; i < n; ++i) {
                const auto& entry = state.kill_feed_entries[start + i];
                const f32 alpha = std::clamp(entry.alpha, 0.0f, 1.0f);
                if (alpha <= 0.01f) continue;

                const std::string killer_txt = trim_name(entry.killer, 16u);
                const std::string victim_txt = trim_name(entry.victim, 16u);
                const bool show_killer = !killer_txt.empty() && (killer_txt != victim_txt);

                const formats::HudSpriteAtlasEntry* w_spr = nullptr;
                if (!entry.weapon_sprite.empty()) {
                    w_spr = find_hud_sprite(entry.weapon_sprite);
                }
                if (!w_spr && !entry.weapon_alt_sprite.empty()) {
                    w_spr = find_hud_sprite(entry.weapon_alt_sprite);
                }
                const bool has_w_spr = (w_spr != nullptr && w_spr->width > 0 && w_spr->height > 0);
                const bool has_hs_spr = entry.headshot && (hs_spr != nullptr && hs_spr->width > 0 && hs_spr->height > 0);

                f32 w_icon_w = 0.0f;
                f32 w_icon_h = 0.0f;
                std::string fallback_tag;
                if (has_w_spr) {
                    const f32 s = std::clamp((line_h * 0.84f) / static_cast<f32>(w_spr->height), 0.65f * ui_s, 1.35f * ui_s);
                    w_icon_w = static_cast<f32>(w_spr->width) * s;
                    w_icon_h = static_cast<f32>(w_spr->height) * s;
                } else {
                    fallback_tag = "[" + (entry.weapon_fallback.empty() ? std::string("KILL") : entry.weapon_fallback) + "]";
                    w_icon_w = measure_text_w(fallback_tag);
                    w_icon_h = 14.0f * ui_s;
                }

                f32 hs_w = 0.0f;
                f32 hs_h = 0.0f;
                if (entry.headshot) {
                    if (has_hs_spr) {
                        const f32 s = std::clamp((line_h * 0.82f) / static_cast<f32>(hs_spr->height), 0.65f * ui_s, 1.30f * ui_s);
                        hs_w = static_cast<f32>(hs_spr->width) * s;
                        hs_h = static_cast<f32>(hs_spr->height) * s;
                    } else {
                        hs_w = measure_text_w("HS");
                        hs_h = 14.0f * ui_s;
                    }
                }

                const f32 killer_w = show_killer ? measure_text_w(killer_txt) : 0.0f;
                const f32 victim_w = measure_text_w(victim_txt);

                f32 content_w = w_icon_w;
                if (show_killer) content_w += killer_w + elem_gap;
                if (entry.headshot) content_w += 4.0f * ui_s + hs_w;
                if (!victim_txt.empty()) content_w += elem_gap + victim_w;

                const f32 pill_w = std::min(content_w + pad_x * 2.0f, screen_w_ * 0.56f);
                const f32 pill_x = std::max(pad, right_edge - pill_w);
                const f32 y = kf_top_y + static_cast<f32>(i) * (line_h + row_gap);
                const f32 text_y = y + (line_h - 14.0f * ui_s) * 0.5f;

                draw_rect(pill_x, y, pill_w, line_h, 0.03f, 0.035f, 0.045f, 0.44f * alpha);

                f32 cx = pill_x + pad_x;
                if (show_killer) {
                    const auto kc = team_rgb(entry.killer_team, true);
                    draw_shadowed(cx, text_y, killer_txt, kc[0], kc[1], kc[2], 0.98f * alpha);
                    cx += killer_w + elem_gap;
                }

                if (has_w_spr) {
                    const f32 iy = y + (line_h - w_icon_h) * 0.5f;
                    draw_textured_rect(
                        HudTexSlot::HudSprites,
                        cx, iy, w_icon_w, w_icon_h,
                        w_spr->u0, w_spr->v0, w_spr->u1, w_spr->v1,
                        1.00f, 0.68f, 0.14f, 0.96f * alpha,
                        w_spr->additive
                    );
                } else {
                    draw_shadowed(cx, text_y, fallback_tag, 0.96f, 0.72f, 0.24f, 0.94f * alpha);
                }
                cx += w_icon_w;

                if (entry.headshot) {
                    cx += 4.0f * ui_s;
                    if (has_hs_spr) {
                        const f32 hy = y + (line_h - hs_h) * 0.5f;
                        draw_textured_rect(
                            HudTexSlot::HudSprites,
                            cx, hy, hs_w, hs_h,
                            hs_spr->u0, hs_spr->v0, hs_spr->u1, hs_spr->v1,
                            1.00f, 0.34f, 0.20f, 0.98f * alpha,
                            hs_spr->additive
                        );
                    } else {
                        draw_shadowed(cx, text_y, "HS", 1.00f, 0.32f, 0.22f, 0.98f * alpha);
                    }
                    cx += hs_w;
                }

                if (!victim_txt.empty()) {
                    cx += elem_gap;
                    const auto vc = team_rgb(entry.victim_team, false);
                    draw_shadowed(cx, text_y, victim_txt, vc[0], vc[1], vc[2], 0.98f * alpha);
                }
            }
        } else if (!state.kill_feed.empty()) {
            // Backwards-compatible fallback when only legacy string kill_feed is populated
            const std::size_t n = std::min<std::size_t>(state.kill_feed.size(), 5u);
            const std::size_t start = state.kill_feed.size() - n;
            for (std::size_t i = 0; i < n; ++i) {
                const std::string& line = state.kill_feed[start + i];
                const f32 tw = measure_text_w(line);
                const f32 pill_w = std::min(tw + pad_x * 2.0f, screen_w_ * 0.56f);
                const f32 pill_x = std::max(pad, right_edge - pill_w);
                const f32 y = kf_top_y + static_cast<f32>(i) * (line_h + row_gap);
                const f32 text_y = y + (line_h - 14.0f * ui_s) * 0.5f;
                draw_rect(pill_x, y, pill_w, line_h, 0.03f, 0.035f, 0.045f, 0.44f);
                draw_shadowed(pill_x + pad_x, text_y, line, kAmbR, kAmbG, kAmbB, 0.96f);
            }
        }
    }

    if (!state.debug_lines.empty()) {
        const f32 line_h = 18.0f * ui_s;
        const f32 dw = std::min(680.0f * ui_s, screen_w_ - pad * 2.0f);
        const f32 dh = static_cast<f32>(state.debug_lines.size()) * line_h + 16.0f * ui_s;
        const f32 dx = pad;
        const f32 dy = state.is_cstrike ? 156.0f * ui_s : (pad + (state.show_fps_counter ? 24.0f : 8.0f) * ui_s);
        draw_rect(dx, dy, dw, dh, 0.03f, 0.05f, 0.08f, 0.80f);
        for (std::size_t i = 0; i < state.debug_lines.size(); ++i) {
            const bool hdr = (i == 0);
            draw_text(dx + 10.0f * ui_s, dy + 8.0f * ui_s + static_cast<f32>(i) * line_h,
                      (hdr ? 0.86f : 0.78f) * ui_s, state.debug_lines[i],
                      hdr ? 0.35f : 0.88f, hdr ? 1.00f : 0.92f, hdr ? 0.68f : 0.96f, 0.96f);
        }
    }

    // Unlock reserved critical vertices for modal VGUI2 overlays & full-screen flashbang whiteout
    const std::size_t prev_limit = current_vert_limit_;
    current_vert_limit_ = kMaxHudVerts;

    // Authentic VGUI2 Overlays (mutually exclusive; priority: Buy / Team > Scoreboard)
    if (state.buy_menu_open && !state.buy_menu_items.empty()) {
        draw_cs_buy_menu_vgui(state, ui_s);
    } else if (state.team_menu_open) {
        draw_cs_team_menu_vgui(state, ui_s);
    } else if (state.show_scoreboard && !state.scoreboard.empty()) {
        draw_scoreboard_vgui(state, ui_s);
    }

    // Flashbang / damage screen flash renders AFTER scope, crosshair, radar, weapon bar, killfeed,
    // HUD status panels, and in-game overlays (right before ESC menu / console).
    if (state.flash_a > 0.01f) {
        draw_rect(0.0f, 0.0f, screen_w_, screen_h_, state.flash_r, state.flash_g, state.flash_b, state.flash_a);
    }

    current_vert_limit_ = prev_limit;
}


} // namespace gsr::ui

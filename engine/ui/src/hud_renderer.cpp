#include "gsr/ui/hud_renderer.hpp"
#include "gsr/ui/ui_widgets.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace gsr::ui {

namespace {

constexpr f32 kCanonicalCellEm = 16.0f;

[[nodiscard]] inline f32 snap_px(f32 v) noexcept {
    return std::floor(v + 0.5f);
}

} // namespace

f32 compute_goldsrc_hud_scale(f32 screen_w, f32 screen_h, f32 override_scale) noexcept {
    if (override_scale >= 0.5f && override_scale <= 4.0f) {
        return override_scale;
    }
    const f32 raw_h = screen_h / 480.0f;
    const f32 raw_w = screen_w / 640.0f;
    const f32 raw = std::min(raw_w, raw_h);
    // Clean integer / half-integer quantization prevents 1px scanline moire in 640hud1..7.spr:
    // 480p -> 1.0x, 720p -> 1.5x, 1080p -> 2.0x, 1440p -> 3.0x, 2160p (4K) -> 4.0x.
    if (raw < 1.25f) return 1.0f;
    if (raw < 1.85f) return 1.5f;
    if (raw < 2.75f) return 2.0f;
    if (raw < 3.65f) return 3.0f;
    return 4.0f;
}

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
    vertices_.reserve(4096);
    batches_.reserve(24);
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
    // Share the immutable 1024x512 proportional mixed-case UI font across HudRenderer instances
    // so unit tests constructing dozens of temporary HudRenderer objects stay near-instant.
    static const UiFontAtlasData kSharedFont = build_proportional_ui_font_atlas();
    font_data_ = kSharedFont;
    atlas_.width = font_data_.width;
    atlas_.height = font_data_.height;
    atlas_.rgba8 = font_data_.rgba8;
}

f32 HudRenderer::measure_text(std::string_view text, f32 scale) const noexcept {
    return measure_ui_text_width(font_data_, text, scale);
}

std::string HudRenderer::clip_text(std::string_view text, f32 max_width_px, f32 scale) const {
    return clip_ui_text_to_px(font_data_, text, max_width_px, scale);
}

void HudRenderer::push_clip_rect(f32 x, f32 y, f32 w, f32 h) {
    const f32 x0 = std::clamp(std::floor(x), 0.0f, screen_w_);
    const f32 y0 = std::clamp(std::floor(y), 0.0f, screen_h_);
    const f32 x1 = std::clamp(std::ceil(x + std::max(0.0f, w)), x0, screen_w_);
    const f32 y1 = std::clamp(std::ceil(y + std::max(0.0f, h)), y0, screen_h_);
    ClipRectEntry next{
        static_cast<u32>(x0),
        static_cast<u32>(y0),
        static_cast<u32>(std::max(0.0f, x1 - x0)),
        static_cast<u32>(std::max(0.0f, y1 - y0))
    };
    if (!clip_stack_.empty()) {
        const auto& cur = clip_stack_.back();
        const u32 ix0 = std::max(cur.x, next.x);
        const u32 iy0 = std::max(cur.y, next.y);
        const u32 ix1 = std::min(cur.x + cur.w, next.x + next.w);
        const u32 iy1 = std::min(cur.y + cur.h, next.y + next.h);
        next.x = ix0;
        next.y = iy0;
        next.w = (ix1 > ix0) ? (ix1 - ix0) : 0u;
        next.h = (iy1 > iy0) ? (iy1 - iy0) : 0u;
    }
    clip_stack_.push_back(next);
}

void HudRenderer::pop_clip_rect() noexcept {
    if (!clip_stack_.empty()) {
        clip_stack_.pop_back();
    }
}

void HudRenderer::clear_clip_rects() noexcept {
    clip_stack_.clear();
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
    clip_stack_.clear();
    current_vert_limit_ = kMaxHudVerts - kReservedCriticalVerts;
    ++frame_counter_;
}

void HudRenderer::push_quad(
    HudTexSlot slot, bool additive,
    f32 x, f32 y, f32 w, f32 h,
    f32 u0, f32 v0, f32 u1, f32 v1,
    f32 r, f32 g, f32 b, f32 a
) {
    if (w <= 0.0f || h <= 0.0f || a <= 0.001f) {
        return;
    }
    bool has_clip = false;
    u32 cx = 0u, cy = 0u, cw = 0u, ch = 0u;
    if (!clip_stack_.empty()) {
        const auto& cr = clip_stack_.back();
        if (cr.w == 0u || cr.h == 0u) return;
        if (x + w <= static_cast<f32>(cr.x) || x >= static_cast<f32>(cr.x + cr.w) ||
            y + h <= static_cast<f32>(cr.y) || y >= static_cast<f32>(cr.y + cr.h)) {
            return;
        }
        has_clip = true;
        cx = cr.x; cy = cr.y; cw = cr.w; ch = cr.h;
    }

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
        batches_.back().has_clip == has_clip &&
        batches_.back().clip_x == cx &&
        batches_.back().clip_y == cy &&
        batches_.back().clip_w == cw &&
        batches_.back().clip_h == ch &&
        batches_.back().first_vertex + batches_.back().vertex_count == first) {
        batches_.back().vertex_count += 6u;
    } else {
        batches_.push_back(HudBatch{first, 6u, slot, additive, has_clip, cx, cy, cw, ch});
    }
}

void HudRenderer::draw_rect(f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, f32 a) {
    push_quad(HudTexSlot::Font, false, x, y, w, h,
              font_data_.white_u, font_data_.white_v, font_data_.white_u, font_data_.white_v,
              r, g, b, a);
}

void HudRenderer::draw_outline_rect(f32 x, f32 y, f32 w, f32 h, f32 thickness, f32 r, f32 g, f32 b, f32 a) {
    draw_modern_outline(*this, x, y, w, h, thickness, r, g, b, a);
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
    if (text.empty() || scale <= 0.0f || a <= 0.001f) {
        return;
    }
    const f32 cell_px = kCanonicalCellEm * scale;
    const f32 space_adv = font_data_.glyphs[static_cast<std::size_t>(' ')].advance * scale;
    const f32 line_advance = (kCanonicalCellEm + 2.5f) * scale;

    f32 cur_x = x;
    f32 cur_y = snap_px(y);
    for (char ch : text) {
        if (ch == '\r') continue;
        if (ch == '\n') {
            cur_x = x;
            cur_y = snap_px(cur_y + line_advance);
            continue;
        }
        if (ch == '\t') {
            cur_x += space_adv * 4.0f;
            continue;
        }
        const unsigned char uc = static_cast<unsigned char>(ch);
        const u32 idx = (uc >= 32u && uc <= 126u) ? static_cast<u32>(uc) : static_cast<u32>('?');
        const auto& gm = font_data_.glyphs[idx];
        if (gm.drawable) {
            push_quad(HudTexSlot::Font, false, snap_px(cur_x), cur_y, cell_px, cell_px,
                      gm.u0, gm.v0, gm.u1, gm.v1, r, g, b, a);
        }
        cur_x += gm.advance * scale;
    }
}

void HudRenderer::draw_vgui_window(f32 x, f32 y, f32 w, f32 h, f32 ui_s, std::string_view title) {
    draw_modern_window(*this, x, y, w, h, ui_s, title);
}

void HudRenderer::draw_vgui_panel(f32 x, f32 y, f32 w, f32 h, bool sunken) {
    draw_modern_panel(*this, x, y, w, h, sunken);
}

void HudRenderer::draw_vgui_button(f32 x, f32 y, f32 w, f32 h, f32 ui_s, std::string_view label, bool selected) {
    draw_modern_button(*this, x, y, w, h, ui_s, label, selected, false);
}

bool HudRenderer::draw_hud_sprite(
    std::string_view name, f32 x, f32 y, f32 scale, f32 r, f32 g, f32 b, f32 a
) {
    const auto* e = find_hud_sprite(name);
    if (!e || e->width <= 0 || e->height <= 0) return false;
    draw_textured_rect(
        HudTexSlot::HudSprites,
        snap_px(x), snap_px(y),
        snap_px(static_cast<f32>(e->width) * scale),
        snap_px(static_cast<f32>(e->height) * scale),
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
        f32 cx = snap_px(x);
        const f32 cy = snap_px(y);
        for (char c : digits) {
            if (c < '0' || c > '9') continue;
            char sname[16];
            std::snprintf(sname, sizeof(sname), "number_%c", c);
            const auto* d = find_hud_sprite(sname);
            if (d && d->width > 0) {
                const f32 dw = snap_px(static_cast<f32>(d->width) * scale);
                const f32 dh = snap_px(static_cast<f32>(d->height) * scale);
                draw_textured_rect(
                    HudTexSlot::HudSprites,
                    cx, cy, dw, dh,
                    d->u0, d->v0, d->u1, d->v1,
                    r, g, b, a,
                    d->additive
                );
                cx += dw;
            }
        }
        return;
    }
    draw_text(x, y + 3.0f * scale, 1.45f * scale, digits, r, g, b, a);
}

void HudRenderer::draw_crosshair(f32 r, f32 g, f32 b, f32 a) {
    const f32 cx = snap_px(screen_w_ * 0.5f);
    const f32 cy = snap_px(screen_h_ * 0.5f);
    const f32 s = compute_goldsrc_hud_scale(screen_w_, screen_h_);
    const f32 arm = snap_px(5.0f * s);
    const f32 gap = snap_px(3.0f * s);
    const f32 thick = std::max(1.0f, std::floor(s));

    draw_rect(cx - gap - arm, cy, arm, thick, r, g, b, a);
    draw_rect(cx + gap + thick, cy, arm, thick, r, g, b, a);
    draw_rect(cx, cy - gap - arm, thick, arm, r, g, b, a);
    draw_rect(cx, cy + gap + thick, thick, arm, r, g, b, a);
}

void HudRenderer::draw_cs_radar(const HudStatusState& state, f32 hs) {
    const f32 pad = snap_px(10.0f * hs);
    const f32 size = snap_px(64.0f * hs);
    const f32 cx = pad + size * 0.5f;
    const f32 cy = pad + size * 0.5f;
    const f32 rad = size * 0.46f;

    if (const auto* rspr = find_hud_sprite("radar"); rspr && rspr->width > 0) {
        draw_textured_rect(
            HudTexSlot::HudSprites,
            pad, pad, size, size,
            rspr->u0, rspr->v0, rspr->u1, rspr->v1,
            0.60f, 1.00f, 0.65f, 0.78f,
            rspr->additive
        );
    } else {
        constexpr int kSteps = 12;
        for (int i = -kSteps; i <= kSteps; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(kSteps + 1);
            const f32 half_w = rad * std::sqrt(std::max(0.0f, 1.0f - t * t));
            const f32 band_h = (rad * 2.0f) / static_cast<f32>(kSteps * 2 + 1) + 1.0f;
            draw_rect(cx - half_w, cy + t * rad - band_h * 0.5f, half_w * 2.0f, band_h, 0.06f, 0.26f, 0.12f, 0.48f);
        }
        draw_rect(cx - rad, cy - 0.5f, rad * 2.0f, 1.0f, 0.40f, 0.86f, 0.48f, 0.48f);
        draw_rect(cx - 0.5f, cy - rad, 1.0f, rad * 2.0f, 0.40f, 0.86f, 0.48f, 0.48f);
    }

    draw_rect(cx - 1.5f * hs, cy - 1.5f * hs, 3.0f * hs, 3.0f * hs, 0.95f, 1.0f, 0.95f, 0.95f);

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
        f32 br = 0.35f, bg = 1.00f, bb = 0.40f, ba = 0.95f;
        f32 bsize = std::max(2.0f, snap_px(3.0f * hs));
        if (blip.kind == 1u) {
            br = 1.00f; bg = 0.16f; bb = 0.14f; ba = 0.98f;
            bsize = std::max(3.0f, snap_px(4.0f * hs));
        } else if (blip.kind == 2u) {
            br = 0.30f; bg = 0.78f; bb = 1.00f; ba = 0.95f;
        } else if (blip.kind == 3u) {
            br = 1.00f; bg = 0.45f; bb = 0.15f; ba = 0.96f;
        }
        const f32 px = snap_px(cx + bx - bsize * 0.5f);
        const f32 py = snap_px(cy + by - bsize * 0.5f);
        draw_rect(px, py, bsize, bsize, br, bg, bb, ba);
    }
}

void HudRenderer::draw_cs_objective_icons(const HudStatusState& state, f32 hs) {
    const auto& sc = scheme_;
    const f32 x = snap_px(10.0f * hs);
    f32 y = snap_px(screen_h_ * 0.44f);
    const f32 step = snap_px(34.0f * hs);

    auto draw_fallback_badge = [&](std::string_view label, f32 r, f32 g, f32 b, f32 a) {
        const f32 text_s = 0.68f * hs;
        const f32 pad_x = 5.0f * hs;
        const f32 bw = measure_text(label, text_s) + pad_x * 2.0f;
        const f32 bh = 20.0f * hs;
        draw_rect(x, y, bw, bh, 0.02f, 0.04f, 0.02f, 0.55f);
        draw_outline_rect(x, y, bw, bh, 1.0f, r, g, b, a * 0.75f);
        draw_text(x + pad_x, y + (bh - 15.0f * text_s) * 0.5f, text_s, label, r, g, b, a);
    };

    if (state.in_buyzone) {
        constexpr f32 kGrnR = 0.0f, kGrnG = 0.92f, kGrnB = 0.22f;
        if (!draw_hud_sprite("buyzone", x, y, hs, kGrnR, kGrnG, kGrnB, 0.95f)) {
            draw_fallback_badge("BUY", kGrnR, kGrnG, kGrnB, 0.95f);
        }
        y += step;
    }

    if (state.has_c4) {
        f32 cr = 0.0f, cg = 0.92f, cb = 0.22f, ca = 0.95f;
        if (state.in_bomb_site) {
            const f32 pulse = 0.5f + 0.5f * std::sin(static_cast<f32>(frame_counter_) * 0.28f);
            cr = 1.00f; cg = 0.14f; cb = 0.10f;
            ca = 0.45f + 0.53f * pulse;
        }
        if (!draw_hud_sprite("c4", x, y, hs, cr, cg, cb, ca)) {
            draw_fallback_badge("C4", cr, cg, cb, ca);
        }
        y += step;
    }

    if (state.has_defuse_kit) {
        constexpr f32 kGrnR = 0.0f, kGrnG = 0.92f, kGrnB = 0.22f;
        if (!draw_hud_sprite("defuser", x, y, hs, kGrnR, kGrnG, kGrnB, 0.95f)) {
            draw_fallback_badge("KIT", kGrnR, kGrnG, kGrnB, 0.95f);
        }
        y += step;
    }

    if (state.hostages_remaining > 0 || state.hostages_rescued > 0) {
        if (!draw_hud_sprite("hostage", x, y, hs, sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b, 0.92f)) {
            const int rescued = std::max(0, state.hostages_rescued);
            const int total = std::max(0, state.hostages_remaining) + rescued;
            draw_fallback_badge("H " + std::to_string(rescued) + "/" + std::to_string(total),
                                sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b, 0.92f);
        }
    }
}

void HudRenderer::draw_action_progress_bar(const HudStatusState& state, f32 hs) {
    // Authentic CS 1.6 ProgressBar (`BarTime` usermsg): 260x10 (in 640x480 space) translucent black box,
    // 1px GoldSrc amber border, and solid amber inner progress fill.
    const auto& sc = scheme_;
    const f32 frac = std::clamp(state.action_progress, 0.0f, 1.0f);
    const f32 bar_w = std::min(snap_px(260.0f * hs), screen_w_ * 0.55f);
    const f32 bar_h = std::max(8.0f, snap_px(10.0f * hs));
    const f32 bar_x = snap_px((screen_w_ - bar_w) * 0.5f);
    const f32 bar_y = snap_px(screen_h_ * 0.60f);

    draw_rect(bar_x, bar_y, bar_w, bar_h, 0.0f, 0.0f, 0.0f, 0.54f);
    draw_outline_rect(bar_x, bar_y, bar_w, bar_h, 1.0f,
                      sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b, 0.88f);
    const f32 pad = std::max(1.0f, snap_px(1.5f * hs));
    const f32 inner_w = snap_px(std::max(0.0f, (bar_w - pad * 2.0f) * frac));
    const f32 inner_h = std::max(2.0f, bar_h - pad * 2.0f);
    if (inner_w > 0.5f) {
        draw_rect(bar_x + pad, bar_y + pad, inner_w, inner_h,
                  sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b, 0.92f);
    }
}

void HudRenderer::draw_voice_indicators(const HudStatusState& state, f32 ui_s, f32 hud_y) {
    const auto th = modern_ui_theme();
    const f32 pad = 22.0f * ui_s;
    const f32 bw = std::min(232.0f * ui_s, screen_w_ * 0.34f);
    const f32 bh = 24.0f * ui_s;
    const f32 bx = screen_w_ - pad - bw;
    int ng_mode = std::clamp(state.net_graph_mode, 0, 3);
    if (ng_mode == 0 && state.show_net_graph) ng_mode = 3;
    f32 voice_offset = state.show_money ? 104.0f : 70.0f;
    if (ng_mode == 2)      voice_offset = state.show_money ? 240.0f : 210.0f;
    else if (ng_mode == 1) voice_offset = state.show_money ? 204.0f : 174.0f;
    else if (ng_mode == 3) voice_offset = state.show_money ? 160.0f : 130.0f;

    f32 vy = hud_y - voice_offset * ui_s;
    const f32 text_s = 0.78f * ui_s;

    auto draw_badge = [&](const std::string& label, f32 ar, f32 ag, f32 ab) {
        draw_modern_panel(*this, bx, vy, bw, bh, false);
        draw_rect(bx + 1.0f, vy + 1.0f, 3.0f * ui_s, bh - 2.0f, ar, ag, ab, 0.98f);
        const std::string clipped = clip_text(label, bw - 18.0f * ui_s, text_s);
        draw_text(bx + 10.0f * ui_s, vy + (bh - 15.0f * text_s) * 0.5f, text_s, clipped,
                  th.text_primary.r, th.text_primary.g, th.text_primary.b, 0.98f);
        vy -= (bh + 4.0f * ui_s);
    };

    if (state.voice_transmitting) {
        draw_badge("Mic: Transmitting", th.success.r, th.success.g, th.success.b);
    }
    const std::size_t max_speakers = std::min<std::size_t>(state.voice_speakers.size(), 6u);
    for (std::size_t i = 0; i < max_speakers; ++i) {
        draw_badge("Voice: " + state.voice_speakers[i], th.accent.r, th.accent.g, th.accent.b);
    }
}

namespace {
struct CsBuyMenuGeom {
    f32 ui_s = 1.0f;
    f32 wx = 0.0f, wy = 0.0f, win_w = 0.0f, win_h = 0.0f;
    f32 left_x = 0.0f, left_y = 0.0f, left_w = 0.0f;
    f32 row_h = 0.0f, row_step = 0.0f;
    f32 cancel_y = 0.0f;
    f32 right_x = 0.0f, right_w = 0.0f, right_h = 0.0f;
    f32 quick_y = 0.0f, quick_h = 0.0f, quick_w = 0.0f, quick_gap = 0.0f;
};

CsBuyMenuGeom compute_cs_buy_menu_geom(f32 sw, f32 sh) noexcept {
    CsBuyMenuGeom g{};
    g.ui_s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.50f, 2.0f);
    g.win_w = std::min(784.0f * g.ui_s, sw * 0.90f);
    g.win_h = std::min(532.0f * g.ui_s, sh * 0.86f);
    g.wx = snap_px((sw - g.win_w) * 0.5f);
    g.wy = snap_px((sh - g.win_h) * 0.5f);
    g.left_x = g.wx + 20.0f * g.ui_s;
    g.left_y = g.wy + 52.0f * g.ui_s;
    g.left_w = g.win_w * 0.44f;
    g.row_h = 33.0f * g.ui_s;
    g.row_step = 38.0f * g.ui_s;
    g.cancel_y = g.wy + g.win_h - 84.0f * g.ui_s;
    g.right_x = g.left_x + g.left_w + 18.0f * g.ui_s;
    g.right_w = g.win_w - (g.right_x - g.wx) - 20.0f * g.ui_s;
    g.right_h = g.cancel_y + g.row_h - g.left_y;
    g.quick_h = 28.0f * g.ui_s;
    g.quick_y = g.wy + g.win_h - 38.0f * g.ui_s;
    g.quick_gap = 8.0f * g.ui_s;
    g.quick_w = (g.win_w - 40.0f * g.ui_s - 3.0f * g.quick_gap) * 0.25f;
    return g;
}
} // namespace

int HudRenderer::hit_test_cs_buy_menu(const HudStatusState& state, f32 mouse_x, f32 mouse_y) const noexcept {
    if (!state.buy_menu_open || screen_w_ <= 0.0f || screen_h_ <= 0.0f) return -1;
    const CsBuyMenuGeom g = compute_cs_buy_menu_geom(screen_w_, screen_h_);
    const std::size_t max_rows = std::min<std::size_t>(state.buy_menu_items.size(), 10u);
    if (mouse_x >= g.left_x && mouse_x <= g.left_x + g.left_w && max_rows > 0u) {
        for (std::size_t i = 0; i < max_rows; ++i) {
            const bool is_back_row = (i + 1u == max_rows && state.buy_menu_items[i].rfind("0.", 0) == 0);
            const f32 ry = is_back_row ? g.cancel_y : (g.left_y + static_cast<f32>(i) * g.row_step);
            if (mouse_y >= ry && mouse_y <= ry + g.row_h) {
                return static_cast<int>(i);
            }
        }
    }
    if (mouse_y >= g.quick_y && mouse_y <= g.quick_y + g.quick_h) {
        for (int q = 0; q < 4; ++q) {
            const f32 qx = g.left_x + static_cast<f32>(q) * (g.quick_w + g.quick_gap);
            if (mouse_x >= qx && mouse_x <= qx + g.quick_w) {
                return 100 + q; // 100=Auto-Buy(F1), 101=Re-Buy(F2), 102=PriAmmo(,), 103=SecAmmo(.)
            }
        }
    }
    return -1;
}

int HudRenderer::hit_test_cs_team_menu(const HudStatusState& state, f32 mouse_x, f32 mouse_y) const noexcept {
    if (!state.team_menu_open || screen_w_ <= 0.0f || screen_h_ <= 0.0f) return -1;
    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 2.0f);
    const f32 win_w = std::min(500.0f * ui_s, screen_w_ * 0.78f);
    const f32 win_h = 288.0f * ui_s;
    const f32 wx = snap_px((screen_w_ - win_w) * 0.5f);
    const f32 wy = snap_px((screen_h_ - win_h) * 0.5f);
    const f32 bx = wx + 20.0f * ui_s;
    const f32 bw = win_w - 40.0f * ui_s;
    const f32 bh = 36.0f * ui_s;
    if (mouse_x < bx || mouse_x > bx + bw) return -1;
    for (int i = 0; i < 4; ++i) {
        const f32 by = wy + 52.0f * ui_s + static_cast<f32>(i) * 44.0f * ui_s;
        if (mouse_y >= by && mouse_y <= by + bh) return i;
    }
    return -1;
}

void HudRenderer::draw_cs_buy_menu_vgui(const HudStatusState& state, f32 /*ui_s_in*/) {
    // Authentic Counter-Strike 1.6 VGUI2 Olive/Charcoal Buy Menu (BuyMenu.res + BuySubMenu.res)
    const CsBuyMenuGeom g = compute_cs_buy_menu_geom(screen_w_, screen_h_);
    const f32 ui_s = g.ui_s;

    // Classic CS 1.6 VGUI2 Steam Olive-Charcoal palette (ClientScheme.res)
    constexpr f32 kWinR = 0.23f, kWinG = 0.27f, kWinB = 0.21f;     // #3B4536 translucent olive-slate
    constexpr f32 kHdrR = 0.17f, kHdrG = 0.20f, kHdrB = 0.15f;     // #2B3327 header bar
    constexpr f32 kPanR = 0.14f, kPanG = 0.16f, kPanB = 0.12f;     // #23291F sunken spec well
    constexpr f32 kBdrHiR = 0.52f, kBdrHiG = 0.57f, kBdrHiB = 0.48f; // #85917A VGUI top/left bevel
    constexpr f32 kBdrLoR = 0.10f, kBdrLoG = 0.12f, kBdrLoB = 0.09f; // #191E16 VGUI bottom/right bevel
    constexpr f32 kAccR = 0.96f, kAccG = 0.72f, kAccB = 0.18f;     // #F5B82E CS 1.6 gold/amber text

    auto draw_vgui_bevel = [&](f32 x, f32 y, f32 w, f32 h, bool sunken) {
        const f32 tl_r = sunken ? kBdrLoR : kBdrHiR;
        const f32 tl_g = sunken ? kBdrLoG : kBdrHiG;
        const f32 tl_b = sunken ? kBdrLoB : kBdrHiB;
        const f32 br_r = sunken ? kBdrHiR : kBdrLoR;
        const f32 br_g = sunken ? kBdrHiG : kBdrLoG;
        const f32 br_b = sunken ? kBdrHiB : kBdrLoB;
        draw_rect(x, y, w, 1.0f, tl_r, tl_g, tl_b, 0.95f);
        draw_rect(x, y, 1.0f, h, tl_r, tl_g, tl_b, 0.95f);
        draw_rect(x, y + h - 1.0f, w, 1.0f, br_r, br_g, br_b, 0.95f);
        draw_rect(x + w - 1.0f, y, 1.0f, h, br_r, br_g, br_b, 0.95f);
    };

    // Window frame + header
    draw_rect(g.wx + 4.0f * ui_s, g.wy + 5.0f * ui_s, g.win_w, g.win_h, 0.0f, 0.0f, 0.0f, 0.42f);
    draw_rect(g.wx, g.wy, g.win_w, g.win_h, kWinR, kWinG, kWinB, 0.94f);
    draw_rect(g.wx + 2.0f, g.wy + 2.0f, g.win_w - 4.0f, 38.0f * ui_s, kHdrR, kHdrG, kHdrB, 0.98f);
    draw_vgui_bevel(g.wx, g.wy, g.win_w, g.win_h, false);

    const std::string title = state.buy_menu_title.empty() ? "Buy Item" : state.buy_menu_title;
    draw_text(g.wx + 18.0f * ui_s, snap_px(g.wy + 11.0f * ui_s), 0.92f * ui_s, title, kAccR, kAccG, kAccB, 1.0f);
    const std::string cash_badge = "Cash: $" + std::to_string(state.money_amount);
    const f32 c_scale = 0.86f * ui_s;
    const f32 c_w = measure_text(cash_badge, c_scale);
    draw_text(snap_px(g.wx + g.win_w - c_w - 20.0f * ui_s), snap_px(g.wy + 12.0f * ui_s), c_scale,
              cash_badge, 0.45f, 0.94f, 0.45f, 1.0f);

    // Left column: numbered VGUI2 buttons (with 0. Cancel / Back pinned at bottom of column like CS 1.6!)
    const std::size_t max_rows = std::min<std::size_t>(state.buy_menu_items.size(), 10u);
    for (std::size_t i = 0; i < max_rows; ++i) {
        const bool is_back_row = (i + 1u == max_rows && state.buy_menu_items[i].rfind("0.", 0) == 0);
        const f32 ry = is_back_row ? g.cancel_y : (g.left_y + static_cast<f32>(i) * g.row_step);
        const bool sel = (static_cast<int>(i) == state.buy_menu_selected);
        const bool afford = (i >= state.buy_menu_affordable.size()) || state.buy_menu_affordable[i];

        if (sel) {
            draw_rect(g.left_x, ry, g.left_w, g.row_h, 0.36f, 0.43f, 0.30f, 0.98f);
            draw_rect(g.left_x, ry, 3.0f * ui_s, g.row_h, kAccR, kAccG, kAccB, 1.0f);
        } else {
            draw_rect(g.left_x, ry, g.left_w, g.row_h, 0.20f, 0.24f, 0.18f, 0.95f);
        }
        draw_vgui_bevel(g.left_x, ry, g.left_w, g.row_h, false);

        // Split item label & right-aligned "$price" if present
        std::string_view full_lbl = state.buy_menu_items[i];
        std::string_view main_lbl = full_lbl;
        std::string_view price_lbl{};
        if (const auto dpos = full_lbl.rfind("($"); dpos != std::string_view::npos && full_lbl.back() == ')') {
            main_lbl = full_lbl.substr(0, dpos);
            while (!main_lbl.empty() && main_lbl.back() == ' ') main_lbl.remove_suffix(1);
            price_lbl = full_lbl.substr(dpos + 1, full_lbl.size() - dpos - 2);
        }

        const f32 ts = 0.80f * ui_s;
        const f32 ty = snap_px(ry + (g.row_h - line_height(ts)) * 0.5f);
        const f32 tr = !afford ? 0.82f : (sel ? 1.00f : 0.90f);
        const f32 tg = !afford ? 0.34f : (sel ? 0.86f : 0.88f);
        const f32 tb = !afford ? 0.30f : (sel ? 0.42f : 0.80f);
        draw_text(g.left_x + 11.0f * ui_s, ty, ts,
                  clip_text(main_lbl, g.left_w - (price_lbl.empty() ? 22.0f : 86.0f) * ui_s, ts),
                  tr, tg, tb, 1.0f);
        if (!price_lbl.empty()) {
            const f32 pw = measure_text(price_lbl, ts);
            draw_text(snap_px(g.left_x + g.left_w - pw - 10.0f * ui_s), ty, ts, price_lbl,
                      afford ? 0.52f : 0.92f, afford ? 0.92f : 0.34f, afford ? 0.52f : 0.30f, 0.98f);
        }
    }

    // Right column: authentic CS 1.6 sunken weapon photo card + 6-row specification table
    draw_rect(g.right_x, g.left_y, g.right_w, g.right_h, kPanR, kPanG, kPanB, 0.96f);
    draw_vgui_bevel(g.right_x, g.left_y, g.right_w, g.right_h, true);

    const f32 img_pad = 12.0f * ui_s;
    const f32 img_w = g.right_w - img_pad * 2.0f;
    const f32 img_h = std::min(g.right_h * 0.42f, img_w * 0.48f);
    const f32 img_x = g.right_x + img_pad;
    const f32 img_y = g.left_y + img_pad;
    draw_rect(img_x, img_y, img_w, img_h, 0.08f, 0.10f, 0.08f, 0.98f);
    draw_vgui_bevel(img_x, img_y, img_w, img_h, true);

    if (has_preview_tex_) {
        draw_textured_rect(
            HudTexSlot::Preview,
            img_x + 4.0f * ui_s, img_y + 4.0f * ui_s,
            img_w - 8.0f * ui_s, img_h - 8.0f * ui_s,
            0.0f, 0.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 1.0f,
            false
        );
    } else {
        const std::string_view ptxt = state.buy_preview_name.empty()
            ? std::string_view("Counter-Strike 1.6")
            : std::string_view(state.buy_preview_name);
        const f32 pts = 0.98f * ui_s;
        const std::string pclip = clip_text(ptxt, img_w - 24.0f * ui_s, pts);
        const f32 ptw = measure_text(pclip, pts);
        draw_text(snap_px(img_x + (img_w - ptw) * 0.5f), snap_px(img_y + (img_h - line_height(pts)) * 0.5f), pts,
                  pclip, kAccR, kAccG, kAccB, 0.95f);
    }

    f32 sy = img_y + img_h + 14.0f * ui_s;
    const f32 lh = 22.0f * ui_s;
    if (!state.buy_preview_name.empty()) {
        draw_text(img_x, snap_px(sy), 0.92f * ui_s,
                  clip_text(state.buy_preview_name, img_w, 0.92f * ui_s),
                  kAccR, kAccG, kAccB, 1.0f);
        sy += lh + 4.0f * ui_s;
        draw_rect(img_x, sy - 3.0f * ui_s, img_w, 1.0f, kBdrHiR, kBdrHiG, kBdrHiB, 0.45f);
    }

    auto draw_spec_row = [&](std::string_view key, std::string_view val, bool highlight_val = false) {
        if (val.empty() || sy + lh > g.left_y + g.right_h - 6.0f * ui_s) return;
        const f32 rs = 0.74f * ui_s;
        draw_text(img_x, snap_px(sy), rs, key, 0.68f, 0.73f, 0.64f, 0.95f);
        const f32 val_x = img_x + img_w * 0.46f;
        draw_text(snap_px(val_x), snap_px(sy), rs,
                  clip_text(val, img_w * 0.54f, rs),
                  highlight_val ? 0.52f : 0.93f,
                  highlight_val ? 0.95f : 0.94f,
                  highlight_val ? 0.52f : 0.88f,
                  0.98f);
        sy += lh;
    };

    draw_spec_row("PRICE:", state.buy_preview_price, true);
    draw_spec_row("COUNTRY OF ORIGIN:", state.buy_preview_origin);
    draw_spec_row("CALIBER:", state.buy_preview_caliber);
    draw_spec_row("CLIP CAPACITY:", state.buy_preview_clip);
    draw_spec_row("RATE OF FIRE:", state.buy_preview_rof);
    draw_spec_row("WEIGHT (LOADED):", state.buy_preview_weight);
    draw_spec_row("SPECIAL FUNCTION:", state.buy_preview_special);

    // Clickable CS 1.6 Quick-Buy Footer Bar: Auto-Buy (F1), Re-Buy Previous (F2), Primary Ammo (,), Secondary Ammo (.)
    static constexpr std::array<std::string_view, 4> kQuickLabels = {
        "Auto-Buy (F1)",
        "Re-Buy (F2)",
        "Primary Ammo (,)",
        "Pistol Ammo (.)"
    };
    for (int q = 0; q < 4; ++q) {
        const f32 qx = g.left_x + static_cast<f32>(q) * (g.quick_w + g.quick_gap);
        const bool qhov = (state.buy_menu_quick_hover == q);
        draw_rect(qx, g.quick_y, g.quick_w, g.quick_h,
                  qhov ? 0.36f : 0.19f, qhov ? 0.43f : 0.23f, qhov ? 0.30f : 0.17f, 0.96f);
        draw_vgui_bevel(qx, g.quick_y, g.quick_w, g.quick_h, false);
        const f32 qts = 0.72f * ui_s;
        const f32 qtw = measure_text(kQuickLabels[static_cast<std::size_t>(q)], qts);
        draw_text(snap_px(qx + (g.quick_w - qtw) * 0.5f),
                  snap_px(g.quick_y + (g.quick_h - line_height(qts)) * 0.5f),
                  qts, kQuickLabels[static_cast<std::size_t>(q)],
                  qhov ? kAccR : 0.88f, qhov ? kAccG : 0.90f, qhov ? kAccB : 0.84f, 1.0f);
    }
}

void HudRenderer::draw_cs_team_menu_vgui(const HudStatusState& state, f32 ui_s) {
    const auto th = modern_ui_theme();
    const f32 win_w = std::min(500.0f * ui_s, screen_w_ * 0.78f);
    const f32 win_h = 288.0f * ui_s;
    const f32 wx = snap_px((screen_w_ - win_w) * 0.5f);
    const f32 wy = snap_px((screen_h_ - win_h) * 0.5f);

    draw_modern_window(*this, wx, wy, win_w, win_h, ui_s, "Select Team");

    constexpr std::array<std::string_view, 4> kTeams = {
        "1. Terrorist Force",
        "2. Counter-Terrorist Force",
        "5. Auto-Assign",
        "6. Spectate"
    };
    for (std::size_t i = 0; i < kTeams.size(); ++i) {
        const bool sel = (static_cast<int>(i) == state.team_menu_selected);
        draw_modern_button(*this, wx + 20.0f * ui_s, wy + 52.0f * ui_s + static_cast<f32>(i) * 44.0f * ui_s,
                           win_w - 40.0f * ui_s, 36.0f * ui_s, ui_s, kTeams[i], sel, false);
    }
    draw_text(wx + 20.0f * ui_s, wy + win_h - 28.0f * ui_s, 0.74f * ui_s,
              "Click or Press 1, 2, 5, 6 / Enter  |  M / Esc to cancel",
              th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.95f);
}

void HudRenderer::draw_scoreboard_vgui(const HudStatusState& state, f32 ui_s) {
    const auto th = modern_ui_theme();
    const f32 sb_w = std::min(680.0f * ui_s, screen_w_ * 0.90f);
    const f32 row_h = 25.0f * ui_s;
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
    const f32 raw_sb_h = (static_cast<f32>(state.scoreboard.size() + extra_rows) + 1.5f) * row_h + 32.0f * ui_s;
    const f32 max_sb_h = std::max(150.0f * ui_s, screen_h_ - 48.0f * ui_s);
    const f32 sb_h = std::min(raw_sb_h, max_sb_h);
    const f32 sx = snap_px((screen_w_ - sb_w) * 0.5f);
    const f32 sy = snap_px((screen_h_ - sb_h) * 0.5f);
    const f32 max_ry = sy + sb_h - 10.0f * ui_s;

    const std::string title = state.is_cstrike ? "Counter-Strike 1.6" : "Half-Life Deathmatch";
    draw_modern_window(*this, sx, sy, sb_w, sb_h, ui_s, title, state.map_label);

    f32 ry = sy + 44.0f * ui_s;
    if (!state.is_cstrike && state.bounty_coalition_active && ry + row_h <= max_ry) {
        draw_rect(sx + 12.0f * ui_s, ry - 2.0f * ui_s, sb_w - 24.0f * ui_s, row_h - 2.0f,
                  th.accent.r, th.accent.g, th.accent.b, 0.16f);
        draw_text(sx + 18.0f * ui_s, ry + 2.0f * ui_s, 0.76f * ui_s,
                  "Bounty Coalition Active  -  Bots hunting top fragger",
                  th.accent.r, th.accent.g, th.accent.b, 0.98f);
        ry += row_h;
    }

    draw_text(sx + 18.0f * ui_s, ry, 0.76f * ui_s, "Player", th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.96f);
    draw_text(sx + sb_w - 224.0f * ui_s, ry, 0.76f * ui_s, "Frags", th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.96f);
    draw_text(sx + sb_w - 144.0f * ui_s, ry, 0.76f * ui_s, "Deaths", th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.96f);
    draw_text(sx + sb_w - 68.0f * ui_s, ry, 0.76f * ui_s, "Ping", th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.96f);
    ry += row_h * 0.92f;
    draw_rect(sx + 12.0f * ui_s, ry - 2.0f * ui_s, sb_w - 24.0f * ui_s, 1.0f,
              th.border_subtle.r, th.border_subtle.g, th.border_subtle.b, 0.85f);

    const f32 row_text_s = 0.82f * ui_s;
    const f32 name_avail_w = std::max(80.0f, (sb_w - 236.0f * ui_s) - 24.0f * ui_s);

    auto draw_row = [&](const HudScoreEntry& e, f32 tr, f32 tg, f32 tb) {
        if (ry + row_h > max_ry) return;
        if (e.is_bounty_target) {
            draw_rect(sx + 12.0f * ui_s, ry - 1.0f, sb_w - 24.0f * ui_s, row_h - 2.0f,
                      th.accent.r, th.accent.g, th.accent.b, 0.18f);
            draw_rect(sx + 12.0f * ui_s, ry - 1.0f, 3.0f * ui_s, row_h - 2.0f,
                      th.accent.r, th.accent.g, th.accent.b, 0.96f);
        } else if (e.is_local) {
            draw_rect(sx + 12.0f * ui_s, ry - 1.0f, sb_w - 24.0f * ui_s, row_h - 2.0f,
                      1.0f, 1.0f, 1.0f, 0.08f);
            draw_rect(sx + 12.0f * ui_s, ry - 1.0f, 3.0f * ui_s, row_h - 2.0f,
                      th.accent.r, th.accent.g, th.accent.b, 0.90f);
        }
        std::string nm = e.name;
        if (e.is_bounty_target) nm += " [Bounty]";
        if (e.is_dead) nm += " (Dead)";
        nm = clip_text(nm, name_avail_w, row_text_s);

        const f32 nr = e.is_bounty_target ? th.accent.r : tr;
        const f32 ng = e.is_bounty_target ? th.accent.g : tg;
        const f32 nb = e.is_bounty_target ? th.accent.b : tb;
        draw_text(sx + 20.0f * ui_s, ry + 3.0f * ui_s, row_text_s, nm, nr, ng, nb, 0.98f);
        draw_text(sx + sb_w - 216.0f * ui_s, ry + 3.0f * ui_s, row_text_s, std::to_string(e.frags), tr, tg, tb, 0.98f);
        draw_text(sx + sb_w - 136.0f * ui_s, ry + 3.0f * ui_s, row_text_s, std::to_string(e.deaths), tr, tg, tb, 0.98f);
        const std::string lat_str = e.is_bot ? "BOT" : std::to_string(e.ping_ms);
        draw_text(sx + sb_w - 64.0f * ui_s, ry + 3.0f * ui_s, row_text_s, lat_str,
                  e.is_bot ? th.text_muted.r : tr,
                  e.is_bot ? th.text_muted.g : tg,
                  e.is_bot ? th.text_muted.b : tb, 0.98f);
        ry += row_h;
    };

    if (state.is_cstrike) {
        if (ry + row_h <= max_ry) {
            draw_rect(sx + 12.0f * ui_s, ry + 1.0f, sb_w - 24.0f * ui_s, row_h - 3.0f, 0.35f, 0.62f, 0.96f, 0.14f);
            draw_text(sx + 18.0f * ui_s, ry + 4.0f * ui_s, row_text_s,
                      "Counter-Terrorists   (Wins: " + std::to_string(state.cs_ct_score) + ")",
                      0.60f, 0.82f, 1.0f, 1.0f);
            ry += row_h;
        }
        for (const auto& e : state.scoreboard) {
            if (e.team == 2u) draw_row(e, 0.68f, 0.86f, 1.0f);
        }

        if (ry + row_h <= max_ry) {
            draw_rect(sx + 12.0f * ui_s, ry + 1.0f, sb_w - 24.0f * ui_s, row_h - 3.0f, 0.96f, 0.32f, 0.30f, 0.14f);
            draw_text(sx + 18.0f * ui_s, ry + 4.0f * ui_s, row_text_s,
                      "Terrorists   (Wins: " + std::to_string(state.cs_t_score) + ")",
                      1.0f, 0.42f, 0.38f, 1.0f);
            ry += row_h;
        }
        for (const auto& e : state.scoreboard) {
            if (e.team == 1u) draw_row(e, 1.0f, 0.50f, 0.46f);
        }

        if (has_cs_spectators) {
            if (ry + row_h <= max_ry) {
                draw_text(sx + 18.0f * ui_s, ry + 4.0f * ui_s, row_text_s,
                          "Spectators", th.text_muted.r, th.text_muted.g, th.text_muted.b, 1.0f);
                ry += row_h;
            }
            for (const auto& e : state.scoreboard) {
                if (e.team == 3u || e.team == 0u) draw_row(e, th.text_secondary.r, th.text_secondary.g, th.text_secondary.b);
            }
        }
        return;
    }

    for (const auto& e : state.scoreboard) {
        f32 tr = e.is_local ? th.accent.r : th.text_primary.r;
        f32 tg = e.is_local ? th.accent.g : th.text_primary.g;
        f32 tb = e.is_local ? th.accent.b : th.text_primary.b;
        if (e.team == 1u)      { tr = 1.0f;  tg = 0.44f; tb = 0.40f; }
        else if (e.team == 2u) { tr = 0.58f; tg = 0.82f; tb = 1.0f;  }
        else if (e.team == 3u) { tr = th.text_muted.r; tg = th.text_muted.g; tb = th.text_muted.b; }
        draw_row(e, tr, tg, tb);
    }
}

} // namespace gsr::ui

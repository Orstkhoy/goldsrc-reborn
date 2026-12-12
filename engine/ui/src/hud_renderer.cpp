#include "gsr/ui/hud_renderer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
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
constexpr u32 kCellSize  = 16;

int ascii_to_cell(char c) noexcept {
    const unsigned char uc = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(c)));
    if (uc < 32 || uc >= 127) return -1;
    // Map ASCII 32..126 to cells 1..95 (cell 0 is reserved solid white block)
    return static_cast<int>(uc - 31);
}

struct MenuWindow {
    std::size_t first_idx = 0;
    std::size_t vis_count = 0;
};

MenuWindow compute_menu_window(
    const MainMenuState& menu,
    f32 screen_h,
    f32 ui_s,
    f32 start_y,
    f32 row_h
) noexcept {
    const f32 footer_y = screen_h - 48.0f * ui_s;
    const f32 avail_h = std::max(0.0f, footer_y - start_y - 8.0f * ui_s);
    const std::size_t max_vis = (row_h > 1e-3f) ? static_cast<std::size_t>(avail_h / row_h) : 0u;
    if (max_vis == 0u || menu.items.empty()) {
        return {0u, 0u};
    }
    if (menu.items.size() <= max_vis) {
        return {0u, menu.items.size()};
    }
    const std::size_t sel = static_cast<std::size_t>(
        std::clamp(menu.selected_index, 0, static_cast<int>(menu.items.size() - 1u))
    );
    std::size_t first = 0u;
    if (sel >= max_vis) {
        first = sel - max_vis + 1u;
    }
    if (first + max_vis > menu.items.size()) {
        first = menu.items.size() - max_vis;
    }
    return {first, max_vis};
}

} // namespace

std::vector<HudSpriteDef> parse_hud_txt(std::string_view text) {
    std::vector<HudSpriteDef> defs;
    std::istringstream iss{std::string(text)};
    std::string line;
    bool first_line = true;

    while (std::getline(iss, line)) {
        // Strip comments
        if (const auto pos = line.find("//"); pos != std::string::npos) {
            line.erase(pos);
        }
        std::istringstream ls(line);
        std::string first_tok;
        if (!(ls >> first_tok)) continue;

        if (first_line) {
            first_line = false;
            // First line of GoldSrc hud.txt is the total sprite count integer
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
    vertices_.reserve(1024);
}

void HudRenderer::build_bitmap_font_atlas() {
    atlas_.width = kAtlasCols * kCellSize;  // 256
    atlas_.height = kAtlasRows * kCellSize; // 128
    atlas_.rgba8.assign(static_cast<std::size_t>(atlas_.width) * atlas_.height * 4u, 0u);

    auto set_px = [&](u32 x, u32 y, u8 a) {
        if (x >= atlas_.width || y >= atlas_.height) return;
        const std::size_t idx = (static_cast<std::size_t>(y) * atlas_.width + x) * 4u;
        atlas_.rgba8[idx + 0] = 255u;
        atlas_.rgba8[idx + 1] = 255u;
        atlas_.rgba8[idx + 2] = 255u;
        atlas_.rgba8[idx + 3] = a;
    };

    // Cell 0: solid white block for FillRGBA quads
    for (u32 y = 0; y < kCellSize; ++y) {
        for (u32 x = 0; x < kCellSize; ++x) {
            set_px(x, y, 255u);
        }
    }

    // Rasterize each 5x7 glyph scaled 2x cleanly into its 16x16 cell (centered at +3,+1)
    for (const auto& g : kGlyphs) {
        const int cell = ascii_to_cell(g.ch);
        if (cell <= 0) continue;
        const u32 cx = (static_cast<u32>(cell) % kAtlasCols) * kCellSize;
        const u32 cy = (static_cast<u32>(cell) / kAtlasCols) * kCellSize;

        for (u32 row = 0; row < 7u; ++row) {
            for (u32 col = 0; col < 5u; ++col) {
                if ((g.rows[row] & (1u << (4u - col))) != 0u) {
                    const u32 px = cx + 3u + col * 2u;
                    const u32 py = cy + 1u + row * 2u;
                    set_px(px + 0, py + 0, 255u);
                    set_px(px + 1, py + 0, 255u);
                    set_px(px + 0, py + 1, 255u);
                    set_px(px + 1, py + 1, 255u);
                }
            }
        }
    }
}

void HudRenderer::begin_frame(f32 screen_w, f32 screen_h) noexcept {
    screen_w_ = std::max(1.0f, screen_w);
    screen_h_ = std::max(1.0f, screen_h);
    vertices_.clear();
    current_vert_limit_ = kMaxHudVerts - kReservedCriticalVerts;
}

void HudRenderer::push_quad(
    f32 x, f32 y, f32 w, f32 h,
    f32 u0, f32 v0, f32 u1, f32 v1,
    f32 r, f32 g, f32 b, f32 a
) {
    if (vertices_.size() + 6u > current_vert_limit_ || vertices_.size() + 6u > kMaxHudVerts) {
        return;
    }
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
}

void HudRenderer::draw_rect(f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, f32 a) {
    // Sample strictly inside cell 0's solid white block
    const f32 u = 8.0f / static_cast<f32>(atlas_.width);
    const f32 v = 8.0f / static_cast<f32>(atlas_.height);
    push_quad(x, y, w, h, u, v, u, v, r, g, b, a);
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
        if (ch == '\r') {
            continue;
        }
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
            const u32 cx = (static_cast<u32>(cell) % kAtlasCols) * kCellSize;
            const u32 cy = (static_cast<u32>(cell) / kAtlasCols) * kCellSize;
            const f32 u0 = (static_cast<f32>(cx) + 0.5f) * inv_w;
            const f32 v0 = (static_cast<f32>(cy) + 0.5f) * inv_h;
            const f32 u1 = (static_cast<f32>(cx + kCellSize) - 0.5f) * inv_w;
            const f32 v1 = (static_cast<f32>(cy + kCellSize) - 0.5f) * inv_h;
            push_quad(cur_x, cur_y, cell_px, cell_px, u0, v0, u1, v1, r, g, b, a);
        }
        cur_x += advance;
    }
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

void HudRenderer::draw_goldsrc_hud(const HudStatusState& state) {
    // Classic Half-Life 1 HEV amber/orange palette
    constexpr f32 kAmbR = 1.00f, kAmbG = 0.68f, kAmbB = 0.14f;
    constexpr f32 kRedR = 1.00f, kRedG = 0.22f, kRedB = 0.14f;

    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 2.0f);

    // Full-screen translucent damage / heal / pickup flash tint
    if (state.flash_a > 0.01f) {
        draw_rect(0.0f, 0.0f, screen_w_, screen_h_, state.flash_r, state.flash_g, state.flash_b, state.flash_a);
    }

    // Muzzle flash warm center pulse
    if (state.muzzle_flash && !state.is_dead) {
        const f32 mf = 44.0f * ui_s;
        draw_rect(screen_w_ * 0.56f - mf * 0.5f, screen_h_ * 0.60f - mf * 0.5f, mf, mf, 1.0f, 0.86f, 0.42f, 0.36f);
    }

    if (state.is_scoped && !state.is_dead) {
        // Authentic Half-Life Crossbow sniper scope reticle
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        const f32 thick = std::max(2.0f, 1.8f * ui_s);
        draw_rect(0.0f, cy - thick * 0.5f, screen_w_, thick, 0.02f, 0.02f, 0.02f, 0.88f);
        draw_rect(cx - thick * 0.5f, 0.0f, thick, screen_h_, 0.02f, 0.02f, 0.02f, 0.88f);
        draw_rect(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f, 1.0f, 0.25f, 0.15f, 0.95f);
    } else if (state.show_crosshair && !state.is_dead) {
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

    // Bottom-left classic Half-Life HEALTH & SUIT bar
    const f32 pad = 22.0f * ui_s;
    const f32 box_h = 46.0f * ui_s;
    const f32 box_w = 290.0f * ui_s;
    const f32 by = screen_h_ - pad - box_h;

    if (!state.is_dead) {
        draw_rect(pad, by, box_w, box_h, 0.04f, 0.05f, 0.07f, 0.58f);
        draw_rect(pad, by, box_w, 2.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.65f);

        const bool low_hp = state.health <= 25;
        const f32 hp_r = low_hp ? kRedR : kAmbR;
        const f32 hp_g = low_hp ? kRedG : kAmbG;
        const f32 hp_b = low_hp ? kRedB : kAmbB;

        draw_text(pad + 12.0f * ui_s, by + 13.0f * ui_s, 1.35f * ui_s,
                  "+ " + std::to_string(state.health), hp_r, hp_g, hp_b, 0.95f);

        // Vertical divider
        draw_rect(pad + 144.0f * ui_s, by + 8.0f * ui_s, 2.0f * ui_s, box_h - 16.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.45f);

        draw_text(pad + 158.0f * ui_s, by + 13.0f * ui_s, 1.35f * ui_s,
                  "HEV " + std::to_string(state.suit), kAmbR, kAmbG, kAmbB, 0.92f);

        // Weapon & Ammo panel (placed cleanly beside HEALTH/HEV so Android bottom-right touch controls never overlap!)
        const f32 ax = pad + box_w + 14.0f * ui_s;
        const f32 aw = 220.0f * ui_s;
        draw_rect(ax, by, aw, box_h, 0.04f, 0.05f, 0.07f, 0.58f);
        draw_rect(ax, by, aw, 2.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.65f);

        draw_text(ax + 10.0f * ui_s, by + 6.0f * ui_s, 0.72f * ui_s,
                  state.weapon_name, kAmbR, kAmbG, kAmbB, 0.85f);

        if (state.is_melee) {
            draw_text(ax + 10.0f * ui_s, by + 22.0f * ui_s, 1.05f * ui_s,
                      "MELEE", kAmbR, kAmbG, kAmbB, 0.92f);
        } else if (state.is_reloading) {
            draw_text(ax + 10.0f * ui_s, by + 22.0f * ui_s, 1.00f * ui_s,
                      "RELOADING...", 1.0f, 0.85f, 0.35f, 0.95f);
        } else if (!state.has_clip) {
            const bool low_ammo = state.ammo_reserve == 0;
            draw_text(ax + 10.0f * ui_s, by + 22.0f * ui_s, 1.15f * ui_s,
                      std::to_string(state.ammo_reserve),
                      low_ammo ? kRedR : kAmbR, low_ammo ? kRedG : kAmbG, low_ammo ? kRedB : kAmbB, 0.95f);
        } else {
            const bool low_ammo = state.ammo_clip == 0;
            std::string ammo_txt = std::to_string(state.ammo_clip) + " | " + std::to_string(state.ammo_reserve);
            if (state.secondary_ammo >= 0) {
                ammo_txt += "  G:" + std::to_string(state.secondary_ammo);
            }
            draw_text(ax + 10.0f * ui_s, by + 22.0f * ui_s, 1.15f * ui_s,
                      ammo_txt,
                      low_ammo ? kRedR : kAmbR, low_ammo ? kRedG : kAmbG, low_ammo ? kRedB : kAmbB, 0.95f);
        }
        if (state.charge_ratio > 0.01f) {
            const f32 cw = aw * std::clamp(state.charge_ratio, 0.0f, 1.0f);
            draw_rect(ax, by - 8.0f * ui_s, aw, 5.0f * ui_s, 0.05f, 0.06f, 0.08f, 0.70f);
            draw_rect(ax, by - 8.0f * ui_s, cw, 5.0f * ui_s, 1.0f, 0.85f, 0.20f, 0.95f);
        }
    }

    if (state.is_dead) {
        const f32 dw = 360.0f * ui_s;
        const f32 dh = 54.0f * ui_s;
        const f32 dx = (screen_w_ - dw) * 0.5f;
        const f32 dy = screen_h_ * 0.44f;
        draw_rect(dx, dy, dw, dh, 0.20f, 0.02f, 0.02f, 0.82f);
        draw_rect(dx, dy, dw, 2.0f * ui_s, kRedR, kRedG, kRedB, 0.95f);
        draw_text(dx + 22.0f * ui_s, dy + 16.0f * ui_s, 1.05f * ui_s,
                  "DEAD - TAP JUMP TO RESPAWN", 1.0f, 0.85f, 0.85f, 0.98f);
    } else if (state.show_use_prompt) {
        // Interactive / movement state prompt near lower-center
        const std::string prompt = "[E] USE";
        const f32 pw = 132.0f * ui_s;
        const f32 ph = 32.0f * ui_s;
        const f32 px = (screen_w_ - pw) * 0.5f;
        const f32 py = screen_h_ * 0.62f;
        draw_rect(px, py, pw, ph, 0.05f, 0.14f, 0.08f, 0.72f);
        draw_text(px + 18.0f * ui_s, py + 8.0f * ui_s, 1.05f * ui_s, prompt, 0.35f, 1.0f, 0.55f, 0.98f);
    } else if (state.on_ladder) {
        draw_text(screen_w_ * 0.5f - 46.0f * ui_s, screen_h_ * 0.64f, 0.95f * ui_s, "LADDER", kAmbR, kAmbG, kAmbB, 0.85f);
    } else if (state.water_level >= 2) {
        draw_text(screen_w_ * 0.5f - 54.0f * ui_s, screen_h_ * 0.64f, 0.95f * ui_s, "SWIMMING", 0.35f, 0.82f, 1.0f, 0.88f);
    }

    // Hitmarker flash on server-confirmed hit/kill
    if (state.hitmarker_alpha > 0.02f) {
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        const f32 a = std::clamp(state.hitmarker_alpha, 0.0f, 1.0f);
        const f32 hr = state.hitmarker_kill ? 1.0f : 1.0f;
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

    // Multiplayer HUD: Mode/Timer/Team Score banner, Ping/Frags badge, NetGraph, Chat Input, Killfeed, Scoreboard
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
        draw_rect(top_x, pad, top_w, 28.0f * ui_s, 0.04f, 0.06f, 0.10f, 0.72f);
        draw_rect(top_x, pad, top_w, 2.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.85f);
        draw_text(top_x + 12.0f * ui_s, pad + 6.0f * ui_s, 0.88f * ui_s, hdr, 0.96f, 0.94f, 0.88f, 0.98f);

        const f32 bw = 270.0f * ui_s;
        const f32 bh = 28.0f * ui_s;
        draw_rect(pad, pad + 38.0f * ui_s, bw, bh, 0.04f, 0.06f, 0.10f, 0.62f);
        draw_rect(pad, pad + 38.0f * ui_s, bw, 2.0f * ui_s, 0.25f, 0.78f, 1.0f, 0.78f);
        std::string badge = "MP  PING " + std::to_string(state.ping_ms) + "MS  F:" + std::to_string(state.frags);
        if (state.mp_spectating) badge += "  [SPEC]";
        draw_text(pad + 10.0f * ui_s, pad + 44.0f * ui_s, 0.84f * ui_s, badge, 0.65f, 0.92f, 1.0f, 0.96f);

        if (state.mp_intermission) {
            const f32 iw = 440.0f * ui_s;
            const f32 ih = 56.0f * ui_s;
            const f32 ix = (screen_w_ - iw) * 0.5f;
            const f32 iy = screen_h_ * 0.16f;
            draw_rect(ix, iy, iw, ih, 0.05f, 0.08f, 0.14f, 0.86f);
            draw_rect(ix, iy, iw, 3.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.95f);
            const std::string win_txt = state.mp_winner_name.empty()
                ? "MATCH COMPLETE - NEXT MAP SOON"
                : ("WINNER: " + state.mp_winner_name);
            draw_text(ix + 18.0f * ui_s, iy + 16.0f * ui_s, 1.05f * ui_s, win_txt, 1.0f, 0.85f, 0.30f, 0.98f);
        }
    }

    // Live NetGraph overlay (net_graph 1)
    if (state.show_net_graph && !state.net_graph_line1.empty()) {
        const f32 nw = 340.0f * ui_s;
        const f32 nh = 44.0f * ui_s;
        const f32 nx = screen_w_ - pad - nw;
        const f32 ny = screen_h_ - pad - nh;
        draw_rect(nx, ny, nw, nh, 0.02f, 0.04f, 0.07f, 0.74f);
        draw_rect(nx, ny, nw, 2.0f * ui_s, 0.25f, 0.90f, 0.55f, 0.85f);
        draw_text(nx + 8.0f * ui_s, ny + 6.0f * ui_s, 0.72f * ui_s, state.net_graph_line1, 0.45f, 1.0f, 0.65f, 0.95f);
        if (!state.net_graph_line2.empty()) {
            draw_text(nx + 8.0f * ui_s, ny + 23.0f * ui_s, 0.72f * ui_s, state.net_graph_line2, 0.78f, 0.90f, 0.98f, 0.92f);
        }
    }

    // v0.8.14 CS $ Money & Weapon Mode Tag (bottom-right above ammo)
    if (!state.is_dead && state.show_money) {
        const f32 mw = 136.0f * ui_s;
        const f32 mh = 28.0f * ui_s;
        const f32 mx = screen_w_ - pad - mw;
        const f32 my = by - mh - 10.0f * ui_s;
        draw_rect(mx, my, mw, mh, 0.04f, 0.07f, 0.05f, 0.68f);
        draw_rect(mx, my, mw, 2.0f * ui_s, 0.30f, 0.95f, 0.45f, 0.85f);
        draw_text(mx + 10.0f * ui_s, my + 6.0f * ui_s, 0.95f * ui_s,
                  "$ " + std::to_string(state.money_amount), 0.35f, 1.0f, 0.48f, 0.98f);
    }
    if (!state.is_dead && !state.weapon_mode_tag.empty()) {
        const f32 tw = 128.0f * ui_s;
        const f32 th = 22.0f * ui_s;
        const f32 tx = screen_w_ - pad - tw;
        const f32 ty = by - (state.show_money ? 68.0f : 34.0f) * ui_s;
        draw_rect(tx, ty, tw, th, 0.05f, 0.06f, 0.09f, 0.68f);
        draw_text(tx + 8.0f * ui_s, ty + 4.0f * ui_s, 0.72f * ui_s,
                  state.weapon_mode_tag, kAmbR, kAmbG, kAmbB, 0.95f);
    }

    // v0.8.14 CS Round Timer & Bomb Planted Banner (top-center)
    if (!state.cs_round_banner.empty()) {
        const f32 rw = std::min(440.0f * ui_s, screen_w_ * 0.65f);
        const f32 rh = 28.0f * ui_s;
        const f32 rx = (screen_w_ - rw) * 0.5f;
        const f32 ry = state.is_multiplayer ? 42.0f * ui_s : 10.0f * ui_s;
        const f32 br = state.cs_bomb_planted ? 0.95f : kAmbR;
        const f32 bg = state.cs_bomb_planted ? 0.20f : kAmbG;
        const f32 bb = state.cs_bomb_planted ? 0.18f : kAmbB;
        draw_rect(rx, ry, rw, rh, 0.04f, 0.05f, 0.08f, 0.76f);
        draw_rect(rx, ry, rw, 2.0f * ui_s, br, bg, bb, 0.90f);
        draw_text(rx + 12.0f * ui_s, ry + 7.0f * ui_s, 0.78f * ui_s, state.cs_round_banner, br, bg, bb, 0.98f);
    }

    // v0.8.14 Mod Weapon Slot Bar (bottom-center)
    if (!state.is_dead && !state.weapon_slots_bar.empty()) {
        const std::size_t n = std::min<std::size_t>(state.weapon_slots_bar.size(), 5u);
        const f32 item_w = 104.0f * ui_s;
        const f32 gap_w = 6.0f * ui_s;
        const f32 total_w = static_cast<f32>(n) * item_w + static_cast<f32>(n > 0 ? n - 1 : 0) * gap_w;
        const f32 sx = (screen_w_ - total_w) * 0.5f;
        const f32 sy = screen_h_ - pad - 24.0f * ui_s;
        for (std::size_t i = 0; i < n; ++i) {
            const bool active = (static_cast<int>(i) == state.active_slot_bar_index);
            const f32 ix = sx + static_cast<f32>(i) * (item_w + gap_w);
            draw_rect(ix, sy, item_w, 24.0f * ui_s, 0.04f, 0.05f, 0.08f, active ? 0.82f : 0.45f);
            if (active) {
                draw_rect(ix, sy, item_w, 2.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.95f);
            }
            draw_text(ix + 6.0f * ui_s, sy + 6.0f * ui_s, 0.66f * ui_s,
                      state.weapon_slots_bar[i],
                      active ? 1.0f : 0.75f, active ? 0.88f : 0.78f, active ? 0.35f : 0.82f, active ? 0.98f : 0.80f);
        }
    }

    // v0.8.14 Counter-Strike Buy Menu Overlay (B key)
    if (state.buy_menu_open && !state.buy_menu_items.empty()) {
        const f32 bw = std::min(460.0f * ui_s, screen_w_ * 0.72f);
        const f32 row_h = 26.0f * ui_s;
        const std::size_t max_rows = std::min<std::size_t>(state.buy_menu_items.size(), 12u);
        const f32 bh = 46.0f * ui_s + static_cast<f32>(max_rows) * row_h + 28.0f * ui_s;
        const f32 bx = (screen_w_ - bw) * 0.5f;
        const f32 by_m = (screen_h_ - bh) * 0.5f;
        draw_rect(bx, by_m, bw, bh, 0.03f, 0.04f, 0.07f, 0.88f);
        draw_rect(bx, by_m, bw, 3.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.95f);
        const std::string title = state.buy_menu_title.empty() ? "BUY MENU" : state.buy_menu_title;
        draw_text(bx + 14.0f * ui_s, by_m + 12.0f * ui_s, 0.96f * ui_s, title, kAmbR, kAmbG, kAmbB, 0.98f);
        for (std::size_t i = 0; i < max_rows; ++i) {
            const bool sel = (static_cast<int>(i) == state.buy_menu_selected);
            const f32 ry = by_m + 42.0f * ui_s + static_cast<f32>(i) * row_h;
            if (sel) {
                draw_rect(bx + 8.0f * ui_s, ry, bw - 16.0f * ui_s, row_h - 2.0f * ui_s, 0.28f, 0.20f, 0.06f, 0.72f);
            }
            draw_text(bx + 16.0f * ui_s, ry + 5.0f * ui_s, 0.78f * ui_s,
                      state.buy_menu_items[i],
                      sel ? 1.0f : 0.88f, sel ? 0.92f : 0.90f, sel ? 0.45f : 0.92f, 0.98f);
        }
        draw_text(bx + 14.0f * ui_s, by_m + bh - 22.0f * ui_s, 0.66f * ui_s,
                  "UP/DOWN + ENTER TO BUY  |  B / ESC CLOSE", 0.72f, 0.76f, 0.82f, 0.90f);
    }

    // Live In-Game Chat Input Bar (Y = All Chat, U = Team Chat)
    if (state.chat_input_open) {
        const f32 ci_w = std::min(520.0f * ui_s, screen_w_ * 0.52f);
        const f32 ci_h = 28.0f * ui_s;
        const f32 ci_y = by - ci_h - 8.0f * ui_s;
        draw_rect(pad, ci_y, ci_w, ci_h, 0.04f, 0.06f, 0.10f, 0.86f);
        draw_rect(pad, ci_y, ci_w, 2.0f * ui_s, state.chat_input_team ? 0.30f : kAmbR, state.chat_input_team ? 0.78f : kAmbG, state.chat_input_team ? 1.0f : kAmbB, 0.95f);
        const std::string prompt = (state.chat_input_team ? "TEAM: " : "SAY: ") + state.chat_input_text + "_";
        draw_text(pad + 8.0f * ui_s, ci_y + 6.0f * ui_s, 0.84f * ui_s, prompt, 0.98f, 0.96f, 0.90f, 0.98f);
    }

    if (!state.chat_lines.empty()) {
        const f32 line_h = 18.0f * ui_s;
        const std::size_t n = std::min<std::size_t>(state.chat_lines.size(), 5u);
        const f32 ch_h = static_cast<f32>(n) * line_h + 12.0f * ui_s;
        const f32 ch_y = by - ch_h - 10.0f * ui_s;
        const f32 ch_w = std::min(520.0f * ui_s, screen_w_ * 0.48f);
        draw_rect(pad, ch_y, ch_w, ch_h, 0.03f, 0.04f, 0.06f, 0.52f);
        const std::size_t start = state.chat_lines.size() - n;
        for (std::size_t i = 0; i < n; ++i) {
            draw_text(pad + 8.0f * ui_s, ch_y + 6.0f * ui_s + static_cast<f32>(i) * line_h,
                      0.82f * ui_s, state.chat_lines[start + i], 0.92f, 0.94f, 0.98f, 0.94f);
        }
    }

    if (!state.kill_feed.empty()) {
        const f32 line_h = 20.0f * ui_s;
        const std::size_t n = std::min<std::size_t>(state.kill_feed.size(), 4u);
        const f32 kf_w = std::min(340.0f * ui_s, screen_w_ - pad * 2.0f);
        const f32 kf_x = screen_w_ - pad - kf_w;
        const f32 kf_y = 76.0f * ui_s;
        const std::size_t start = state.kill_feed.size() - n;
        for (std::size_t i = 0; i < n; ++i) {
            const f32 y = kf_y + static_cast<f32>(i) * (line_h + 4.0f * ui_s);
            draw_rect(kf_x, y, kf_w, line_h, 0.14f, 0.03f, 0.03f, 0.65f);
            draw_text(kf_x + 8.0f * ui_s, y + 3.0f * ui_s, 0.80f * ui_s,
                      state.kill_feed[start + i], 1.0f, 0.78f, 0.38f, 0.96f);
        }
    }

    // Live Viewmodel / Engine Diagnostic Overlay (enabled via `vm_debug 1` or Settings & Tools menu)
    if (!state.debug_lines.empty()) {
        const f32 line_h = 18.0f * ui_s;
        const f32 dw = std::min(680.0f * ui_s, screen_w_ - pad * 2.0f);
        const f32 dh = static_cast<f32>(state.debug_lines.size()) * line_h + 16.0f * ui_s;
        const f32 dx = pad;
        const f32 dy = pad + (state.is_multiplayer ? 72.0f * ui_s : 8.0f * ui_s);
        draw_rect(dx, dy, dw, dh, 0.03f, 0.05f, 0.08f, 0.80f);
        draw_rect(dx, dy, dw, 2.0f * ui_s, 0.28f, 0.90f, 0.62f, 0.92f);
        for (std::size_t i = 0; i < state.debug_lines.size(); ++i) {
            const bool hdr = (i == 0);
            draw_text(
                dx + 10.0f * ui_s,
                dy + 8.0f * ui_s + static_cast<f32>(i) * line_h,
                (hdr ? 0.86f : 0.78f) * ui_s,
                state.debug_lines[i],
                hdr ? 0.35f : 0.88f,
                hdr ? 1.00f : 0.92f,
                hdr ? 0.68f : 0.96f,
                0.96f
            );
        }
    }

    if (state.show_scoreboard && !state.scoreboard.empty()) {
        const f32 sb_w = std::min(560.0f * ui_s, screen_w_ * 0.86f);
        const f32 row_h = 24.0f * ui_s;
        const f32 sb_h = (static_cast<f32>(state.scoreboard.size()) + 2.4f) * row_h;
        const f32 sx = (screen_w_ - sb_w) * 0.5f;
        const f32 sy = (screen_h_ - sb_h) * 0.5f;

        draw_rect(sx, sy, sb_w, sb_h, 0.03f, 0.05f, 0.08f, 0.84f);
        draw_rect(sx, sy, sb_w, 3.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.90f);
        draw_text(sx + 16.0f * ui_s, sy + 10.0f * ui_s, 0.95f * ui_s,
                  "GOLDSRC REBORN SCOREBOARD", kAmbR, kAmbG, kAmbB, 0.98f);
        draw_text(sx + 16.0f * ui_s, sy + row_h + 6.0f * ui_s, 0.80f * ui_s,
                  "PLAYER", 0.72f, 0.78f, 0.86f, 0.90f);
        draw_text(sx + sb_w - 220.0f * ui_s, sy + row_h + 6.0f * ui_s, 0.80f * ui_s,
                  "FRAGS", 0.72f, 0.78f, 0.86f, 0.90f);
        draw_text(sx + sb_w - 140.0f * ui_s, sy + row_h + 6.0f * ui_s, 0.80f * ui_s,
                  "DEATHS", 0.72f, 0.78f, 0.86f, 0.90f);
        draw_text(sx + sb_w - 64.0f * ui_s, sy + row_h + 6.0f * ui_s, 0.80f * ui_s,
                  "PING", 0.72f, 0.78f, 0.86f, 0.90f);

        for (std::size_t i = 0; i < state.scoreboard.size(); ++i) {
            const auto& e = state.scoreboard[i];
            const f32 ry = sy + (static_cast<f32>(i) + 2.0f) * row_h + 4.0f * ui_s;
            if (e.is_local) {
                draw_rect(sx + 8.0f * ui_s, ry - 2.0f * ui_s, sb_w - 16.0f * ui_s, row_h, 0.95f, 0.62f, 0.12f, 0.20f);
            }
            f32 tr = e.is_local ? 1.0f : 0.90f;
            f32 tg = e.is_local ? 0.82f : 0.92f;
            f32 tb = e.is_local ? 0.35f : 0.95f;
            std::string display_name = e.name;
            if (e.team == 1) {
                tr = 1.0f; tg = 0.42f; tb = 0.38f;
                display_name = "[RED] " + display_name;
            } else if (e.team == 2) {
                tr = 0.42f; tg = 0.74f; tb = 1.0f;
                display_name = "[BLU] " + display_name;
            } else if (e.team == 3) {
                tr = 0.65f; tg = 0.70f; tb = 0.75f;
                display_name = "[SPEC] " + display_name;
            }
            draw_text(sx + 16.0f * ui_s, ry + 3.0f * ui_s, 0.84f * ui_s, display_name, tr, tg, tb, 0.96f);
            draw_text(sx + sb_w - 210.0f * ui_s, ry + 3.0f * ui_s, 0.84f * ui_s, std::to_string(e.frags), tr, tg, tb, 0.96f);
            draw_text(sx + sb_w - 130.0f * ui_s, ry + 3.0f * ui_s, 0.84f * ui_s, std::to_string(e.deaths), tr, tg, tb, 0.96f);
            draw_text(sx + sb_w - 60.0f * ui_s, ry + 3.0f * ui_s, 0.84f * ui_s, std::to_string(e.ping_ms), tr, tg, tb, 0.96f);
        }
    }
}

void HudRenderer::draw_main_menu(const MainMenuState& menu) {
    if (!menu.visible) return;
    const std::size_t prev_limit = current_vert_limit_;
    current_vert_limit_ = kMaxHudVerts;

    constexpr f32 kAmbR = 1.00f, kAmbG = 0.64f, kAmbB = 0.12f;
    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 1.85f);

    // Classic Half-Life PC backdrop (opaque dark charcoal on startup, translucent dark tint when paused in-game)
    draw_rect(0.0f, 0.0f, screen_w_, screen_h_, 0.04f, 0.045f, 0.055f, menu.in_game ? 0.72f : 1.0f);

    // Subtle industrial left accent bar + horizontal header rule
    const f32 left_x = 76.0f * ui_s;
    const f32 accent_h = std::max(0.0f, screen_h_ - 136.0f * ui_s);
    if (accent_h > 0.0f) {
        draw_rect(left_x - 24.0f * ui_s, 68.0f * ui_s, 4.0f * ui_s, accent_h, kAmbR, kAmbG, kAmbB, 0.70f);
    }

    // Bold Half-Life PC Title
    draw_text(left_x, 72.0f * ui_s, 3.10f * ui_s, menu.title, kAmbR, kAmbG, kAmbB, 0.98f);
    draw_text(left_x + 4.0f * ui_s, 128.0f * ui_s, 1.00f * ui_s, menu.subtitle, 0.76f, 0.80f, 0.86f, 0.88f);
    draw_rect(left_x, 154.0f * ui_s, std::min(560.0f * ui_s, screen_w_ * 0.65f), 2.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.55f);

    // Folder status badge
    if (!menu.folder_status.empty()) {
        draw_text(left_x, 168.0f * ui_s, 0.85f * ui_s, menu.folder_status, 0.72f, 0.82f, 0.90f, 0.90f);
    }

    // Left-aligned classic Half-Life interactive menu items (adaptive row height + clamped above footer)
    const bool compact = (menu.items.size() > 7u);
    const f32 start_y = (compact ? 204.0f : 224.0f) * ui_s;
    const f32 row_h = (compact ? 36.0f : 44.0f) * ui_s;
    const f32 text_s = (compact ? 1.12f : 1.32f) * ui_s;
    const f32 item_w = std::min(540.0f * ui_s, screen_w_ * 0.68f);

    const MenuWindow win = compute_menu_window(menu, screen_h_, ui_s, start_y, row_h);
    for (std::size_t row = 0; row < win.vis_count; ++row) {
        const std::size_t i = win.first_idx + row;
        const bool sel = (static_cast<int>(i) == menu.selected_index);
        const f32 y = start_y + static_cast<f32>(row) * row_h;
        if (sel) {
            draw_rect(left_x - 10.0f * ui_s, y - 4.0f * ui_s, item_w, row_h - 6.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.18f);
            draw_rect(left_x - 10.0f * ui_s, y - 4.0f * ui_s, 4.0f * ui_s, row_h - 6.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.95f);
        }
        draw_text(
            left_x + (sel ? 8.0f * ui_s : 0.0f),
            y + (compact ? 4.0f : 6.0f) * ui_s,
            text_s,
            menu.items[i],
            sel ? 1.0f : 0.84f,
            sel ? 0.80f : 0.86f,
            sel ? 0.30f : 0.90f,
            sel ? 1.0f : 0.85f
        );
    }

    // Footer hint line
    if (!menu.hint_line.empty()) {
        draw_text(left_x, screen_h_ - 48.0f * ui_s, 0.82f * ui_s, menu.hint_line, 0.62f, 0.68f, 0.74f, 0.85f);
    }

    current_vert_limit_ = prev_limit;
}

int HudRenderer::hit_test_main_menu(const MainMenuState& menu, f32 mouse_x, f32 mouse_y) const noexcept {
    if (!menu.visible || menu.items.empty()) return -1;
    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 1.85f);
    const f32 left_x = 66.0f * ui_s;
    const bool compact = (menu.items.size() > 7u);
    const f32 item_w = std::min(540.0f * ui_s, screen_w_ * 0.68f);
    if (mouse_x < left_x || mouse_x > left_x + item_w) return -1;

    const f32 draw_start_y = (compact ? 204.0f : 224.0f) * ui_s;
    const f32 hit_start_y = (compact ? 200.0f : 220.0f) * ui_s;
    const f32 row_h = (compact ? 36.0f : 44.0f) * ui_s;
    if (mouse_y < hit_start_y) return -1;

    const MenuWindow win = compute_menu_window(menu, screen_h_, ui_s, draw_start_y, row_h);
    const int row = static_cast<int>((mouse_y - hit_start_y) / row_h);
    if (row < 0 || static_cast<std::size_t>(row) >= win.vis_count) return -1;
    return static_cast<int>(win.first_idx + static_cast<std::size_t>(row));
}

void HudRenderer::draw_console_overlay(std::span<const std::string> history, std::string_view input_line) {
    const std::size_t prev_limit = current_vert_limit_;
    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 1.75f);
    const f32 h = screen_h_ * 0.44f;

    // Reserve critical budget for console chrome + input prompt so long history never truncates them
    constexpr std::size_t kPromptReserveVerts = 600u;
    current_vert_limit_ = kMaxHudVerts;
    draw_rect(0.0f, 0.0f, screen_w_, h, 0.04f, 0.05f, 0.08f, 0.86f);
    draw_rect(0.0f, h - 2.0f * ui_s, screen_w_, 2.0f * ui_s, 1.0f, 0.68f, 0.14f, 0.9f);

    draw_text(14.0f * ui_s, 10.0f * ui_s, 0.95f * ui_s,
              "GOLDSRC REBORN CONSOLE (" GSR_VERSION_LABEL ")", 1.0f, 0.72f, 0.20f, 0.95f);

    // Draw history lines within the non-reserved budget
    current_vert_limit_ = (kMaxHudVerts > kPromptReserveVerts) ? (kMaxHudVerts - kPromptReserveVerts) : kMaxHudVerts;
    const f32 line_h = 18.0f * ui_s;
    const int max_lines = std::max(1, static_cast<int>((h - 62.0f * ui_s) / line_h));
    const std::size_t start_idx = (history.size() > static_cast<std::size_t>(max_lines))
                                      ? (history.size() - static_cast<std::size_t>(max_lines))
                                      : 0u;
    f32 y = 34.0f * ui_s;
    for (std::size_t i = start_idx; i < history.size(); ++i) {
        if (vertices_.size() + 6u > current_vert_limit_) break;
        draw_text(14.0f * ui_s, y, 0.85f * ui_s, history[i], 0.85f, 0.88f, 0.92f, 0.92f);
        y += line_h;
    }

    // Lift cap to full kMaxHudVerts for the input prompt
    current_vert_limit_ = kMaxHudVerts;
    draw_text(14.0f * ui_s, h - 24.0f * ui_s, 0.95f * ui_s,
              "] " + std::string(input_line) + "_", 1.0f, 0.85f, 0.35f, 1.0f);

    current_vert_limit_ = prev_limit;
}

} // namespace gsr::ui

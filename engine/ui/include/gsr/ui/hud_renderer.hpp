#pragma once

#include "gsr/core/types.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::ui {

struct HudVertex {
    f32 pos[2];
    f32 uv[2];
    f32 color[4];
};

struct HudSpriteDef {
    std::string name;
    i32 resolution = 640;
    std::string sprite_file;
    i32 x = 0;
    i32 y = 0;
    i32 width = 0;
    i32 height = 0;
};

struct HudFontAtlas {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
};

struct HudScoreEntry {
    std::string name;
    int frags = 0;
    int deaths = 0;
    int ping_ms = 0;
    u8 team = 0; // 0=None, 1=Red, 2=Blue, 3=Spectator
    bool is_local = false;
};

struct HudStatusState {
    int health = 100;
    int suit = 25;
    int ammo_clip = 17;
    int ammo_reserve = 68;
    bool is_melee = false;
    bool has_clip = true;
    int secondary_ammo = -1;
    bool is_scoped = false;
    f32 charge_ratio = 0.0f;
    bool is_reloading = false;
    bool muzzle_flash = false;
    bool is_dead = false;
    std::string weapon_name = "9MM HANDGUN";
    f32 flash_r = 0.0f;
    f32 flash_g = 0.0f;
    f32 flash_b = 0.0f;
    f32 flash_a = 0.0f;
    bool show_crosshair = true;
    bool show_use_prompt = false;
    bool on_ladder = false;
    int water_level = 0;
    bool noclip = false;
    bool console_open = false;
    bool is_multiplayer = false;
    int ping_ms = 0;
    int frags = 0;
    int deaths = 0;
    bool show_scoreboard = false;
    std::vector<HudScoreEntry> scoreboard;
    std::vector<std::string> chat_lines;
    std::vector<std::string> kill_feed;
    std::string map_label;
    std::vector<std::string> debug_lines;
    std::string mp_mode_label;
    int mp_time_remaining_s = 0;
    int mp_frag_limit = 0;
    int mp_red_score = 0;
    int mp_blue_score = 0;
    bool mp_intermission = false;
    std::string mp_winner_name;
    bool mp_spectating = false;
    f32 hitmarker_alpha = 0.0f;
    bool hitmarker_kill = false;
    bool chat_input_open = false;
    bool chat_input_team = false;
    std::string chat_input_text;
    bool show_net_graph = false;
    std::string net_graph_line1;
    std::string net_graph_line2;

    // v0.8.14 Universal Mod & Counter-Strike 1.6 HUD additions
    f32 crosshair_gap_px = 4.0f;
    bool crosshair_green = false;
    bool show_money = false;
    int money_amount = 800;
    std::string weapon_mode_tag; // e.g. "SILENCED", "BURST", "2X", "6X"
    std::vector<std::string> weapon_slots_bar; // e.g. "[1] AK-47", "[2] USP", "[3] KNIFE"
    int active_slot_bar_index = -1;
    std::string cs_round_banner; // e.g. "ROUND 1  |  01:55  |  CT 0 - T 0"
    bool cs_bomb_planted = false;
    bool buy_menu_open = false;
    std::string buy_menu_title;
    std::vector<std::string> buy_menu_items;
    int buy_menu_selected = 0;
};

struct MainMenuState {
    bool visible = false;
    bool in_game = false;
    std::string title = "HALF-LIFE";
    std::string subtitle = "GOLDSRC REBORN";
    std::string folder_status;
    std::string hint_line;
    std::vector<std::string> items;
    int selected_index = 0;
};

// Parses classic GoldSrc `sprites/hud.txt` sprite atlas definitions.
[[nodiscard]] std::vector<HudSpriteDef> parse_hud_txt(std::string_view text);

// Clean-room 2D orthographic HUD & crisp bitmap font batcher.
// Renders all 2D quads (crosshair, classic Half-Life amber HUD, console overlay,
// and ClientBridge FillRGBA/DrawConsoleString calls) in a single Vulkan draw call!
class HudRenderer {
public:
    static constexpr std::size_t kMaxHudVerts = 8192u;
    static constexpr std::size_t kReservedCriticalVerts = 1536u;

    HudRenderer();

    [[nodiscard]] const HudFontAtlas& font_atlas() const noexcept { return atlas_; }

    void begin_frame(f32 screen_w, f32 screen_h) noexcept;
    void draw_rect(f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, f32 a);
    void draw_text(f32 x, f32 y, f32 scale, std::string_view text, f32 r, f32 g, f32 b, f32 a);

    void draw_crosshair(f32 r = 1.0f, f32 g = 0.72f, f32 b = 0.16f, f32 a = 0.90f);
    void draw_goldsrc_hud(const HudStatusState& state);
    void draw_main_menu(const MainMenuState& menu);
    [[nodiscard]] int hit_test_main_menu(const MainMenuState& menu, f32 mouse_x, f32 mouse_y) const noexcept;
    void draw_console_overlay(std::span<const std::string> history, std::string_view input_line);

    [[nodiscard]] const std::vector<HudVertex>& vertices() const noexcept { return vertices_; }
    [[nodiscard]] f32 screen_width() const noexcept { return screen_w_; }
    [[nodiscard]] f32 screen_height() const noexcept { return screen_h_; }

private:
    void build_bitmap_font_atlas();
    void push_quad(f32 x, f32 y, f32 w, f32 h, f32 u0, f32 v0, f32 u1, f32 v1, f32 r, f32 g, f32 b, f32 a);

    HudFontAtlas atlas_{};
    std::vector<HudVertex> vertices_;
    std::size_t current_vert_limit_ = kMaxHudVerts - kReservedCriticalVerts;
    f32 screen_w_ = 1280.0f;
    f32 screen_h_ = 720.0f;
};

} // namespace gsr::ui

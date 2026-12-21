#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/vgui_resources.hpp"
#include "gsr/ui/ui_font.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::ui {

struct HudVertex {
    f32 pos[2];
    f32 uv[2];
    f32 color[4];
};

// Matches gsr::rhi::UiTextureSlot without coupling gsr_ui to gsr_rhi.
enum class HudTexSlot : u8 {
    Font = 0,
    Background = 1,
    HudSprites = 2,
    Preview = 3
};

struct HudBatch {
    u32 first_vertex = 0;
    u32 vertex_count = 0;
    HudTexSlot texture = HudTexSlot::Font;
    bool additive = false;
    bool has_clip = false;
    u32 clip_x = 0;
    u32 clip_y = 0;
    u32 clip_w = 0;
    u32 clip_h = 0;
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
    u8 team = 0; // 0=None, 1=Terrorist/Red, 2=CT/Blue, 3=Spectator
    bool is_local = false;
    bool is_dead = false;
    bool is_bot = false;
    bool is_bounty_target = false;
};

struct HudKillFeedEntry {
    std::string killer;
    std::string victim;
    std::string weapon_sprite;    // Primary GoldSrc hud.txt sprite (e.g. "d_ak47", "d_m4a1", "d_crowbar")
    std::string weapon_alt_sprite;// Alternate hud.txt sprite (e.g. "d_rpg", "d_skull")
    std::string weapon_fallback;  // Compact clean fallback tag when sprites are absent (e.g. "AK-47", "M4A1")
    bool headshot = false;
    u8 killer_team = 0;           // 0=None/HL1, 1=T/Red, 2=CT/Blue
    u8 victim_team = 0;           // 0=None/HL1, 1=T/Red, 2=CT/Blue
    f32 alpha = 1.0f;             // 0..1 smooth fade-out near expiry
};

struct HudPickupNotice {
    std::string sprite_name; // e.g. "weapon_9mmar_weapon", "weapon_9mmar_ammo", "cross", "suit_full"
    int count = -1;          // >= 0 draws ammo count alongside sprite
    f32 alpha = 1.0f;        // 0..1 fade-out
};

struct DeathNoticeWeaponInfo {
    std::string sprite_name;
    std::string alt_sprite;
    std::string short_label;
};

// Maps a GoldSrc weapon classname or display name (CS 1.6 or HL1) to its original sprites/hud.txt
// death-notice sprite (`d_*`) and compact fallback badge.
[[nodiscard]] DeathNoticeWeaponInfo resolve_death_notice_weapon(
    std::string_view weapon_classname_or_name,
    bool is_cstrike
);

// Sorts scoreboard rows by frags descending, deaths ascending, local player first on ties, then name.
void sort_scoreboard_entries(std::vector<HudScoreEntry>& entries) noexcept;

// Computes clean canonical GoldSrc 640x480 HUD scale factor (avoids fractional scanline moire).
[[nodiscard]] f32 compute_goldsrc_hud_scale(f32 screen_w, f32 screen_h, f32 override_scale = 0.0f) noexcept;

struct HudRadarBlip {
    f32 rel_x = 0.0f;
    f32 rel_y = 0.0f;
    u8 kind = 0; // 0=teammate green, 1=planted/dropped C4 red, 2=hostage blue, 3=enemy red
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
    bool bounty_coalition_active = false;
    std::vector<HudScoreEntry> scoreboard;
    std::vector<std::string> chat_lines;
    std::vector<std::string> kill_feed;
    std::vector<HudKillFeedEntry> kill_feed_entries;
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
    std::string spectator_mode_label;
    std::string spectator_target_name;
    int spectator_target_hp = 0;
    u8 spectator_target_team = 0; // 1=T, 2=CT
    f32 hitmarker_alpha = 0.0f;
    bool hitmarker_kill = false;
    bool chat_input_open = false;
    bool chat_input_team = false;
    std::string chat_input_text;
    bool show_fps_counter = false;
    f32 current_fps = 0.0f;
    bool show_net_graph = false;
    int net_graph_mode = 0; // 0=off, 1=compact text+bar graph, 2=detailed text+frame/packet graph, 3=classic GoldSrc text-only
    std::string net_graph_line1;
    std::string net_graph_line2;
    std::string net_graph_line3;
    std::array<f32, 64> net_graph_frametimes_ms{};
    u32 net_graph_sample_count = 0;

    // Original Half-Life 1 & Counter-Strike 1.6 HUD state
    bool is_cstrike = false;
    bool has_suit = true;
    bool has_helmet = false;
    bool has_defuse_kit = false;
    f32 crosshair_gap_px = 4.0f;
    bool crosshair_green = false;
    bool show_money = false;
    int money_amount = 800;
    std::string weapon_mode_tag; // e.g. "SILENCED", "BURST", "2X", "6X"
    std::string weapon_sprite_name; // e.g. "weapon_crowbar", "weapon_9mmar" for weapon_*.txt lookup
    struct WeaponBucketItem {
        std::string label;
        std::string sprite;
        f32 ammo_ratio = 1.0f;
        bool active = false;
        f32 secondary_ammo_ratio = -1.0f;
        bool out_of_ammo = false;
    };
    std::vector<std::string> weapon_slots_bar;
    std::vector<std::string> weapon_slots_sprites;
    std::vector<f32> weapon_slots_ammo_ratio;
    int active_slot_bar_index = -1;
    std::array<std::vector<WeaponBucketItem>, 5> weapon_buckets{};
    int active_weapon_bucket = -1; // 0..4
    bool show_weapon_buckets = true; // True for standalone HUD structs; transient during live Engine weapon selection
    f32 weapon_buckets_alpha = 1.0f;
    bool show_flashlight = false;
    bool flashlight_on = false;
    int flashlight_battery = 100; // 0..100
    f32 hud_scale_override = 0.0f;
    std::vector<HudPickupNotice> pickup_history;

    std::string cs_round_banner;
    int cs_round_time_s = 115;
    int cs_ct_score = 0;
    int cs_t_score = 0;
    bool cs_bomb_planted = false;
    f32 player_yaw_rad = 0.0f;

    // CS 1.6 objective icons, plant/defuse bar, live radar blips & voice chat indicators
    bool in_buyzone = false;
    bool in_bomb_site = false;
    bool has_c4 = false;
    f32 action_progress = 0.0f; // 0..1 for C4 plant/defuse bar
    std::string action_progress_label; // e.g. "PLANTING C4...", "DEFUSING C4..."
    std::vector<HudRadarBlip> radar_blips;
    bool voice_transmitting = false;
    std::vector<std::string> voice_speakers;
    int hostages_remaining = 0;
    int hostages_rescued = 0;

    // Categorized CS 1.6 VGUI Buy Menu (B + Mouse / 1..8)
    bool buy_menu_open = false;
    int buy_menu_category = 0;
    std::string buy_menu_title;
    std::vector<std::string> buy_menu_items;
    std::vector<bool> buy_menu_affordable;
    int buy_menu_selected = 0;
    int buy_menu_quick_hover = -1; // 0=AutoBuy, 1=ReBuy, 2=PriAmmo, 3=SecAmmo
    std::string buy_preview_name;
    std::string buy_preview_price;
    std::string buy_preview_clip;
    std::string buy_preview_caliber;
    std::string buy_preview_origin;
    std::string buy_preview_rof;
    std::string buy_preview_weight;
    std::string buy_preview_special;

    // CS 1.6 Team Select Menu (M), Class Select, Radio (Z/X/C) & Crosshair/FastSwitch CVars
    bool team_menu_open = false;
    int team_menu_selected = 0;
    u8 player_team = 2; // 1=T, 2=CT, 3=Spec
    bool class_menu_open = false;
    int class_menu_selected = 0;
    int radio_menu_page = 0; // 0=closed, 1..3=radio1..3
    int radio_menu_selected = 0;
    bool has_custom_crosshair_color = false;
    f32 crosshair_r = 0.20f;
    f32 crosshair_g = 0.98f;
    f32 crosshair_b = 0.20f;
    f32 crosshair_a = 0.85f;
    f32 crosshair_arm_scale = 1.0f;
    bool weapon_bucket_preview_open = false;
    int preview_weapon_bucket = -1;
    int preview_weapon_item = -1;
};

struct MainMenuState {
    bool visible = false;
    bool in_game = false;
    bool is_cstrike = false;
    bool is_dialog = false; // false = bottom-left original GameMenu.res over TGA background; true = centered dialog
    bool is_launcher = false; // Neutral GoldSrc Reborn game launcher UI (not CS/HL1 themed)
    std::string title = "HALF-LIFE";
    std::string subtitle = "GOLDSRC REBORN";
    std::string dialog_title;
    std::string folder_status;
    std::string hint_line;
    std::vector<std::string> items;
    std::vector<std::string> commands; // Optional parallel GameMenu.res commands
    int selected_index = 0;
};

enum class LauncherTab : u8 {
    Library = 0,
    Friends = 1,
    Graphics = 2,
    BugReport = 3
};

struct LauncherGameCard {
    std::string dir_name;
    std::string display_name;
    std::string folder_path;
    std::size_t map_count = 0;
};

struct LauncherFriendEntry {
    std::string account_id;
    std::string display_name;
    std::string status_text;
    std::string current_map;
    std::string join_address;
    u8 presence = 0; // 0=Offline, 1=Online, 2=InMenu, 3=InMatch, 4=InCoop
};

struct LauncherRequestEntry {
    std::string from_account_id;
    std::string from_name;
};

struct LauncherGraphicRow {
    std::string label;
    std::string value;
    bool highlight = false;
};

struct LauncherState {
    bool visible = false;
    LauncherTab active_tab = LauncherTab::Library;
    std::string version_label = "v0.11.2";
    std::string backend_name = "DirectX 12";
    std::string resolution_label = "1280x720";
    std::string display_mode_label = "Windowed";
    std::string platform_label = "Windows x64";
    std::string root_folder_label;
    std::string status_notice;
    std::string last_map_label;
    std::string last_pos_label;

    // Library tab
    std::vector<LauncherGameCard> games;
    int selected_game = 0;

    // Friends tab
    std::string local_account_id = "Player#0000";
    std::string local_display_name = "Player";
    bool relay_connected = false;
    bool add_friend_input_active = false;
    bool edit_name_input_active = false;
    std::string add_friend_input;
    std::vector<LauncherFriendEntry> friends;
    std::vector<LauncherRequestEntry> incoming_requests;

    // Graphics tab
    std::vector<LauncherGraphicRow> gfx_left;
    std::vector<LauncherGraphicRow> gfx_right;

    // Hover state updated on mouse move for crisp visual feedback
    f32 mouse_x = -1.0f;
    f32 mouse_y = -1.0f;
};

enum class LauncherHitKind : u8 {
    Nothing = 0,
    TabLibrary,
    TabFriends,
    TabGraphics,
    TabBugReport,
    SidebarBrowseFolder,
    SidebarQuit,
    PlaySelectedGame,
    SelectGameCard,       // index = game index
    AutoDetectSteam,
    CopyFriendTag,
    ToggleEditName,
    ToggleAddFriend,
    SubmitAddFriend,
    CancelAddFriend,
    AcceptFriendRequest,  // index = request index
    DeclineFriendRequest, // index = request index
    FriendJoin,           // index = friend index
    FriendInvite,         // index = friend index
    FriendRemove,         // index = friend index
    GfxLeftRow,           // index = row index
    GfxRightRow,          // index = row index
    GfxResetEngine,
    BugSaveReport,
    BugOpenGitHub,
    BugCopySysInfo
};

struct LauncherHit {
    LauncherHitKind kind = LauncherHitKind::Nothing;
    int index = -1;
};

// Parses classic GoldSrc `sprites/hud.txt` sprite atlas definitions.
[[nodiscard]] std::vector<HudSpriteDef> parse_hud_txt(std::string_view text);

// Clean-room 2D orthographic GoldSrc HUD & Modern Dark-Glass UI batcher.
class HudRenderer {
public:
    static constexpr std::size_t kMaxHudVerts = 32768u;
    static constexpr std::size_t kReservedCriticalVerts = 4096u;

    HudRenderer();

    [[nodiscard]] const HudFontAtlas& font_atlas() const noexcept { return atlas_; }
    [[nodiscard]] const UiFontAtlasData& ui_font() const noexcept { return font_data_; }

    // Proportional mixed-case text measurement & pixel-width clipping
    [[nodiscard]] f32 measure_text(std::string_view text, f32 scale) const noexcept;
    [[nodiscard]] static constexpr f32 line_height(f32 scale) noexcept { return 16.0f * scale; }
    [[nodiscard]] std::string clip_text(std::string_view text, f32 max_width_px, f32 scale) const;

    // Hardware 2D scissor clipping stack
    void push_clip_rect(f32 x, f32 y, f32 w, f32 h);
    void pop_clip_rect() noexcept;
    void clear_clip_rects() noexcept;

    // Scheme & loaded original asset state
    void set_vgui_scheme(const formats::VguiScheme& scheme) noexcept { scheme_ = scheme; }
    [[nodiscard]] const formats::VguiScheme& vgui_scheme() const noexcept { return scheme_; }
    void set_has_background_texture(bool loaded) noexcept { has_bg_tex_ = loaded; }
    [[nodiscard]] bool has_background_texture() const noexcept { return has_bg_tex_; }
    void set_has_preview_texture(bool loaded) noexcept { has_preview_tex_ = loaded; }
    [[nodiscard]] bool has_preview_texture() const noexcept { return has_preview_tex_; }
    void set_hud_sprite_entries(std::vector<formats::HudSpriteAtlasEntry> entries);
    [[nodiscard]] bool has_hud_sprites() const noexcept { return !sprite_entries_.empty(); }
    [[nodiscard]] const formats::HudSpriteAtlasEntry* find_hud_sprite(std::string_view name) const noexcept;

    void begin_frame(f32 screen_w, f32 screen_h) noexcept;
    void draw_rect(f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, f32 a);
    void draw_outline_rect(f32 x, f32 y, f32 w, f32 h, f32 thickness, f32 r, f32 g, f32 b, f32 a);
    void draw_textured_rect(
        HudTexSlot slot,
        f32 x, f32 y, f32 w, f32 h,
        f32 u0, f32 v0, f32 u1, f32 v1,
        f32 r, f32 g, f32 b, f32 a,
        bool additive = false
    );
    void draw_text(f32 x, f32 y, f32 scale, std::string_view text, f32 r, f32 g, f32 b, f32 a);

    // Modern dark-glass dialog/window widgets (used by non-HUD menus & modals)
    void draw_vgui_window(f32 x, f32 y, f32 w, f32 h, f32 ui_s, std::string_view title);
    void draw_vgui_panel(f32 x, f32 y, f32 w, f32 h, bool sunken = true);
    void draw_vgui_button(f32 x, f32 y, f32 w, f32 h, f32 ui_s, std::string_view label, bool selected);

    // Authentic GoldSrc 640hud*.spr sprite & digit rendering (with crisp fallback)
    bool draw_hud_sprite(std::string_view name, f32 x, f32 y, f32 scale, f32 r, f32 g, f32 b, f32 a);
    void draw_hud_number(int value, f32 x, f32 y, f32 scale, f32 r, f32 g, f32 b, f32 a);

    void draw_crosshair(f32 r = 1.0f, f32 g = 0.72f, f32 b = 0.16f, f32 a = 0.90f);
    void draw_goldsrc_hud(const HudStatusState& state);
    void draw_main_menu(const MainMenuState& menu);
    [[nodiscard]] int hit_test_main_menu(const MainMenuState& menu, f32 mouse_x, f32 mouse_y) const noexcept;
    // CS 1.6 Buy/Team modal hit-testing: returns 0..N-1 for rows, 100..103 for quick-buy footer buttons, -1 if none.
    [[nodiscard]] int hit_test_cs_buy_menu(const HudStatusState& state, f32 mouse_x, f32 mouse_y) const noexcept;
    [[nodiscard]] int hit_test_cs_team_menu(const HudStatusState& state, f32 mouse_x, f32 mouse_y) const noexcept;
    void draw_launcher(const LauncherState& state);
    [[nodiscard]] LauncherHit hit_test_launcher(const LauncherState& state, f32 mouse_x, f32 mouse_y) const;
    void draw_console_overlay(
        std::span<const std::string> history,
        std::string_view input_line,
        int scroll_offset = 0,
        std::string_view autocomplete_hint = {}
    );

    [[nodiscard]] const std::vector<HudVertex>& vertices() const noexcept { return vertices_; }
    [[nodiscard]] const std::vector<HudBatch>& batches() const noexcept { return batches_; }
    void set_screen_size(f32 w, f32 h) noexcept { if (w > 0.0f && h > 0.0f) { screen_w_ = w; screen_h_ = h; } }
    [[nodiscard]] f32 screen_width() const noexcept { return screen_w_; }
    [[nodiscard]] f32 screen_height() const noexcept { return screen_h_; }

private:
    struct ClipRectEntry {
        u32 x = 0;
        u32 y = 0;
        u32 w = 0;
        u32 h = 0;
    };

    void build_bitmap_font_atlas();
    void push_quad(
        HudTexSlot slot, bool additive,
        f32 x, f32 y, f32 w, f32 h,
        f32 u0, f32 v0, f32 u1, f32 v1,
        f32 r, f32 g, f32 b, f32 a
    );
    void draw_cs_radar(const HudStatusState& state, f32 hs);
    void draw_cs_objective_icons(const HudStatusState& state, f32 hs);
    void draw_action_progress_bar(const HudStatusState& state, f32 hs);
    void draw_voice_indicators(const HudStatusState& state, f32 ui_s, f32 hud_y);
    void draw_cs_buy_menu_vgui(const HudStatusState& state, f32 ui_s);
    void draw_cs_team_menu_vgui(const HudStatusState& state, f32 ui_s);
    void draw_scoreboard_vgui(const HudStatusState& state, f32 ui_s);

    HudFontAtlas atlas_{};
    UiFontAtlasData font_data_{};
    std::vector<ClipRectEntry> clip_stack_;
    formats::VguiScheme scheme_{formats::default_vgui_scheme(false)};
    struct TransparentStringHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
    };
    std::vector<formats::HudSpriteAtlasEntry> sprite_entries_;
    std::unordered_map<std::string, std::size_t, TransparentStringHash, std::equal_to<>> sprite_index_;
    bool has_bg_tex_ = false;
    bool has_preview_tex_ = false;

    std::vector<HudVertex> vertices_;
    std::vector<HudBatch> batches_;
    std::size_t current_vert_limit_ = kMaxHudVerts - kReservedCriticalVerts;
    f32 screen_w_ = 1280.0f;
    f32 screen_h_ = 720.0f;
    u32 frame_counter_ = 0u;
    std::chrono::steady_clock::time_point last_frame_tp_{};
    bool has_last_frame_tp_ = false;
    f32 smoothed_fps_ = 0.0f;
    std::array<f32, 64> internal_frametimes_ms_{};
    u32 internal_ft_cursor_ = 0u;
    u32 internal_ft_count_ = 0u;
};

} // namespace gsr::ui

#pragma once

#include "gsr/core/types.hpp"
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/ui/rt_options_model.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace gsr::ui {

// =============================================================================
// 1. Modern Multi-Tab Settings / Options Dialog
//    (Audio / Video / Mouse / Multiplayer / Controls / Ray Tracing)
// =============================================================================

struct KeybindEntry {
    std::string action_label; // e.g. "Move Forward"
    std::string command;      // e.g. "+forward"
    std::string bound_key;    // e.g. "W"
};

struct OptionsDialogState {
    bool visible = false;
    bool is_cstrike = false;
    int active_tab = 0;   // 0=Audio, 1=Video, 2=Mouse & Crosshair, 3=Multiplayer & HUD, 4=Ray Tracing, 5=Controls
    int selected_row = 0; // Highlighted row for Up/Down/Left/Right keyboard control
    int focused_field = 0; // 0=none, 1=player_name text input

    // Modern interactive widget state
    int scroll_offset = 0;       // First visible row index when a tab has > visible_rows
    int open_dropdown_row = -1;  // >= 0 when a row's top-Z dropdown menu is expanded
    int dragging_slider_row = -1;// >= 0 while dragging a horizontal slider with LMB
    int capturing_bind_row = -1; // >= 0 while waiting for next keypress on Tab 5 (Controls)
    f32 hover_mx = -1.0f;
    f32 hover_my = -1.0f;

    // Tab 0: Audio
    f32 master_volume = 0.80f;      // volume (0.0..1.0)
    f32 mp3_volume = 0.80f;         // MP3Volume (0.0..1.0)
    u8 room_type = 0u;              // room_type (0..28)
    std::string room_type_label = "Off";
    bool footsteps_enabled = true;  // snd_footsteps
    bool voice_enabled = true;      // voice_enable
    bool muted = false;             // snd_mute

    // Tab 1: Video
    std::string rhi_backend = "auto";                // r_backend (auto|dx12|vulkan|metal)
    std::vector<std::string> available_rhi_backends; // Platform-supported backend tokens
    bool rhi_restart_pending = false;                // True when selected backend differs from active
    f32 gamma = 2.50f;              // gamma (1.8..3.2)
    f32 brightness = 0.00f;         // brightness (0.0..2.0)
    int fov_deg = 90;               // default_fov (60..130)
    bool vsync = false;             // gl_vsync
    bool linear_filter = true;      // r_texture_filter
    bool dynamic_lights = true;     // r_dynamic
    bool map_fog = true;            // gl_fog

    // Tab 2: Mouse & Crosshair
    f32 sensitivity = 1.00f;        // sensitivity (0.1..20.0)
    bool invert_mouse_y = false;    // m_invert_y
    bool dynamic_crosshair = true;  // cl_dynamiccrosshair
    std::string crosshair_size = "auto";         // cl_crosshair_size (auto/small/medium/large)
    std::string crosshair_color = "50 250 50";   // cl_crosshair_color ("R G B")
    bool crosshair_translucent = true;           // cl_crosshair_translucent
    int hl1_shift_mode = 0;                      // cl_hl1_shift_mode (0=Off/Vanilla, 1=Walk, 2=Sprint)

    // Tab 3: Multiplayer & HUD
    std::string player_name = "Freeman"; // name
    bool right_hand = true;              // cl_righthand
    bool fast_switch = true;             // hud_fastswitch
    bool show_fps = false;               // cl_showfps
    int net_graph = 0;                   // net_graph (0..3)
    int max_decals = 256;                // r_decals (0..512)

    // Tab 4: Ray Tracing & Upscaling
    RtOptionsModel rt_options{};
    RtUiCapabilities rt_caps{};

    // Tab 5: Controls & Keybinds
    std::vector<KeybindEntry> keybinds;
};

enum class OptionsHitKind : u8 {
    None = 0,
    CloseButton,
    TabAudio,
    TabVideo,
    TabMouse,
    TabMultiplayer,
    TabRayTracing,
    TabControls,
    RowMinus,       // decrements / toggles row
    RowPlus,        // increments / toggles row
    RowSelect,      // selects row (or focuses text box)
    RowSlider,      // slider track clicked/dragged (`slider_norm` in [0, 1])
    RowToggle,      // boolean pill toggle switch clicked
    RowDropdown,    // dropdown box clicked (opens/closes top-Z dropdown)
    DropdownItem,   // item inside open dropdown clicked (`option_index` >= 0)
    DropdownDismiss,// clicked outside open dropdown
    RowKeybind,     // keybind capture badge clicked on Controls tab
    ResetDefaultsButton,
    OkButton,
    ApplyButton,
    CancelButton
};

// Shared Tab 4 RT feature-bundle preset helpers (r_rt_shadows/reflections/ao/gi/emissive).
[[nodiscard]] std::string format_rt_features_preset_label(const RtOptionsState& state);
bool cycle_rt_features_preset(RtOptionsState& state, i32 delta, const RtUiCapabilities& caps) noexcept;

// Returns total logical row count for a given Options tab (0..5).
[[nodiscard]] int options_tab_row_count(const OptionsDialogState& state, int tab) noexcept;

struct OptionsDialogHit {
    OptionsHitKind kind = OptionsHitKind::None;
    int row_index = -1;
    int option_index = -1;
    f32 slider_norm = 0.0f;
};

void draw_options_dialog(HudRenderer& hud, const OptionsDialogState& state);
[[nodiscard]] OptionsDialogHit hit_test_options_dialog(
    f32 screen_w, f32 screen_h, const OptionsDialogState& state, f32 mx, f32 my) noexcept;

// Computes normalized [0, 1] slider value when dragging `dragging_slider_row` horizontally at `mx`.
[[nodiscard]] f32 compute_options_slider_drag_norm(
    f32 screen_w, f32 screen_h, const OptionsDialogState& state, int row_index, f32 mx) noexcept;

// =============================================================================
// 2. Modern Server / Map MOTD Briefing Window (`maps/<map>.txt` / `motd.txt`)
// =============================================================================

struct MotdDialogState {
    bool visible = false;
    std::string title = "Server Briefing";
    std::vector<std::string> lines;
    int scroll_offset = 0;
};

enum class MotdHitKind : u8 {
    None = 0,
    CloseButton,
    OkButton,
    ScrollUp,
    ScrollDown
};

void draw_motd_dialog(HudRenderer& hud, const MotdDialogState& state);
[[nodiscard]] MotdHitKind hit_test_motd_dialog(
    f32 screen_w, f32 screen_h, const MotdDialogState& state, f32 mx, f32 my) noexcept;

// =============================================================================
// 3. CS 1.6 Class / Model Appearance Selector & Z/X/C Radio Command Overlays
// =============================================================================

struct CsRadioMenuItem {
    std::string_view label;
    std::string_view chat_text;
    std::string_view wav_path;
};

[[nodiscard]] std::span<const CsRadioMenuItem> cs_radio_menu_items(int radio_page) noexcept;
[[nodiscard]] std::string_view cs_radio_menu_title(int radio_page) noexcept;

[[nodiscard]] std::string_view cs_class_model_name(u8 team, int slot_1_to_4) noexcept;
[[nodiscard]] std::string_view cs_class_display_label(u8 team, int index_0_to_4) noexcept;

void draw_cs_class_menu_vgui(HudRenderer& hud, u8 player_team, int selected_index);
void draw_cs_radio_menu_vgui(HudRenderer& hud, int radio_page, int selected_index);
[[nodiscard]] int hit_test_cs_class_menu(f32 screen_w, f32 screen_h, f32 mx, f32 my) noexcept;
[[nodiscard]] int hit_test_cs_radio_menu(f32 screen_w, f32 screen_h, int radio_page, f32 mx, f32 my) noexcept;

} // namespace gsr::ui

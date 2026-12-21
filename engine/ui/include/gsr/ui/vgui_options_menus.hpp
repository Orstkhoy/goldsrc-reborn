#pragma once

#include "gsr/core/types.hpp"
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/ui/rt_options_model.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace gsr::ui {

// =============================================================================
// 1. Classic VGUI2 Multi-Tab Options Dialog (Audio / Video / Mouse / MP / RT)
// =============================================================================

struct OptionsDialogState {
    bool visible = false;
    bool is_cstrike = false;
    int active_tab = 0;   // 0=Audio, 1=Video, 2=Mouse & Crosshair, 3=Multiplayer & HUD, 4=Ray Tracing
    int selected_row = 0; // Highlighted row for Up/Down/Left/Right keyboard control
    int focused_field = 0; // 0=none, 1=player_name text input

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
};

enum class OptionsHitKind : u8 {
    None = 0,
    CloseButton,
    TabAudio,
    TabVideo,
    TabMouse,
    TabMultiplayer,
    TabRayTracing,
    RowMinus,   // row_index = 0..7, decrements / toggles row
    RowPlus,    // row_index = 0..7, increments / toggles row
    RowSelect,  // row_index = 0..7, selects row (or focuses text box)
    OkButton,
    ApplyButton,
    CancelButton
};

// Shared Tab 4 RT feature-bundle preset helpers (r_rt_shadows/reflections/ao/gi/emissive).
[[nodiscard]] std::string format_rt_features_preset_label(const RtOptionsState& state);
bool cycle_rt_features_preset(RtOptionsState& state, i32 delta, const RtUiCapabilities& caps) noexcept;

struct OptionsDialogHit {
    OptionsHitKind kind = OptionsHitKind::None;
    int row_index = -1;
};

void draw_options_dialog(HudRenderer& hud, const OptionsDialogState& state);
[[nodiscard]] OptionsDialogHit hit_test_options_dialog(
    f32 screen_w, f32 screen_h, const OptionsDialogState& state, f32 mx, f32 my) noexcept;

// =============================================================================
// 2. Classic Server / Map MOTD Briefing Window (`maps/<map>.txt` / `motd.txt`)
// =============================================================================

struct MotdDialogState {
    bool visible = false;
    std::string title = "SERVER BRIEFING";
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

// Returns the items on CS 1.6 radio page 1 (`radio1` = Z, 6 items),
// page 2 (`radio2` = X, 6 items), or page 3 (`radio3` = C, 9 items).
[[nodiscard]] std::span<const CsRadioMenuItem> cs_radio_menu_items(int radio_page) noexcept;
[[nodiscard]] std::string_view cs_radio_menu_title(int radio_page) noexcept;

// Returns the 5 CS 1.6 player model options for team 1 (Terrorist) or team 2 (CT).
[[nodiscard]] std::string_view cs_class_model_name(u8 team, int slot_1_to_4) noexcept;
[[nodiscard]] std::string_view cs_class_display_label(u8 team, int index_0_to_4) noexcept;

void draw_cs_class_menu_vgui(HudRenderer& hud, u8 player_team, int selected_index);
void draw_cs_radio_menu_vgui(HudRenderer& hud, int radio_page, int selected_index);

} // namespace gsr::ui

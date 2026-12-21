#pragma once

#include "gsr/core/types.hpp"
#include "gsr/ui/hud_renderer.hpp"

#include <span>
#include <string>
#include <string_view>

namespace gsr::ui {

struct UiRect {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;

    [[nodiscard]] bool contains(f32 px, f32 py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

struct UiModernColor {
    f32 r = 1.0f;
    f32 g = 1.0f;
    f32 b = 1.0f;
    f32 a = 1.0f;
};

struct UiModernTheme {
    UiModernColor win_bg{0.067f, 0.082f, 0.106f, 0.96f};
    UiModernColor win_header{0.094f, 0.118f, 0.153f, 0.98f};
    UiModernColor surface_sunken{0.045f, 0.056f, 0.075f, 0.96f};
    UiModernColor row_even{0.078f, 0.098f, 0.128f, 0.65f};
    UiModernColor row_hover{0.122f, 0.156f, 0.208f, 0.92f};
    UiModernColor control_bg{0.090f, 0.114f, 0.149f, 0.96f};
    UiModernColor control_hover{0.135f, 0.172f, 0.228f, 0.98f};
    UiModernColor border_outer{0.224f, 0.275f, 0.353f, 0.94f};
    UiModernColor border_subtle{0.145f, 0.180f, 0.235f, 0.88f};
    UiModernColor accent{1.000f, 0.682f, 0.098f, 1.00f}; // Warm GoldSrc Amber (#FFAE19)
    UiModernColor accent_soft{1.000f, 0.682f, 0.098f, 0.18f};
    UiModernColor success{0.210f, 0.820f, 0.480f, 1.00f};
    UiModernColor warning{0.980f, 0.740f, 0.220f, 1.00f};
    UiModernColor danger{0.940f, 0.340f, 0.300f, 1.00f};
    UiModernColor text_primary{0.945f, 0.961f, 0.980f, 1.00f};
    UiModernColor text_secondary{0.675f, 0.733f, 0.812f, 1.00f};
    UiModernColor text_muted{0.455f, 0.514f, 0.600f, 1.00f};
};

[[nodiscard]] inline constexpr UiModernTheme modern_ui_theme() noexcept {
    return UiModernTheme{};
}

void draw_modern_outline(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 thickness,
    f32 r, f32 g, f32 b, f32 a
);

void draw_modern_window(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 s,
    std::string_view title,
    std::string_view subtitle = {}
);

void draw_modern_panel(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    bool sunken = true
);

void draw_modern_button(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 s,
    std::string_view label,
    bool primary_or_selected,
    bool hovered = false
);

void draw_modern_tab(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 s,
    std::string_view label,
    bool active,
    bool hovered = false
);

// Horizontal slider with filled progress bar, draggable thumb, and right-side tabular value badge.
void draw_modern_slider(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    f32 norm_0_to_1,
    std::string_view value_label,
    bool active_or_hovered,
    bool enabled = true
);

// Maps a mouse X coordinate inside `box` to a normalized [0, 1] slider fraction.
[[nodiscard]] f32 slider_norm_from_mouse_x(const UiRect& box, f32 s, f32 mouse_x) noexcept;

// Clean modern pill toggle switch + "On" / "Off" state label.
void draw_modern_toggle(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    bool checked,
    bool hovered = false,
    bool enabled = true
);

// Closed/open dropdown selector box with chevron indicator.
void draw_modern_dropdown(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    std::string_view selected_label,
    bool is_open,
    bool hovered = false,
    bool enabled = true
);

// Computes the pop-over menu rectangle for an open dropdown (flips upward if near bottom of screen).
[[nodiscard]] UiRect compute_modern_dropdown_menu_rect(
    const UiRect& anchor_box,
    f32 screen_h,
    f32 s,
    std::size_t option_count
) noexcept;

// Renders the top-Z floating dropdown menu over underlying rows.
void draw_modern_dropdown_menu(
    HudRenderer& hud,
    const UiRect& anchor_box,
    f32 s,
    std::span<const std::string> options,
    int selected_index,
    f32 mouse_x = -1.0f,
    f32 mouse_y = -1.0f
);

// Returns >= 0 option index if `(mx, my)` hits an item in the open dropdown menu, -2 if inside menu frame, or -1 if outside.
[[nodiscard]] int hit_test_modern_dropdown_menu(
    const UiRect& anchor_box,
    f32 screen_h,
    f32 s,
    std::size_t option_count,
    f32 mx,
    f32 my
) noexcept;

// Keybind keycap badge for the Controls / Keybinds tab.
void draw_modern_keybind_badge(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    std::string_view key_label,
    bool capturing,
    bool hovered = false
);

// Thin modern vertical scrollbar track + proportional thumb.
void draw_modern_scrollbar(
    HudRenderer& hud,
    const UiRect& track,
    f32 s,
    int scroll_offset,
    int visible_rows,
    int total_rows
);

} // namespace gsr::ui

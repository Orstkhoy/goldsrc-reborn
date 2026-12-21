#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::ui {

struct UiGlyphMetrics {
    f32 u0 = 0.0f;
    f32 v0 = 0.0f;
    f32 u1 = 0.0f;
    f32 v1 = 0.0f;
    f32 advance = 9.0f; // Advance in canonical 16px em-units (multiply by scale)
    bool drawable = false;
};

struct UiFontAtlasData {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
    f32 white_u = 0.0f;
    f32 white_v = 0.0f;
    std::array<UiGlyphMetrics, 128> glyphs{};
};

// Builds a 1024x512 (64x64 per cell) supersampled anti-aliased proportional sans-serif
// mixed-case UI font atlas covering full printable ASCII (32..126) + cell 0 solid white quad.
[[nodiscard]] UiFontAtlasData build_proportional_ui_font_atlas();

// Measures rendered pixel width of UTF-8 / ASCII text (single-line or max line of multi-line) at `scale`.
[[nodiscard]] f32 measure_ui_text_width(
    const UiFontAtlasData& font,
    std::string_view text,
    f32 scale
) noexcept;

// Clips text cleanly with "..." so its rendered pixel width does not exceed `max_width_px`.
[[nodiscard]] std::string clip_ui_text_to_px(
    const UiFontAtlasData& font,
    std::string_view text,
    f32 max_width_px,
    f32 scale
);

} // namespace gsr::ui

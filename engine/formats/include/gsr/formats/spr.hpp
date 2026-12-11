#pragma once

#include "gsr/core/types.hpp"

#include <span>
#include <vector>

namespace gsr::formats {

// GoldSrc Sprite format (SPR v2, magic "IDSP").
inline constexpr u32 kSprMagicIdsp = 0x50534449u; // 'I','D','S','P' little-endian
inline constexpr i32 kSprVersionGoldSrc = 2;

enum class SprOrientation : i32 {
    VpParallelUpright  = 0,
    FacingUpright      = 1,
    VpParallel         = 2,
    Oriented           = 3,
    VpParallelOriented = 4
};

enum class SprTexFormat : i32 {
    Normal     = 0,
    Additive   = 1,
    IndexAlpha = 2,
    AlphaTest  = 3
};

struct SprFrame {
    i32 origin_x = 0;
    i32 origin_y = 0;
    u32 width = 0;
    u32 height = 0;
    f32 interval = 0.1f;
    std::vector<u8> rgba8;
};

struct SprModel {
    SprOrientation orientation = SprOrientation::VpParallel;
    SprTexFormat tex_format = SprTexFormat::Normal;
    f32 bounding_radius = 0.0f;
    u32 max_width = 0;
    u32 max_height = 0;
    std::vector<SprFrame> frames;
};

// Parses a GoldSrc SPR v2 sprite file into RGBA8 frames for all 4 texture formats.
[[nodiscard]] Result<SprModel> parse_spr2(std::span<const u8> bytes);

// Selects the active sprite frame index at the given time (supports negative time and interval timing).
[[nodiscard]] u32 select_spr_frame(const SprModel& spr, f32 time_seconds, f32 framerate = 10.0f) noexcept;

} // namespace gsr::formats

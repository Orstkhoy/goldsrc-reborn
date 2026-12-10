#pragma once

#include "gsr/core/types.hpp"

#include <span>
#include <vector>

namespace gsr::formats {

// Classic GoldSrc Sprite format v2 (magic "IDSP").
inline constexpr u32 kSprMagicIdsp = 0x50534449u; // 'I','D','S','P' little-endian
inline constexpr i32 kSprVersionGoldSrc = 2;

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
    std::vector<u8> rgba8;
};

struct SprModel {
    i32 sprite_type = 0;
    SprTexFormat tex_format = SprTexFormat::Normal;
    u32 max_width = 0;
    u32 max_height = 0;
    std::vector<SprFrame> frames;
};

// Decodes a GoldSrc SPR v2 file into RGBA8 frames.
[[nodiscard]] Result<SprModel> parse_spr2(std::span<const u8> bytes);

} // namespace gsr::formats

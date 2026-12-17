#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::formats {

inline constexpr std::array<char, 4> kWad3Magic = {'W', 'A', 'D', '3'};
inline constexpr u8 kWad3TypeQpic   = 0x42; // 'B' (gfx.wad HUD / console pictures)
inline constexpr u8 kWad3TypeMiptex = 0x43; // 'C' (world & decal miptex)
inline constexpr u8 kWad3TypeFont   = 0x46; // 'F' (gfx.wad qfont_t bitmap font)

struct Wad3Entry {
    u32 file_offset = 0;
    u32 disk_size = 0;
    u32 uncompressed_size = 0;
    u8 type = 0;
    u8 compression = 0;
    std::string name;
};

struct Wad3Archive {
    std::vector<Wad3Entry> entries;
};

struct DecodedTexture {
    std::string name;
    u32 width = 0;
    u32 height = 0;
    bool alpha_masked = false; // True for GoldSrc '{' textures (palette index 255 = transparent)
    std::vector<u8> rgba8;     // width * height * 4 bytes
};

struct Wad3FontGlyph {
    u16 start_offset = 0; // Linear pixel offset (y * atlas.width + x) in `atlas`
    u16 char_width = 0;
};

struct DecodedWad3Font {
    DecodedTexture atlas;
    u32 row_count = 0;
    u32 row_height = 0;
    std::array<Wad3FontGlyph, 256> glyphs{};
};

[[nodiscard]] Result<Wad3Archive> parse_wad3_directory(std::span<const u8> bytes);

// Decodes a GoldSrc miptex_t block (used inside both WAD3 archives and embedded BSP v30 textures).
// When `index_alpha_decal` is true (GoldSrc `decals.wad`), palette[255] supplies the RGB tint and
// pixel indices 0..255 supply the alpha coverage.
[[nodiscard]] Result<DecodedTexture> decode_goldsrc_miptex(
    std::span<const u8> miptex_bytes,
    bool index_alpha_decal = false
);

// Decodes a GoldSrc WAD3 TYP_QPIC (0x42) image (`gfx.wad` pics such as `conback`, `lambda`, etc.).
[[nodiscard]] Result<DecodedTexture> decode_goldsrc_qpic(
    std::span<const u8> qpic_bytes,
    std::string_view name = {}
);

// Decodes a GoldSrc WAD3 TYP_FONT (0x46, `qfont_t`) bitmap font (`gfx.wad` `conchars`).
[[nodiscard]] Result<DecodedWad3Font> decode_goldsrc_qfont(
    std::span<const u8> qfont_bytes,
    std::string_view name = {}
);

// Decodes all miptex (type 0x43) and QPIC (type 0x42) textures from a WAD3 file buffer.
[[nodiscard]] Result<std::vector<DecodedTexture>> decode_wad3_textures(std::span<const u8> wad_bytes);

// Decodes all decal miptex textures from `decals.wad` using GoldSrc index-alpha rules.
[[nodiscard]] Result<std::vector<DecodedTexture>> decode_wad3_decal_textures(std::span<const u8> wad_bytes);

// Decodes all bitmap fonts (type 0x46) from a WAD3 file buffer (`gfx.wad`).
[[nodiscard]] Result<std::vector<DecodedWad3Font>> decode_wad3_fonts(std::span<const u8> wad_bytes);

// Case-insensitive ASCII name comparison matching GoldSrc texture lookup semantics.
[[nodiscard]] std::string to_lower_ascii(std::string_view input);

} // namespace gsr::formats

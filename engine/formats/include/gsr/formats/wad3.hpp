#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::formats {

inline constexpr std::array<char, 4> kWad3Magic = {'W', 'A', 'D', '3'};
inline constexpr u8 kWad3TypeMiptex = 0x43; // 'C'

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

[[nodiscard]] Result<Wad3Archive> parse_wad3_directory(std::span<const u8> bytes);

// Decodes a GoldSrc miptex_t block (used inside both WAD3 archives and embedded BSP v30 textures).
[[nodiscard]] Result<DecodedTexture> decode_goldsrc_miptex(std::span<const u8> miptex_bytes);

// Decodes all miptex (type 0x43) textures from a WAD3 file buffer.
[[nodiscard]] Result<std::vector<DecodedTexture>> decode_wad3_textures(std::span<const u8> wad_bytes);

// Case-insensitive ASCII name comparison matching GoldSrc texture lookup semantics.
[[nodiscard]] std::string to_lower_ascii(std::string_view input);

} // namespace gsr::formats

#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <span>
#include <vector>

namespace gsr::formats {

struct TgaImage {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
};

// Decodes uncompressed and RLE-compressed 24-bit/32-bit TrueColor TGA images
// (used by GoldSrc skyboxes in gfx/env/<skyname>{up,dn,lf,rt,ft,bk}.tga).
[[nodiscard]] Result<TgaImage> decode_tga(std::span<const u8> bytes);

// The six files of a sky in the order of our cube: +X, -X, up, down, -Z, +Z (Y-up axes).
inline constexpr std::array<const char*, 6> kSkyFaceSuffixes = {"rt", "lf", "up", "dn", "bk", "ft"};

// Turns the pictures for up and down so that they fit to the four sides. `faces` are in the order of kSkyFaceSuffixes.
void arrange_sky_faces(std::array<TgaImage, 6>& faces);

} // namespace gsr::formats

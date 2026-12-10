#pragma once

#include "gsr/core/types.hpp"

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

} // namespace gsr::formats

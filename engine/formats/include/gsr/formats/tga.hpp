#pragma once

#include "gsr/core/types.hpp"
#include "gsr/core/vfs.hpp"

#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace gsr::formats {

struct TgaImage {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
};

enum class SkyboxFace : u32 {
    Right = 0,
    Back  = 1,
    Left  = 2,
    Front = 3,
    Up    = 4,
    Down  = 5
};

inline constexpr std::array<std::string_view, 6> kSkyboxFaceSuffixes = {
    "rt", "bk", "lf", "ft", "up", "dn"
};

struct SkyboxImages {
    std::array<TgaImage, 6> faces;
};

// Decodes uncompressed and RLE-compressed 24-bit/32-bit TrueColor TGA images
// (used by GoldSrc skyboxes in gfx/env/<skyname>{rt,bk,lf,ft,up,dn}.tga).
[[nodiscard]] Result<TgaImage> decode_tga(std::span<const u8> bytes);

// Loads all 6 faces of a GoldSrc skybox from the VFS (gfx/env/<skyname><suffix>.tga).
[[nodiscard]] Result<SkyboxImages> load_skybox_from_vfs(const core::Vfs& vfs, std::string_view skyname);

} // namespace gsr::formats

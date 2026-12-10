#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace gsr::formats {

// Classic GoldSrc Half-Life 1 BSP format (version 30).
inline constexpr i32 kBspVersionGoldSrc = 30;
inline constexpr std::size_t kBspLumpCount = 15;

enum class BspLumpType : std::size_t {
    Entities     = 0,
    Planes       = 1,
    Textures     = 2,
    Vertices     = 3,
    Visibility   = 4,
    Nodes        = 5,
    TexInfo      = 6,
    Faces        = 7,
    Lighting     = 8,
    ClipNodes    = 9,
    Leaves       = 10,
    MarkSurfaces = 11,
    Edges        = 12,
    SurfEdges    = 13,
    Models       = 14
};

struct BspLumpDirEntry {
    i32 offset = 0;
    i32 length = 0;
};

struct BspHeader {
    i32 version = 0;
    std::array<BspLumpDirEntry, kBspLumpCount> lumps{};
};

struct BspVertex {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
};

struct BspSummary {
    i32 version = 0;
    u32 vertex_count = 0;
    u32 face_count = 0;
    u32 model_count = 0;
    std::string entity_text_preview;
};

[[nodiscard]] Result<BspHeader> parse_bsp30_header(std::span<const u8> bytes);
[[nodiscard]] Result<BspSummary> inspect_bsp30(std::span<const u8> bytes);

} // namespace gsr::formats

#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/wad3.hpp"

#include <array>
#include <span>
#include <string>
#include <unordered_map>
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

// Ready-to-upload Vulkan vertex for GoldSrc world surfaces (converted to right-handed Y-up).
struct BspRenderVertex {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
    f32 lm_uv[2];
    f32 flags; // 0 = lit world, 1 = fullbright/special, 2 = alpha-masked '{'
};

struct BspDrawBatch {
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
    bool alpha_masked = false;
};

struct BspStudioProp {
    std::string model_path; // e.g. "models/scientist.mdl"
    Vec3 origin_yup{};
    f32 yaw_radians = 0.0f;
};

struct BspWorldMesh {
    std::vector<BspRenderVertex> vertices;
    std::vector<u32> indices;
    std::vector<BspDrawBatch> batches;
    std::vector<DecodedTexture> textures;

    u32 lightmap_width = 0;
    u32 lightmap_height = 0;
    std::vector<u8> lightmap_rgba8;

    Vec3 spawn_position{0.0f, 64.0f, 0.0f};
    f32 spawn_yaw_radians = 0.0f;
    std::string skyname;
    std::vector<std::string> referenced_wads;
    std::vector<BspStudioProp> studio_props;
};

[[nodiscard]] Result<BspHeader> parse_bsp30_header(std::span<const u8> bytes);
[[nodiscard]] Result<BspSummary> inspect_bsp30(std::span<const u8> bytes);

// Builds a complete renderable GoldSrc world mesh (batched by texture + packed lightmap atlas).
[[nodiscard]] Result<BspWorldMesh> build_bsp30_world(
    std::span<const u8> bsp_bytes,
    const std::unordered_map<std::string, DecodedTexture>& external_textures = {}
);

} // namespace gsr::formats

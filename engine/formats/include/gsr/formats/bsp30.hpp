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
    f32 flags; // 0 = lit, 1 = special/unlit, 2 = alpha-masked cutout, 3 = sky, 4 = liquid, 5 = MDL studio
};

struct BspDrawBatch {
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
    bool alpha_masked = false;
    bool is_sky = false;
    bool is_liquid = false;
};

struct BspStudioProp {
    std::string model_path; // e.g. "models/scientist.mdl"
    Vec3 origin_yup{};
    f32 yaw_radians = 0.0f;
    i32 sequence = 0;
    f32 framerate = 1.0f;
    Vec3 angles{};
};

struct BspSpriteEntity {
    std::string model_path;
    Vec3 origin_yup{};
    f32 scale = 1.0f;
    f32 framerate = 10.0f;
    i32 rendermode = 0;
    f32 renderamt = 1.0f;
    Vec3 rendercolor{1.0f, 1.0f, 1.0f};
    Vec3 angles{};
    bool is_glow = false;
};

struct BspVisPlane {
    Vec3 normal{};
    f32 dist = 0.0f;
    i32 type = 0;
};

struct BspNode {
    u32 plane_num = 0;
    std::array<i16, 2> children{0, 0};
    std::array<i16, 3> mins{0, 0, 0};
    std::array<i16, 3> maxs{0, 0, 0};
    u16 first_face = 0;
    u16 num_faces = 0;
};

struct BspLeaf {
    i32 contents = -1;
    i32 vis_offset = -1;
    std::array<i16, 3> mins{0, 0, 0};
    std::array<i16, 3> maxs{0, 0, 0};
    u16 first_marksurface = 0;
    u16 num_marksurfaces = 0;
};

struct BspPvsData {
    std::vector<BspVisPlane> planes;
    std::vector<BspNode> nodes;
    std::vector<BspLeaf> leaves;
    std::vector<u16> marksurfaces;
    std::vector<u8> visibility;
    i32 head_node = 0;
    i32 vis_leafs = 0;
    u32 world_face_count = 0;
};

struct BspFaceDrawRange {
    u32 bsp_face_index = 0;
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
    bool alpha_masked = false;
    bool is_sky = false;
    bool is_liquid = false;
    bool is_submodel = false;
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
    std::vector<BspSpriteEntity> sprite_entities;
    std::vector<BspFaceDrawRange> face_draw_ranges;
    BspPvsData pvs;
};

[[nodiscard]] Result<BspHeader> parse_bsp30_header(std::span<const u8> bytes);
[[nodiscard]] Result<BspSummary> inspect_bsp30(std::span<const u8> bytes);

// BSP v30 Potentially Visible Set (PVS) queries.
[[nodiscard]] bool has_valid_pvs(const BspPvsData& pvs) noexcept;
[[nodiscard]] i32 find_bsp_leaf(const BspPvsData& pvs, Vec3 pos_yup) noexcept;
void decompress_pvs_row(const BspPvsData& pvs, i32 leaf_index, std::vector<u8>& out_bitset);
[[nodiscard]] bool is_leaf_visible(std::span<const u8> pvs_bitset, i32 leaf_index) noexcept;

// Builds a complete renderable GoldSrc world mesh (batched by texture + packed lightmap atlas).
[[nodiscard]] Result<BspWorldMesh> build_bsp30_world(
    std::span<const u8> bsp_bytes,
    const std::unordered_map<std::string, DecodedTexture>& external_textures = {}
);

} // namespace gsr::formats

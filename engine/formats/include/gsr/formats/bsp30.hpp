#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/wad3.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::formats {

// Classic GoldSrc Half-Life 1 BSP format (version 30).
inline constexpr i32 kBspVersionGoldSrc = 30;
inline constexpr std::size_t kBspLumpCount = 15;
inline constexpr std::size_t kMaxGoldSrcLightstyles = 64;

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
    f32 flags; // 0 = lit world, 1 = fullbright/special, 2 = alpha-masked '{', 3 = sky, 4 = water, 5 = studio, 6 = lightmapped decal, 11..21 = dynamic lightstyles 1..11
};

struct BspEntityData {
    std::string classname;
    std::unordered_map<std::string, std::string> kv;
};

struct BspSubmodelSpan {
    u32 model_index = 0;        // 1..N (matching "*1", "*2", ...)
    u32 first_vertex = 0;       // Start index in BspWorldMesh::vertices
    u32 vertex_count = 0;       // Number of vertices belonging to this submodel
    Vec3 base_origin_goldsrc{}; // Initial BSP model origin + entity origin
    Vec3 mins_goldsrc{};        // Local model bounds (GoldSrc Z-up)
    Vec3 maxs_goldsrc{};
    u8 blend_mode = 0;          // 0 = opaque, 1 = alpha, 2 = additive
    f32 alpha = 1.0f;
    bool start_invisible = false; // True when rendermode != 0 && renderamt == 0 at map spawn
    u8 render_mode = 0u;          // GoldSrc kRenderNormal(0)..kRenderTransAdd(5)
    u8 render_fx = 0u;            // GoldSrc kRenderFxNone(0)..kRenderFxGlowShell(19)
    Vec3 render_color{1.0f, 1.0f, 1.0f};
};

struct BspDrawBatch {
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
    bool alpha_masked = false;
    bool is_sky = false;
    u8 blend_mode = 0;          // 0 = opaque, 1 = alpha, 2 = additive
    f32 alpha = 1.0f;
    Vec3 center_yup{};          // Used for back-to-front alpha sorting
    u32 submodel_index = 0;     // Non-zero for brush submodel batches using toggleable +0/+a textures
    u8 render_mode = 0u;
    u8 render_fx = 0u;
    Vec3 render_color{1.0f, 1.0f, 1.0f};
    bool is_decal = false;      // A picture on a wall. Rays ignore it
};

struct BspStudioProp {
    std::string model_path; // e.g. "models/scientist.mdl"
    Vec3 origin_yup{};
    f32 yaw_radians = 0.0f;
};

struct BspSpritePlacement {
    std::string sprite_path; // e.g. "sprites/glow01.spr"
    std::string targetname;  // Lowercase targetname for toggleable env_sprite / env_glow (#45, #48)
    Vec3 origin_yup{};
    f32 scale = 1.0f;
    bool additive = false;
    bool start_on = true;    // False for named env_sprite without SF_SPRITE_STARTON (1) or renderamt == 0
    Vec3 color_rgb{1.0f, 1.0f, 1.0f};
    f32 alpha = 1.0f;
    Vec3 angles_goldsrc{};   // Pitch, yaw, roll in GoldSrc degrees (for SPR_ORIENTED / SPR_VP_PARALLEL_ORIENTED)
    f32 framerate = 10.0f;
    u8 render_mode = 0u;
    u8 render_fx = 0u;
};

// GoldSrc Animated / Random-Tiled / Conveyor-Scrolling Texture Metadata (`+0..+9`, `+a..+j`, `-0..-9`, `scroll*`)
struct BspTextureAnimGroup {
    std::vector<u32> primary_frames; // Ordered `+0..+9` (5 Hz loop) or `-0..-9` (random tile variants)
    std::vector<u32> alt_frames;     // Ordered `+a..+j` (5 Hz loop when brush `pev->frame != 0`)
    bool is_random_tiled = false;    // True for `-0..-9` textures
    bool is_scrolling = false;       // True for `scroll*` conveyor textures
};

// Separated 4-layer GoldSrc face lighting & `R_LightPoint` floor-sampling record.
struct BspFaceLightRecord {
    u32 face_index = 0;
    u32 submodel_index = 0;
    u32 first_vertex = 0;
    u16 vertex_count = 0;
    u16 atlas_x = 0;
    u16 atlas_y = 0;
    u16 lm_w = 0;
    u16 lm_h = 0;
    u8 styles[4]{255u, 255u, 255u, 255u};
    u8 active_layers = 0;
    bool is_special = false;
    bool has_dynamic_style = false;
    u32 raw_light_ofs = 0;
    i32 bmin_s = 0;
    i32 bmin_t = 0;
    f32 s_vec[4]{};
    f32 t_vec[4]{};
    Vec3 plane_normal_goldsrc{};
    f32 plane_dist_goldsrc = 0.0f;
    Vec3 mins_goldsrc{};
    Vec3 maxs_goldsrc{};
};

struct BspLightPointSample {
    Vec3 ambient_rgb{1.0f, 1.0f, 1.0f};
    Vec3 floor_normal_goldsrc{0.0f, 0.0f, 1.0f};
    f32 floor_z_goldsrc = 0.0f;
    i32 hit_face_index = -1;
    bool hit_floor = false;
};

struct BspPvsPlane {
    Vec3 normal{};
    f32 dist = 0.0f;
};

struct BspPvsNode {
    i32 plane_num = 0;
    i16 children[2]{};
};

struct BspPvsLeaf {
    i32 contents = -1;
    i32 vis_ofs = -1;
    u16 first_marksurface = 0;
    u16 num_marksurfaces = 0;
    i16 mins_goldsrc[3]{};
    i16 maxs_goldsrc[3]{};
    u8 ambient_level[4]{}; // AMBIENT_WATER=0, AMBIENT_SKY=1, AMBIENT_SLIME=2, AMBIENT_LAVA=3
};

struct BspFaceDrawSpan {
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
    bool is_sky = false;
    bool always_visible = false; // True for brush submodels (doors/crates/translucent)
    bool alpha_masked = false;
    u8 blend_mode = 0;           // 0 = opaque, 1 = alpha, 2 = additive
    f32 alpha = 1.0f;
    Vec3 center_yup{};
    u32 submodel_index = 0;      // Brush submodel index (*1..*N) or 0 for worldspawn
    u8 render_mode = 0u;
    u8 render_fx = 0u;
    Vec3 render_color{1.0f, 1.0f, 1.0f};
};

// Complete GoldSrc BSP v30 Visibility (PVS) dataset for leaf-based room culling.
struct BspPvsData {
    std::vector<BspPvsPlane> planes;
    std::vector<BspPvsNode> nodes;
    std::vector<BspPvsLeaf> leaves;
    std::vector<u16> marksurfaces;
    std::vector<u8> visibility;
    i32 head_node = 0;
    u32 visleaf_count = 0;

    // Indexed by original BSP face index; holds indices into `face_indices`.
    std::vector<BspFaceDrawSpan> face_spans;
    std::vector<u32> face_indices;
    u32 texture_count = 0;
    std::vector<i32> frame0_texture_indices; // Canonical +0..+9 OFF frame texture index (-1 if non-toggleable)
    std::vector<i32> alt_texture_indices;    // Canonical +a..+j ON frame texture index (-1 if non-toggleable)
    std::vector<BspTextureAnimGroup> texture_anims;
    std::unordered_map<u32, u8> submodel_tex_frames; // Live pev->frame (0 or 1) per brush submodel

    [[nodiscard]] bool valid() const noexcept {
        return !nodes.empty() && leaves.size() > 1 && !visibility.empty() && !face_spans.empty();
    }

    // Finds the BSP leaf index containing `pos_yup` (0 = outside solid void).
    [[nodiscard]] i32 find_leaf_yup(Vec3 pos_yup) const noexcept;

    // Decompresses GoldSrc RLE PVS bitset for `leaf_index` (bit i corresponds to leaf i+1).
    [[nodiscard]] std::vector<u8> decompress_pvs(i32 leaf_index) const;

    // Rebuilds culled index buffer and per-texture batches for `leaf_index`.
    // Returns false if PVS is inapplicable (leaf 0 / no vis) so caller uses full world.
    bool build_visible_geometry(
        i32 leaf_index,
        std::vector<u32>& out_indices,
        std::vector<BspDrawBatch>& out_batches,
        f32 anim_time_seconds = 0.0f
    ) const;
};

struct BspWorldMesh {
    std::vector<BspRenderVertex> vertices;
    std::vector<u32> indices;
    std::vector<BspDrawBatch> batches;
    std::vector<DecodedTexture> textures;
    std::vector<i32> frame0_texture_indices; // Parallel to `textures`: canonical +0 OFF texture index or -1
    std::vector<i32> alt_texture_indices;    // Parallel to `textures`: canonical +a ON texture index or -1
    std::vector<BspTextureAnimGroup> texture_anims;

    u32 lightmap_width = 0;
    u32 lightmap_height = 0;
    std::vector<u8> lightmap_rgba8;
    bool has_lighting_data = false;
    std::vector<u8> raw_lighting_lump;
    std::vector<BspFaceLightRecord> face_light_records;

    Vec3 spawn_position{0.0f, 64.0f, 0.0f};
    f32 spawn_yaw_radians = 0.0f;
    std::string skyname;
    std::vector<std::string> referenced_wads;
    std::vector<BspStudioProp> studio_props;
    std::vector<BspSpritePlacement> sprites;
    std::vector<BspEntityData> entities;
    std::vector<BspSubmodelSpan> submodels;
    BspPvsData pvs;
};

[[nodiscard]] Result<BspHeader> parse_bsp30_header(std::span<const u8> bytes);
[[nodiscard]] Result<BspSummary> inspect_bsp30(std::span<const u8> bytes);

// Builds a complete renderable GoldSrc world mesh (batched by texture + packed lightmap atlas).
[[nodiscard]] Result<BspWorldMesh> build_bsp30_world(
    std::span<const u8> bsp_bytes,
    const std::unordered_map<std::string, DecodedTexture>& external_textures = {}
);

// One picture that a map puts on its walls with an infodecal.
struct BspMapDecal {
    u32 batch_index = 0;    // Its batch in BspWorldMesh::batches
    std::string targetname; // Not empty: it stays hidden until this name is triggered
};

// Cuts every infodecal of the map out of the faces around it and adds it to the mesh. `pictures` come from decals.wad.
[[nodiscard]] std::vector<BspMapDecal> place_bsp30_decals(BspWorldMesh& mesh, std::span<const DecodedTexture> pictures);

// Returns the standard GoldSrc lightstyle pattern string ('a'..'z') for style `0..63`.
[[nodiscard]] std::string_view default_goldsrc_lightstyle_pattern(u32 style_index) noexcept;

// Evaluates a GoldSrc lightstyle pattern ('a' = 0.0, 'm' = 1.0, 'z' = 25/12) at 10 Hz.
[[nodiscard]] f32 evaluate_goldsrc_lightstyle_scale(std::string_view pattern, f32 time_seconds) noexcept;

// Resolves active animated texture index for `+0..+9` (5 Hz), `+a..+j` (`entity_frame_toggle != 0`, 5 Hz), or `-0..-9`.
[[nodiscard]] u32 resolve_bsp30_animated_texture(
    std::span<const BspTextureAnimGroup> anims,
    u32 base_texture_index,
    f32 time_seconds,
    u8 entity_frame_toggle = 0u,
    u32 random_tile_seed = 0u
) noexcept;

// Restages 4-layer dynamic lightstyles (`0..63`) into `world.lightmap_rgba8` (including 1px bilinear borders).
// Returns the number of lightmap blocks updated.
u32 restage_bsp30_dynamic_lightmaps(
    BspWorldMesh& world,
    std::span<const f32> style_scales_64,
    bool force_all_faces = false
);

// Authentic GoldSrc `R_LightPoint`: traces downward from `point_goldsrc` onto the highest world floor face
// beneath the entity and bilinearly samples its 4-layer lightmap weighted by `style_scales_64`.
[[nodiscard]] BspLightPointSample sample_bsp30_light_point_goldsrc(
    const BspWorldMesh& world,
    Vec3 point_goldsrc,
    std::span<const f32> style_scales_64 = {}
) noexcept;

} // namespace gsr::formats

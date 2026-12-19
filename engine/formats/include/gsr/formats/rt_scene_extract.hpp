#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/goldsrc_aux.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::formats {

struct RadEmissionEntry {
    Vec3 color_linear{1.0f, 1.0f, 1.0f};
    f32 strength = 0.0f;
};

class LightsRadTable {
public:
    void clear() noexcept { entries_.clear(); }
    std::size_t parse(std::string_view rad_text);
    void set_entry(std::string_view tex_name, Vec3 color_linear, f32 strength);
    [[nodiscard]] const RadEmissionEntry* find(std::string_view tex_name) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

private:
    std::unordered_map<std::string, RadEmissionEntry> entries_;
};

// Matches gsr::rhi::RtMaterialClass values 1:1 without coupling gsr_formats -> gsr_rhi.
enum class PbrMaterialClass : u32 {
    Concrete = 0u,
    Metal = 1u,
    Dirt = 2u,
    Vent = 3u,
    Grate = 4u,
    Tile = 5u,
    Water = 6u,
    Wood = 7u,
    Computer = 8u,
    Glass = 9u,
    Flesh = 10u,
    Snow = 11u,
    Sky = 12u,
    Emissive = 13u
};

inline constexpr u32 kPbrFlagAlphaTested = 1u << 0u;
inline constexpr u32 kPbrFlagTranslucent = 1u << 1u;
inline constexpr u32 kPbrFlagAdditive    = 1u << 2u;
inline constexpr u32 kPbrFlagWater       = 1u << 3u;
inline constexpr u32 kPbrFlagGlass       = 1u << 4u;
inline constexpr u32 kPbrFlagChrome      = 1u << 5u;
inline constexpr u32 kPbrFlagMetal       = 1u << 6u;
inline constexpr u32 kPbrFlagEmissive    = 1u << 7u;
inline constexpr u32 kPbrFlagSky         = 1u << 8u;
inline constexpr u32 kPbrFlagAnimated    = 1u << 9u;
inline constexpr u32 kPbrFlagScrolling   = 1u << 10u;

struct PbrMaterialProfile {
    f32 roughness = 0.85f;
    f32 metallic = 0.0f;
    f32 reactive_weight = 0.0f;
    f32 transparency_weight = 0.0f;
    Vec3 emissive_rgb{0.0f, 0.0f, 0.0f};
    f32 emissive_strength = 0.0f;
    Vec3 f0_rgb{0.04f, 0.04f, 0.04f};
    u32 surface_flags = 0u;
    PbrMaterialClass material_class = PbrMaterialClass::Concrete;
};

struct PbrClassifyInput {
    std::string_view texture_name;
    char material_char = kCharTexConcrete;
    bool is_sky = false;
    bool is_water = false;
    bool alpha_masked = false;
    u8 blend_mode = 0u;  // 0 = opaque, 1 = alpha, 2 = additive
    u8 render_mode = 0u;
    bool is_animated = false;
    bool is_scrolling = false;
};

[[nodiscard]] PbrMaterialProfile classify_goldsrc_pbr_material(
    const PbrClassifyInput& input,
    const LightsRadTable* rad_table = nullptr
) noexcept;

enum class ExtractedLightKind : u32 {
    Point = 0u,
    Spot = 1u,
    DirectionalSun = 2u,
    AreaEmissive = 3u
};

struct ExtractedBspLight {
    Vec3 position_yup{0.0f, 0.0f, 0.0f};
    f32 radius = 8.0f;
    Vec3 direction_yup{0.0f, -1.0f, 0.0f};
    f32 range = 512.0f;
    Vec3 color_linear{1.0f, 1.0f, 1.0f};
    f32 intensity = 1.0f;
    f32 cos_inner_cone = 0.85f;
    f32 cos_outer_cone = 0.70f;
    ExtractedLightKind kind = ExtractedLightKind::Point;
    u32 lightstyle_index = 0u;
};

struct ExtractedBspLighting {
    std::vector<ExtractedBspLight> lights;
    Vec3 sky_ambient_linear{0.08f, 0.09f, 0.11f};
    Vec3 sun_direction_yup{0.35f, 0.85f, 0.38f};
    Vec3 sun_color_linear{0.0f, 0.0f, 0.0f};
    bool has_sun_light = false;
};

// Extracts BSP `light`, `light_spot`, `light_environment`, and emissive brush surface area lights
// in right-handed Y-up coordinates with linear HDR radiance.
[[nodiscard]] ExtractedBspLighting extract_bsp_rt_lighting(
    const BspWorldMesh& mesh,
    std::span<const PbrMaterialProfile> materials,
    u32 max_lights = 512u
);

struct BspDynamicSubmodelGeometry {
    u32 model_index = 0u;
    u32 first_vertex = 0u;
    u32 vertex_count = 0u;
    u32 first_index = 0u;
    u32 index_count = 0u;
    u32 texture_index = 0u;
    bool alpha_masked = false;
    u8 blend_mode = 0u;
};

struct BspRtGeometryPartition {
    // Full non-PVS static worldspawn (model_index == 0, excluding sky tool faces so rays reach skybox).
    std::vector<u32> static_world_indices;
    std::vector<BspDrawBatch> static_world_batches;

    // Dynamic brush submodels (model_index > 0: doors, elevators, trains, breakables, rotating brushes).
    std::vector<u32> dynamic_submodel_indices;
    std::vector<BspDynamicSubmodelGeometry> dynamic_submodels;
};

[[nodiscard]] BspRtGeometryPartition partition_bsp_rt_geometry(const BspWorldMesh& mesh);

} // namespace gsr::formats

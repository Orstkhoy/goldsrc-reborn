#pragma once

#include "gsr/core/types.hpp"

#include <limits>
#include <array>
#include <span>
#include <string>
#include <vector>

namespace gsr::physics {

inline constexpr i32 kContentsEmpty  = -1;
inline constexpr i32 kContentsSolid  = -2;
inline constexpr i32 kContentsWater  = -3;
inline constexpr i32 kContentsSlime  = -4;
inline constexpr i32 kContentsLava   = -5;
inline constexpr i32 kContentsSky    = -6;
inline constexpr i32 kContentsLadder = -16;

namespace NavSolidFlags {
inline constexpr u8 kDefault   = 0u;                           // Unclassified/legacy dynamic solid
inline constexpr u8 kDoor      = static_cast<u8>(1u << 0u);    // func_door / func_door_rotating / momentary_door
inline constexpr u8 kBreakable = static_cast<u8>(1u << 1u);    // Destructible func_breakable (glass/vent/crate)
inline constexpr u8 kStatic    = static_cast<u8>(1u << 2u);    // Solid func_wall / unbreakable glass / chargers (walkable top, solid sides)
inline constexpr u8 kPlatform  = static_cast<u8>(1u << 3u);    // func_plat / func_train / func_tracktrain / func_vehicle
} // namespace NavSolidFlags

struct DynamicSolidBox {
    Vec3 mins_goldsrc{};
    Vec3 maxs_goldsrc{};
    i32 entity_id = -1;
    u32 model_index = 0;         // 0 = AABB fallback; >= 1 = BSP submodel clip hull
    Vec3 hull_offset_goldsrc{};  // World-space offset of submodel's local clip hull
    Vec3 hull_pivot_goldsrc{};   // The turn's pivot in local submodel space
    f32 hull_turn_radians = 0.0f; // Counterclockwise around `hull_turn_axis`
    u8 nav_flags = NavSolidFlags::kDefault; // Classification for NavGraph (doors/breakables vs solid glass/walls)
    u8 hull_turn_axis = 2;       // 0 = X, 1 = Y, 2 = Z (trains, vehicles and most doors)
};

struct VolumeBox {
    Vec3 mins_goldsrc{};
    Vec3 maxs_goldsrc{};
    i32 contents = kContentsWater; // kContentsWater / kContentsSlime / kContentsLava / kContentsLadder
};

struct TraceResult {
    bool all_solid = false;
    bool start_solid = false;
    bool in_open = false;
    bool in_water = false;
    f32 fraction = 1.0f;
    Vec3 end_pos{};      // In GoldSrc Z-up coordinates
    Vec3 plane_normal{}; // In GoldSrc Z-up coordinates
    f32 plane_dist = 0.0f;
    i32 hit_entity_id = -1;
};

// Authentic GoldSrc BSP v30 ClipNode hull collision world + dynamic brush entity boxes.
// Uses Hull 0 (point ray), Hull 1 (standing player: 32x32x72), Hull 2 (64x64x64), and Hull 3 (crouching player: 32x32x36).
class BspCollisionWorld {
public:
    [[nodiscard]] Result<bool> load_from_bsp30(std::span<const u8> bsp_bytes);
    void clear() noexcept;

    void set_dynamic_solids(std::vector<DynamicSolidBox> solids);
    void set_water_volumes(std::vector<VolumeBox> volumes);
    void set_ladder_volumes(std::vector<VolumeBox> volumes);

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] const std::vector<DynamicSolidBox>& dynamic_solids() const noexcept { return dynamic_solids_; }
    [[nodiscard]] const std::vector<VolumeBox>& water_volumes() const noexcept { return water_volumes_; }
    [[nodiscard]] const std::vector<VolumeBox>& ladder_volumes() const noexcept { return ladder_volumes_; }
    [[nodiscard]] i32 point_contents(Vec3 point_goldsrc, u32 hull_index = 1) const noexcept;
    [[nodiscard]] i32 water_contents_at(Vec3 point_goldsrc) const noexcept;
    [[nodiscard]] bool is_in_water(Vec3 point_goldsrc) const noexcept;
    [[nodiscard]] bool is_touching_ladder(Vec3 origin_goldsrc, u32 hull_index = 1) const noexcept;
    [[nodiscard]] bool find_ladder_normal(Vec3 origin_goldsrc, u32 hull_index, Vec3& out_normal) const noexcept;
    [[nodiscard]] TraceResult trace_hull(Vec3 start_goldsrc, Vec3 end_goldsrc, u32 hull_index = 1) const noexcept;
    // The same for something that is a dynamic solid itself, so it does not get in its own way.
    [[nodiscard]] TraceResult trace_hull_ignoring(
        Vec3 start_goldsrc, Vec3 end_goldsrc, u32 hull_index, i32 ignored_entity_id
    ) const noexcept;
    // Is a hull at `origin_goldsrc` inside this one solid? Ignores the map and all other solids.
    [[nodiscard]] bool hull_inside_solid(Vec3 origin_goldsrc, u32 hull_index, const DynamicSolidBox& solid) const noexcept;
    // The same for a hull that moves in a straight line. Does it touch the solid anywhere?
    [[nodiscard]] bool hull_touches_solid(Vec3 from_g, Vec3 to_g, u32 hull_index, const DynamicSolidBox& solid) const noexcept;

    // GoldSrc PM_TraceTexture: traces a ray from `start_goldsrc` to `end_goldsrc` against world BSP faces
    // and active dynamic brush submodels, returning the hit BSP miptex name (or empty string on miss/sky).
    [[nodiscard]] std::string trace_texture(Vec3 start_goldsrc, Vec3 end_goldsrc) const noexcept;

    // GoldSrc / CS 1.6 FireBullets3 wall penetration probe: steps forward in 4u increments from `entry_pos_goldsrc`
    // along normalized `dir_goldsrc` up to `max_thickness` to find where the bullet exits solid geometry.
    // Returns true and populates `out_exit_pos_goldsrc`, `out_exit_normal_goldsrc`, and `out_thickness` when penetrable.
    [[nodiscard]] bool trace_wall_exit_goldsrc(
        Vec3 entry_pos_goldsrc,
        Vec3 dir_goldsrc,
        f32 max_thickness,
        Vec3& out_exit_pos_goldsrc,
        Vec3& out_exit_normal_goldsrc,
        f32& out_thickness
    ) const noexcept;

    // Coordinate conversion helpers between GoldSrc Z-up and Vulkan Y-up
    [[nodiscard]] static Vec3 goldsrc_to_yup(Vec3 g) noexcept { return {g.x, g.z, -g.y}; }
    [[nodiscard]] static Vec3 yup_to_goldsrc(Vec3 y) noexcept { return {y.x, -y.z, y.y}; }

private:
    struct Plane {
        Vec3 normal{};
        f32 dist = 0.0f;
        i32 type = 0;
    };

    struct ClipNode {
        i32 plane_num = 0;
        i32 children[2]{};
    };

    struct SurfaceFace {
        i32 plane_num = 0;
        bool plane_back = false;
        u32 first_vert = 0;
        u16 num_verts = 0;
        i32 miptex_index = -1;
        Vec3 mins_g{};
        Vec3 maxs_g{};
    };

    struct ModelFaceSpan {
        u32 first_face = 0;
        u32 num_faces = 0;
    };

    [[nodiscard]] i32 hull_point_contents(i32 node_num, Vec3 p) const noexcept;
    bool recursive_hull_check(
        i32 hull_head,
        i32 node_num,
        f32 p1f,
        f32 p2f,
        Vec3 p1,
        Vec3 p2,
        TraceResult& trace,
        int depth = 0,
        bool sky_is_solid = false
    ) const noexcept;
    void trace_dynamic_solids(
        std::span<const DynamicSolidBox> solids, Vec3 start_g, Vec3 end_g, u32 hull_index, TraceResult& trace,
        i32 ignored_entity_id = kIgnoreNothing
    ) const noexcept;
    [[nodiscard]] i32 raycast_model_faces(u32 model_index, Vec3 local_start_g, Vec3 local_end_g, f32& io_best_t) const noexcept;

    static constexpr i32 kIgnoreNothing = std::numeric_limits<i32>::min();

    bool valid_ = false;
    i32 head_nodes_[4] = {0, 0, 0, 0};
    std::vector<std::array<i32, 4>> model_head_nodes_;
    std::vector<Plane> planes_;
    std::vector<ClipNode> clipnodes_;
    std::vector<std::string> miptex_names_;
    std::vector<Vec3> face_poly_verts_;
    std::vector<SurfaceFace> surface_faces_;
    std::vector<ModelFaceSpan> model_face_spans_;
    std::vector<DynamicSolidBox> dynamic_solids_;
    std::vector<VolumeBox> water_volumes_;
    std::vector<VolumeBox> ladder_volumes_;
};

} // namespace gsr::physics

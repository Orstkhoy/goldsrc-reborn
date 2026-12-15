#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <span>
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
inline constexpr u8 kPlatform  = static_cast<u8>(1u << 3u);    // func_plat / func_train / func_tracktrain
} // namespace NavSolidFlags

struct DynamicSolidBox {
    Vec3 mins_goldsrc{};
    Vec3 maxs_goldsrc{};
    i32 entity_id = -1;
    u32 model_index = 0;         // 0 = AABB fallback; >= 1 = BSP submodel clip hull
    Vec3 hull_offset_goldsrc{};  // World-space offset of submodel's local clip hull
    Vec3 hull_pivot_goldsrc{};   // Pivot in local submodel space for yaw rotation
    f32 hull_yaw_radians = 0.0f; // CCW yaw around GoldSrc +Z (used by func_tracktrain)
    u8 nav_flags = NavSolidFlags::kDefault; // Classification for NavGraph (doors/breakables vs solid glass/walls)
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
// Uses Hull 1 (standing player: 32x32x72) and Hull 3 (crouching player: 32x32x36).
class BspCollisionWorld {
public:
    [[nodiscard]] Result<bool> load_from_bsp30(std::span<const u8> bsp_bytes);
    void clear() noexcept;

    void set_dynamic_solids(std::vector<DynamicSolidBox> solids);
    void set_water_volumes(std::vector<VolumeBox> volumes);
    void set_ladder_volumes(std::vector<VolumeBox> volumes);

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] const std::vector<DynamicSolidBox>& dynamic_solids() const noexcept { return dynamic_solids_; }
    [[nodiscard]] const std::vector<VolumeBox>& ladder_volumes() const noexcept { return ladder_volumes_; }
    [[nodiscard]] i32 point_contents(Vec3 point_goldsrc, u32 hull_index = 1) const noexcept;
    [[nodiscard]] bool is_in_water(Vec3 point_goldsrc) const noexcept;
    [[nodiscard]] bool is_touching_ladder(Vec3 origin_goldsrc, u32 hull_index = 1) const noexcept;
    [[nodiscard]] bool find_ladder_normal(Vec3 origin_goldsrc, u32 hull_index, Vec3& out_normal) const noexcept;
    [[nodiscard]] TraceResult trace_hull(Vec3 start_goldsrc, Vec3 end_goldsrc, u32 hull_index = 1) const noexcept;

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
    void trace_dynamic_solids(Vec3 start_g, Vec3 end_g, u32 hull_index, TraceResult& trace) const noexcept;

    bool valid_ = false;
    i32 head_nodes_[4] = {0, 0, 0, 0};
    std::vector<std::array<i32, 4>> model_head_nodes_;
    std::vector<Plane> planes_;
    std::vector<ClipNode> clipnodes_;
    std::vector<DynamicSolidBox> dynamic_solids_;
    std::vector<VolumeBox> water_volumes_;
    std::vector<VolumeBox> ladder_volumes_;
};

} // namespace gsr::physics

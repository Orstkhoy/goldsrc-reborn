#pragma once

#include "gsr/core/types.hpp"

#include <span>
#include <vector>

namespace gsr::physics {

inline constexpr i32 kContentsEmpty = -1;
inline constexpr i32 kContentsSolid = -2;
inline constexpr i32 kContentsWater = -3;
inline constexpr i32 kContentsSlime = -4;
inline constexpr i32 kContentsLava  = -5;
inline constexpr i32 kContentsSky   = -6;

struct TraceResult {
    bool all_solid = false;
    bool start_solid = false;
    bool in_open = false;
    bool in_water = false;
    f32 fraction = 1.0f;
    Vec3 end_pos{};      // In GoldSrc Z-up coordinates
    Vec3 plane_normal{}; // In GoldSrc Z-up coordinates
    f32 plane_dist = 0.0f;
};

// Authentic GoldSrc BSP v30 ClipNode hull collision world.
// Uses Hull 1 (standing player: 32x32x72) and Hull 3 (crouching player: 32x32x36).
class BspCollisionWorld {
public:
    [[nodiscard]] Result<bool> load_from_bsp30(std::span<const u8> bsp_bytes);
    void clear() noexcept;

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] i32 point_contents(Vec3 point_goldsrc, u32 hull_index = 1) const noexcept;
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
        i16 children[2]{};
    };

    [[nodiscard]] i32 resolve_head_node(u32 hull_index) const noexcept;
    [[nodiscard]] i32 hull_point_contents(i32 node_num, Vec3 p) const noexcept;
    bool recursive_hull_check(
        i32 head_node,
        i32 node_num,
        f32 p1f,
        f32 p2f,
        Vec3 p1,
        Vec3 p2,
        TraceResult& trace,
        u32 depth
    ) const noexcept;

    bool valid_ = false;
    i32 head_nodes_[4] = {0, 0, 0, 0};
    std::vector<Plane> planes_;
    std::vector<ClipNode> clipnodes_;
};

} // namespace gsr::physics

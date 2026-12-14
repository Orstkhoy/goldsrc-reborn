#pragma once

#include "gsr/core/types.hpp"
#include "gsr/physics/bsp_collision.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace gsr::ai {

namespace NavEdgeFlags {
inline constexpr u16 kNone        = 0u;
inline constexpr u16 kWalk        = 1u << 0;
inline constexpr u16 kCrouch      = 1u << 1; // Hull 3 vent / low duct
inline constexpr u16 kJump        = 1u << 2; // Step/gap > 18u
inline constexpr u16 kCrouchJump  = 1u << 3; // Crate/ledge requiring duck-jump
inline constexpr u16 kDrop        = 1u << 4; // Safe fall > 42u
inline constexpr u16 kLadder      = 1u << 5; // Vertical climb along ladder_normal
inline constexpr u16 kNoHostage   = 1u << 6; // Hostages cannot traverse this edge
inline constexpr u16 kNarrow      = 1u << 7; // Suppress teammate avoidance (doors/vents)
inline constexpr u16 kDoor        = 1u << 8; // Passes through a func_door
} // namespace NavEdgeFlags

namespace NavNodeFlags {
inline constexpr u16 kNone        = 0u;
inline constexpr u16 kCrouchOnly  = 1u << 0;
inline constexpr u16 kCoverSpot   = 1u << 1; // High 8-ray occlusion
inline constexpr u16 kSniperSpot  = 1u << 2; // Long open sightline + backing cover
inline constexpr u16 kChokepoint  = 1u << 3; // High shortest-path traffic_count
inline constexpr u16 kCampSpot    = 1u << 4; // radius = 0 precision spot with yawMin/yawMax
inline constexpr u16 kHazard      = 1u << 5; // trigger_hurt / lava
inline constexpr u16 kShelter     = 1u << 6; // Safe bunker (e.g., crossfire airstrike)
inline constexpr u16 kBombsiteA   = 1u << 7;
inline constexpr u16 kBombsiteB   = 1u << 8;
inline constexpr u16 kHostageZone = 1u << 9;
inline constexpr u16 kRescueZone  = 1u << 10;
} // namespace NavNodeFlags

struct NavNode {
    Vec3 origin_g{};             // Immutable floor-grounded GoldSrc Z-up origin
    f32 radius = 48.0f;          // 0 for precision camp/sniper spots
    f32 yaw_min_deg = 0.0f;      // Camp/sniper watch arc
    f32 yaw_max_deg = 360.0f;
    u16 flags = NavNodeFlags::kNone;
    u16 traffic_count = 0;       // Load-time chokepoint score
    std::array<f32, 2> danger = {0.0f, 0.0f};       // Team 0 (T/FFA), Team 1 (CT)
    std::array<i32, 2> danger_index = {-1, -1};     // Killer's node index for pre-aim/nades
    std::array<f32, 2> reservation = {0.0f, 0.0f};  // In-flight teammate path reservation
};

struct NavEdge {
    i32 to_node = -1;
    f32 cost = 1.0f;
    u16 flags = NavEdgeFlags::kWalk;
    Vec3 ladder_normal_g{};
};

struct NavPathQuery {
    i32 start_node = -1;
    i32 goal_node = -1;
    u8 team_slot = 0;            // 0 = T/FFA, 1 = CT
    f32 aggression = 0.5f;       // Danger weight = max(0.05, 1.2 - aggression)
    bool is_hostage = false;
    std::span<const i32> blacklisted_nodes{};
};

struct NavGraphConfig {
    f32 grid_step = 72.0f;
    i32 max_nodes = 3200;
    f32 max_link_dist = 128.0f;
    f32 hash_cell_size = 128.0f;
};

struct NavDebugEdge {
    Vec3 a_g{};
    Vec3 b_g{};
    u16 flags = 0;
    f32 max_danger = 0.0f;
};

class NavGraph {
public:
    void clear() noexcept;

    // Builds floor-grounded NavGraph from BSP collision world + seed origins (spawns/objectives).
    void build_from_bsp(
        const physics::BspCollisionWorld& world,
        std::span<const Vec3> seed_origins_g,
        const NavGraphConfig& cfg = {}
    );

    // Programmatic node/edge insertion (for unit tests and custom map annotations).
    i32 add_node(const NavNode& node);
    void add_edge(i32 from_node, const NavEdge& edge);
    void finalize_csr();

    // Spatial-hashed nearest node with 3D distance + optional LOS verification on multi-floor maps.
    [[nodiscard]] i32 nearest_node(
        Vec3 pos_g,
        const physics::BspCollisionWorld* world_for_los = nullptr,
        f32 max_search_radius = 384.0f
    ) const noexcept;

    // Fast CSR A* pathfinder with danger heatmap & teammate path reservation weighting.
    [[nodiscard]] bool find_path(const NavPathQuery& query, std::vector<i32>& out_nodes) const;

    // YAPB/ZBot decaying danger heatmap + killer-node tracking.
    void record_death_danger(i32 victim_node, i32 killer_node, u8 team_slot, f32 amount = 1.0f) noexcept;
    void decay_danger(f32 dt_s, f32 half_life_s = 35.0f) noexcept;

    // In-flight teammate path reservation (prevents Round-1 conga-lining).
    void reserve_path(std::span<const i32> path_nodes, u8 team_slot, f32 penalty = 0.45f) noexcept;
    void decay_reservations(f32 dt_s) noexcept;

    // Load-time 8-ray cover/sniper tagging and chokepoint traffic scoring (< 100 ms).
    void analyze_tactical_heuristics(const physics::BspCollisionWorld& world);

    // Accessors
    [[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }
    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::size_t edge_count() const noexcept { return csr_edges_.size(); }
    [[nodiscard]] const NavNode& node(i32 idx) const noexcept { return nodes_[static_cast<std::size_t>(idx)]; }
    [[nodiscard]] NavNode& node_mut(i32 idx) noexcept { return nodes_[static_cast<std::size_t>(idx)]; }
    [[nodiscard]] std::span<const NavEdge> edges_from(i32 idx) const noexcept;

    // Collects nearby edges for bot_debug 2 overlay.
    void collect_debug_edges(Vec3 center_g, f32 radius, std::vector<NavDebugEdge>& out_edges) const;

private:
    struct CellKey {
        i32 x = 0, y = 0, z = 0;
        bool operator==(const CellKey& o) const noexcept { return x == o.x && y == o.y && z == o.z; }
    };
    struct CellHash {
        std::size_t operator()(const CellKey& k) const noexcept {
            const std::size_t h1 = static_cast<std::size_t>(k.x) * 73856093u;
            const std::size_t h2 = static_cast<std::size_t>(k.y) * 19349663u;
            const std::size_t h3 = static_cast<std::size_t>(k.z) * 83492791u;
            return h1 ^ h2 ^ h3;
        }
    };

    [[nodiscard]] CellKey to_cell(Vec3 p) const noexcept;
    void rebuild_spatial_hash();

    struct NavSearchScratch {
        struct OpenItem {
            f32 f = 0.0f;
            i32 node = -1;
            bool operator>(const OpenItem& o) const noexcept { return f > o.f; }
        };
        std::vector<f32> g_score;
        std::vector<i32> parent;
        std::vector<u8> closed;
        std::vector<OpenItem> open_heap;
        std::vector<i32> hop1;
        std::vector<i32> visited_list;
    };

    f32 hash_cell_size_ = 128.0f;
    std::vector<NavNode> nodes_;
    std::vector<std::vector<NavEdge>> staging_edges_;
    std::vector<u32> csr_offsets_;
    std::vector<NavEdge> csr_edges_;
    std::unordered_map<CellKey, std::vector<i32>, CellHash> spatial_hash_;
    mutable NavSearchScratch search_scratch_;
};

} // namespace gsr::ai

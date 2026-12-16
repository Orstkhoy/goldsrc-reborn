#pragma once

#include "gsr/core/types.hpp"
#include "gsr/physics/bsp_collision.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace gsr::ai {

namespace NavEdgeFlags {
inline constexpr u16 kNone          = 0u;
inline constexpr u16 kWalk          = 1u << 0;
inline constexpr u16 kCrouch        = 1u << 1; // Hull 3 vent / low duct
inline constexpr u16 kJump          = 1u << 2; // Step/gap > 18u
inline constexpr u16 kCrouchJump    = 1u << 3; // Crate/ledge requiring duck-jump
inline constexpr u16 kDrop          = 1u << 4; // Safe fall > 42u
inline constexpr u16 kLadder        = 1u << 5; // Vertical climb along ladder_normal
inline constexpr u16 kNoHostage     = 1u << 6; // Hostages cannot traverse this edge
inline constexpr u16 kNarrow        = 1u << 7; // Suppress teammate avoidance (doors/vents)
inline constexpr u16 kDoor          = 1u << 8; // Passes through a func_door / button
inline constexpr u16 kBreakable     = 1u << 9; // Passes through breakable glass/vent
inline constexpr u16 kLongJump      = 1u << 10; // 140-280u gap requiring HL1 long-jump
inline constexpr u16 kTeleport      = 1u << 11; // Directed trigger_teleport -> destination edge
inline constexpr u16 kPlatform      = 1u << 12; // Vertical func_plat / func_platrot elevator edge

// Explicit kEdge* aliases
inline constexpr u16 kEdgeDrop      = kDrop;
inline constexpr u16 kEdgeLadder    = kLadder;
inline constexpr u16 kEdgeDoor      = kDoor;
inline constexpr u16 kEdgeBreakable = kBreakable;
inline constexpr u16 kEdgeLongJump  = kLongJump;
inline constexpr u16 kEdgeTeleport  = kTeleport;
inline constexpr u16 kEdgePlatform  = kPlatform;
} // namespace NavEdgeFlags

namespace NavNodeFlags {
inline constexpr u16 kNone        = 0u;
inline constexpr u16 kCrouchOnly  = 1u << 0;
inline constexpr u16 kCoverSpot   = 1u << 1; // High 8-ray occlusion or waist-high cover
inline constexpr u16 kSniperSpot  = 1u << 2; // Long open sightline + backing cover
inline constexpr u16 kChokepoint  = 1u << 3; // High shortest-path traffic_count
inline constexpr u16 kCampSpot    = 1u << 4; // radius = 0 precision spot with yawMin/yawMax
inline constexpr u16 kHazard      = 1u << 5; // trigger_hurt / lava
inline constexpr u16 kShelter     = 1u << 6; // Safe bunker (e.g., crossfire airstrike)
inline constexpr u16 kBombsiteA   = 1u << 7;
inline constexpr u16 kBombsiteB   = 1u << 8;
inline constexpr u16 kHostageZone = 1u << 9;
inline constexpr u16 kRescueZone  = 1u << 10;
inline constexpr u16 kHighGround  = 1u << 11; // Elevated vantage point
} // namespace NavNodeFlags

enum class NavSectorKind : u8 {
    Chokepoint = 0,
    SniperNest = 1,
    CoverCluster = 2,
    HighGround = 3,
    ItemStation = 4,
    Bunker = 5
};

struct NavSectorCallout {
    u32 id = 0;
    Vec3 position{};
    f32 radius = 0.0f;
    u8 kind = 0;       // NavSectorKind
    f32 exposure = 0.0f;
    char label[32]{};
};

struct MapLearningReport {
    u32 total_nodes = 0;
    u32 total_edges = 0;
    u32 walk_edges = 0;
    u32 crouch_edges = 0;
    u32 jump_edges = 0;
    u32 longjump_edges = 0;
    u32 drop_edges = 0;
    u32 ladder_edges = 0;
    u32 door_edges = 0;
    u32 breakable_edges = 0;
    u32 teleport_edges = 0;
    u32 platform_edges = 0;

    f32 avg_exposure = 0.0f;
    f32 max_exposure = 0.0f;

    u32 sector_callout_count = 0;
    u32 chokepoint_count = 0;
    u32 sniper_nest_count = 0;
    u32 cover_spot_count = 0;
    u32 half_cover_count = 0;
    u32 high_ground_count = 0;
    u32 bunker_count = 0;

    std::vector<std::string> summary_lines{};
};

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
    bool half_cover = false;     // Waist-high crouch cover (crate/sandbag/low wall)
    f32 exposure_score = 0.0f;   // 0.0 (enclosed) .. 1.0 (wide open sightlines)
};

struct NavEdge {
    i32 to_node = -1;
    f32 cost = 1.0f;
    u16 flags = NavEdgeFlags::kWalk;
    Vec3 ladder_normal_g{};
};

struct NavTeleportLink {
    Vec3 trigger_mins_g{};
    Vec3 trigger_maxs_g{};
    Vec3 dest_origin_g{};
};

struct NavPlatformLink {
    Vec3 mins_g{};
    Vec3 maxs_g{};
    Vec3 bottom_pos_g{};
    Vec3 top_pos_g{};
};

struct NavPathQuery {
    i32 start_node = -1;
    i32 goal_node = -1;
    u8 team_slot = 0;            // 0 = T/FFA, 1 = CT
    f32 aggression = 0.5f;       // Danger weight = max(0.05, 1.2 - aggression)
    bool is_hostage = false;
    std::span<const i32> blacklisted_nodes{};
    const physics::BspCollisionWorld* world_for_smoothing = nullptr;
    bool smooth_path = true;     // String-pulling to skip redundant collinear/LOS waypoints
    f32 exposure_weight = 0.0f;  // Extra weight for exposure_score on flank/safe-path queries
};

struct NavGraphConfig {
    f32 grid_step = 64.0f;
    i32 max_nodes = 8192;
    f32 max_link_dist = 144.0f;
    f32 hash_cell_size = 128.0f;
    std::span<const NavTeleportLink> teleports{};
    std::span<const NavPlatformLink> platforms{};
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

    // Alias matching world-learning terminology; builds NavGraph, analyzes exposure/cover, and logs report.
    void build_from_world(
        const physics::BspCollisionWorld& world,
        std::span<const Vec3> seed_origins_g,
        const NavGraphConfig& cfg = {}
    ) {
        build_from_bsp(world, seed_origins_g, cfg);
    }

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

    // Fast CSR A* pathfinder with danger heatmap, exposure weighting, reservation, and string-pulling.
    [[nodiscard]] bool find_path(const NavPathQuery& query, std::vector<i32>& out_nodes) const;

    // String-pulls a node path using collinearity + optional BSP hull LOS checks.
    void smooth_path(
        const physics::BspCollisionWorld* world,
        std::vector<i32>& in_out_nodes
    ) const;

    // YAPB/ZBot decaying danger heatmap + killer-node tracking.
    void record_death_danger(i32 victim_node, i32 killer_node, u8 team_slot, f32 amount = 1.0f) noexcept;
    void decay_danger(f32 dt_s, f32 half_life_s = 35.0f) noexcept;

    // In-flight teammate path reservation (prevents Round-1 conga-lining).
    void reserve_path(std::span<const i32> path_nodes, u8 team_slot, f32 penalty = 0.45f) noexcept;
    void decay_reservations(f32 dt_s) noexcept;

    // Load-time 8-ray exposure, half-cover, chokepoint traffic, sector callouts & MapLearningReport (< 100 ms).
    void analyze_tactical_heuristics(const physics::BspCollisionWorld& world);

    // Accessors
    [[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }
    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::size_t edge_count() const noexcept { return csr_edges_.size(); }
    [[nodiscard]] const NavNode& node(i32 idx) const noexcept { return nodes_[static_cast<std::size_t>(idx)]; }
    [[nodiscard]] NavNode& node_mut(i32 idx) noexcept { return nodes_[static_cast<std::size_t>(idx)]; }
    [[nodiscard]] std::span<const NavEdge> edges_from(i32 idx) const noexcept;
    [[nodiscard]] const std::vector<NavSectorCallout>& sector_callouts() const noexcept { return sector_callouts_; }
    [[nodiscard]] const MapLearningReport& learning_report() const noexcept { return learning_report_; }

    // Collects nearby edges for bot_debug 2 overlay.
    void collect_debug_edges(Vec3 center_g, f32 radius, std::vector<NavDebugEdge>& out_edges) const;

private:
    struct CellKey {
        i32 x = 0, y = 0, z = 0;
        bool operator==(const CellKey& o) const noexcept { return x == o.x && y == o.y && z == o.z; }
    };
    static constexpr std::size_t kStagingBucketCount = 16384u;
    static constexpr std::size_t kMaxDenseGridCells  = 524288u;

    [[nodiscard]] static std::size_t hash_cell_key(CellKey k) noexcept {
        const std::size_t h1 = static_cast<std::size_t>(static_cast<u32>(k.x)) * 73856093u;
        const std::size_t h2 = static_cast<std::size_t>(static_cast<u32>(k.y)) * 19349663u;
        const std::size_t h3 = static_cast<std::size_t>(static_cast<u32>(k.z)) * 83492791u;
        return (h1 ^ h2 ^ h3) & (kStagingBucketCount - 1u);
    }

    [[nodiscard]] CellKey to_cell(Vec3 p) const noexcept;
    void insert_staging_cell(i32 node_idx, CellKey ck);
    void rebuild_spatial_grid();
    [[nodiscard]] std::span<const i32> dense_cell_nodes(i32 cx, i32 cy, i32 cz) const noexcept;
    [[nodiscard]] std::span<const i32> cell_nodes(i32 cx, i32 cy, i32 cz, std::vector<i32>& fallback) const;
    [[nodiscard]] bool has_walkable_edge_flags(i32 from_node, i32 to_node, u16& out_flags) const noexcept;

    struct NavSearchScratch {
        struct OpenItem {
            f32 f = 0.0f;
            i32 node = -1;
            bool operator>(const OpenItem& o) const noexcept { return f > o.f; }
        };
        std::vector<f32> g_score;
        std::vector<i32> parent;
        std::vector<u8> closed;
        std::vector<u32> node_gen;
        u32 generation = 0u;
        std::vector<OpenItem> open_heap;
        std::vector<i32> hop1;
        std::vector<i32> visited_list;
        std::vector<u8> danger_visited;
    };

    f32 hash_cell_size_ = 128.0f;
    std::vector<NavNode> nodes_;
    std::vector<std::vector<NavEdge>> staging_edges_;
    std::vector<u32> csr_offsets_;
    std::vector<NavEdge> csr_edges_;

    std::vector<i32> staging_bucket_heads_;
    std::vector<i32> staging_node_next_;
    std::vector<CellKey> staging_node_cells_;

    bool dense_grid_valid_ = false;
    i32 grid_min_x_ = 0;
    i32 grid_min_y_ = 0;
    i32 grid_min_z_ = 0;
    i32 grid_dim_x_ = 0;
    i32 grid_dim_y_ = 0;
    i32 grid_dim_z_ = 0;
    std::vector<u32> grid_cell_offsets_;
    std::vector<i32> grid_cell_nodes_;
    std::vector<NavSectorCallout> sector_callouts_;
    MapLearningReport learning_report_{};
    mutable NavSearchScratch search_scratch_;
};

} // namespace gsr::ai

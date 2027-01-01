// How characters and monsters get around corners: the info_node points of a map, and the doors they open.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

namespace {

constexpr f32 kStride = 16.0f;
constexpr f32 kStairs = 18.0f;
constexpr f32 kMaxLink = 512.0f;          // Between two nodes, and from a node to somebody
constexpr std::size_t kMaxLinks = 8;      // Per node
constexpr std::size_t kMaxNearNodes = 4;  // Where a way can begin or end
constexpr int kNodesPerTick = 4;          // Looking for links is slow, so a map is done after half a second
constexpr f32 kStuckSeconds = 0.3f;
constexpr f32 kWaySeconds = 1.0f;         // Between two searches of one NPC
constexpr f32 kShortcutSeconds = 0.5f;    // How often it looks whether it can go straight on again
constexpr f32 kNodeReached = 20.0f;
constexpr f32 kGoalMoved = 128.0f;        // Then the old way is worth nothing any more

// Spawnflags of doors
constexpr i32 kDoorUseOnly = 256;
constexpr i32 kDoorNoMonsters = 512;


} // namespace

// ----------------------------------------------------------------------------------------------------------------
// Doors
// ----------------------------------------------------------------------------------------------------------------

// The door that this NPC can open itself: the same that a player can, unless the map keeps monsters out. A door with a
// name waits for its button, except when it is one that has to be used.
WorldSimulation::BrushEntity* WorldSimulation::door_for_npc(const NpcEntity& npc, i32 entity_id) {
    if (!npc.opens_doors || entity_id < 0) return nullptr;
    const auto door = std::find_if(entities_.begin(), entities_.end(), [&](const BrushEntity& ent) { return ent.id == entity_id; });
    if (door == entities_.end() || door->killed || (door->kind != BrushEntityKind::Door && door->kind != BrushEntityKind::DoorRotating)) return nullptr;
    if ((door->spawnflags & kDoorNoMonsters) != 0) return nullptr;
    if (!door->targetname.empty() && (door->spawnflags & kDoorUseOnly) == 0) return nullptr;
    if (!door->master.empty() && !is_master_triggered(door->master)) return nullptr;
    return &*door;
}

void WorldSimulation::open_door_for_npc(const NpcEntity& npc, i32 entity_id) {
    BrushEntity* door = door_for_npc(npc, entity_id);
    if (door != nullptr && door->state == MoverState::Closed) activate_entity(*door);
}

// ----------------------------------------------------------------------------------------------------------------
// Links between nodes
// ----------------------------------------------------------------------------------------------------------------

// Could this NPC walk straight on from one place to another, apart from what is in `met`?
bool WorldSimulation::can_walk(const NpcEntity& npc, Vec3 from, Vec3 to, const NpcFrame& f, WalkObstacles& met) {
    const u32 hull = npc_hull(npc);
    const f32 half_h = npc_hull_half_height(hull);
    const auto trace = [&](Vec3 a, Vec3 b) {
        auto tr = f.collision->trace_hull_ignoring(a, b, hull, npc_solid_id(npc));
        for (int i = 0; i < 4 && tr.fraction < 1.0f; ++i) { // Others walk away, and doors open
            const bool opens = door_for_npc(npc, tr.hit_entity_id) != nullptr;
            if (!opens && tr.hit_entity_id > npc_solid_id(0)) break;
            met.door = met.door || opens;
            tr = f.collision->trace_hull_ignoring(a, b, hull, tr.hit_entity_id);
        }
        return tr;
    };
    Vec3 at{from.x, from.y, from.z + half_h + 1.0f};
    const int strides = static_cast<int>(std::ceil(length_xy(math::sub(to, from)) / kStride));
    for (int i = 0; i < strides; ++i) {
        const Vec3 left{to.x - at.x, to.y - at.y, 0.0f};
        const f32 dist = length_xy(left);
        if (dist < 1.0f) break;
        const Vec3 step = scaled(left, std::min(kStride, dist) / dist);
        auto tr = trace(at, math::add(at, step));
        if (tr.start_solid || tr.all_solid) return false;
        if (tr.fraction < 1.0f) {
            const auto up = trace(at, {at.x, at.y, at.z + kStairs});
            if (up.start_solid || up.all_solid) return false;
            tr = trace(up.end_pos, math::add(up.end_pos, step));
            if (tr.start_solid || tr.all_solid || tr.fraction < 1.0f) return false;
        }
        const auto down = trace(tr.end_pos, {tr.end_pos.x, tr.end_pos.y, tr.end_pos.z - 2.0f * kStairs});
        if (down.start_solid || down.all_solid || down.fraction >= 1.0f) return false; // A hole
        at = down.end_pos;
        at.z += 0.1f;
        met.clip = met.clip || find_monster_clip(npc, {at.x, at.y, at.z - half_h}) != nullptr;
    }
    return std::abs(at.z - half_h - to.z) < 2.0f * kStairs;
}

bool WorldSimulation::can_walk_straight(const NpcEntity& npc, Vec3 from, Vec3 to, const NpcFrame& f) {
    WalkObstacles met{};
    return can_walk(npc, from, to, f, met) && !(met.clip && npc.hits_monsterclip);
}

// Finds the links of a few nodes, once somebody needs a way. They stay the same for the whole map.
void WorldSimulation::step_walk_nodes(const NpcFrame& f) {
    if (f.collision == nullptr) return;
    for (u32 size = 0; size < kWalkSizes; ++size) {
        if (!walk_links_wanted_[size]) continue;
        NpcEntity walker{}; // Somebody of that size who may open doors
        walker.opens_doors = true;
        walker.radius = size == 1u ? 40.0f : 16.0f;
        walker.height = size == 2u ? 36.0f : 72.0f;
        for (int n = 0; n < kNodesPerTick && walk_links_done_[size] < walk_nodes_.size(); ++n) {
            const std::size_t index = walk_links_done_[size]++;
            std::vector<std::pair<f32, std::size_t>> near;
            for (std::size_t i = 0; i < walk_nodes_.size(); ++i) {
                const f32 dist = math::length(math::sub(walk_floor(i, f), walk_floor(index, f)));
                if (i != index && dist <= kMaxLink) near.emplace_back(dist, i);
            }
            std::sort(near.begin(), near.end());
            auto& links = walk_nodes_[index].links[size];
            for (const auto& [dist, i] : near) {
                if (links.size() >= kMaxLinks) break;
                WalkObstacles met{};
                if (can_walk(walker, walk_floor(index, f), walk_floor(i, f), f, met)) links.push_back({static_cast<u32>(i), dist, met});
            }
        }
    }
}

// Mappers put nodes a bit above the floor
Vec3 WorldSimulation::walk_floor(std::size_t index, const NpcFrame& f) {
    auto& node = walk_nodes_[index];
    if (!node.on_floor) {
        node.on_floor = true;
        const Vec3 from{node.at.x, node.at.y, node.at.z + 4.0f};
        const auto tr = f.collision->trace_hull(from, {from.x, from.y, from.z - 256.0f}, 0u);
        if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) node.at = tr.end_pos;
    }
    return node.at;
}

// ----------------------------------------------------------------------------------------------------------------
// Ways
// ----------------------------------------------------------------------------------------------------------------

// The shortest way along the nodes. Empty when there is none.
std::vector<Vec3> WorldSimulation::find_way(const NpcEntity& npc, Vec3 goal, const NpcFrame& f) {
    const u32 hull = npc_hull(npc);
    const u32 size = hull - 1u;
    const auto close_ones = [&](Vec3 to) {
        std::vector<std::pair<f32, std::size_t>> near;
        for (std::size_t i = 0; i < walk_nodes_.size(); ++i) {
            const f32 dist = math::length(math::sub(walk_floor(i, f), to));
            if (dist <= kMaxLink) near.emplace_back(dist, i);
        }
        std::sort(near.begin(), near.end());
        return near;
    };
    constexpr f32 kFar = std::numeric_limits<f32>::max();
    std::vector<f32> cost(walk_nodes_.size(), kFar), to_goal(walk_nodes_.size(), kFar);
    std::vector<i32> from(walk_nodes_.size(), -1);
    using Entry = std::pair<f32, std::size_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    std::size_t found = 0;
    for (const auto& [dist, i] : close_ones(goal)) {
        if (found >= kMaxNearNodes) break;
        if (!can_walk_straight(npc, walk_nodes_[i].at, goal, f)) continue;
        to_goal[i] = dist;
        ++found;
    }
    if (found == 0) return {};
    found = 0;
    for (const auto& [dist, i] : close_ones(npc.origin_goldsrc)) {
        if (found >= kMaxNearNodes) break;
        if (!can_walk_straight(npc, npc.origin_goldsrc, walk_nodes_[i].at, f)) continue;
        cost[i] = dist;
        open.emplace(dist, i);
        ++found;
    }
    i32 last = -1;
    f32 best = kFar;
    while (!open.empty()) {
        const auto [so_far, i] = open.top();
        open.pop();
        if (so_far > cost[i]) continue;
        if (so_far >= best) break;
        if (to_goal[i] < kFar && so_far + to_goal[i] < best) {
            best = so_far + to_goal[i];
            last = static_cast<i32>(i);
        }
        for (const auto& link : walk_nodes_[i].links[size]) {
            if ((link.met.door && !npc.opens_doors) || (link.met.clip && npc.hits_monsterclip)) continue;
            const f32 next = so_far + link.length;
            if (next >= cost[link.to]) continue;
            cost[link.to] = next;
            from[link.to] = static_cast<i32>(i);
            open.emplace(next, link.to);
        }
    }
    std::vector<Vec3> way;
    for (i32 i = last; i >= 0; i = from[static_cast<std::size_t>(i)]) way.push_back(walk_nodes_[static_cast<std::size_t>(i)].at);
    std::reverse(way.begin(), way.end());
    return way;
}

// Walks up to `distance` towards `goal`: straight on, and along the nodes when something is in the way.
void WorldSimulation::walk_npc(NpcEntity& npc, Vec3 goal, f32 distance, const NpcFrame& f) {
    npc.moving = true;
    npc.way_wait = std::max(0.0f, npc.way_wait - f.dt);
    if (!npc.way.empty()) {
        npc.way_shortcut -= f.dt;
        const bool looks = npc.way_shortcut <= 0.0f;
        if (looks) npc.way_shortcut = kShortcutSeconds;
        if (math::length(math::sub(goal, npc.way_goal)) > kGoalMoved || (looks && can_walk_straight(npc, npc.origin_goldsrc, goal, f))) {
            npc.way.clear();
        } else if (length_xy(math::sub(npc.way.front(), npc.origin_goldsrc)) < kNodeReached) {
            npc.way.erase(npc.way.begin());
        }
    }
    const Vec3 before = npc.origin_goldsrc;
    const Vec3 d = math::sub(npc.way.empty() ? goal : npc.way.front(), before);
    const f32 dist = length_xy(d);
    if (dist < 0.01f) return;
    const f32 step = std::min(distance, dist);
    npc.yaw_radians = std::atan2(d.y, d.x);
    move_npc(npc, d.x * step / dist, d.y * step / dist, f);
    if (f.collision == nullptr) return;

    const bool stuck = length_xy(math::sub(npc.origin_goldsrc, before)) < step * 0.3f;
    npc.way_stuck = stuck ? npc.way_stuck + f.dt : 0.0f;
    if (npc.way_stuck < kStuckSeconds || npc.way_wait > 0.0f) return;
    if (!walk_nodes_.empty()) {
        const u32 size = npc_hull(npc) - 1u;
        walk_links_wanted_[size] = true;
        if (walk_links_done_[size] < walk_nodes_.size()) return; // In a moment
    }
    npc.way_stuck = 0.0f;
    npc.way_wait = kWaySeconds;
    if (!walk_nodes_.empty()) npc.way = find_way(npc, goal, f);
    if (npc.way.empty()) npc.way = find_way_in_network(npc, goal, f); // The map does not know one, but the bots may
    npc.way_goal = goal;
    npc.way_shortcut = kShortcutSeconds;
}

} // namespace gsr::world

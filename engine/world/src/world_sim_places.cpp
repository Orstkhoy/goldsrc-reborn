// Where somebody who fights goes: into cover, to a place with a view, around the enemy, or away from a grenade.
// Close places are tried first. After that, the path network of the bots knows more of them, also around corners.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/ai/nav_graph.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

namespace {

constexpr f32 kPlaceDistance = 600.0f;
constexpr f32 kFlankDistance = 900.0f;
constexpr f32 kPersonalSpace = 48.0f;
constexpr f32 kAboveFloor = 36.0f;     // The nodes of the network lie where the middle of a player is
constexpr f32 kFlankAngle = 0.64f;     // Cosine of 50 degrees
constexpr std::size_t kMostChecked = 14;

} // namespace

// Is somebody of his side there already, or on his way, or has somebody died there?
bool WorldSimulation::is_place_taken(const NpcEntity& npc, Vec3 place, Vec3 enemy_eye) {
    for (const auto& other : npcs_) {
        if (&other == &npc || !other.alive || !other.visible || are_enemies(npc, other)) continue;
        const bool goes = other.soldier.task == SoldierMind::Task::Hide || other.soldier.task == SoldierMind::Task::Move;
        if (length_xy(math::sub(goes ? other.soldier.place : other.origin_goldsrc, place)) < kPersonalSpace) return true;
    }
    const ai::SquadBlackboard* const board = squad_of(npc);
    const f32 yaw = std::atan2(enemy_eye.y - place.y, enemy_eye.x - place.x) * 180.0f / math::kPi;
    return board != nullptr && board->is_angle_recently_punished(place, yaw, npc_clock_, 96.0f);
}

bool WorldSimulation::is_good_place(const NpcEntity& npc, Vec3 place, Vec3 enemy_eye, FightPlace kind, const NpcFrame& f) {
    const bool hidden = kind == FightPlace::Cover;
    const f32 to_enemy = math::length(math::sub(place, enemy_eye));
    if (to_enemy < 128.0f || is_place_taken(npc, place, enemy_eye)) return false;
    if (kind == FightPlace::Flank) { // From another side than before
        const Vec3 now = math::normalize({npc.origin_goldsrc.x - enemy_eye.x, npc.origin_goldsrc.y - enemy_eye.y, 0.0f});
        const Vec3 then = math::normalize({place.x - enemy_eye.x, place.y - enemy_eye.y, 0.0f});
        if (to_enemy > kFlankDistance || math::dot(now, then) > kFlankAngle) return false;
    }
    const f32 eye = npc_eye(npc).z - npc.origin_goldsrc.z;
    return is_free_view(enemy_eye, {place.x, place.y, place.z + (hidden ? eye * 0.8f : eye)}, npc_solid_id(npc), f) != hidden;
}

// The way there goes into `npc.way`, and walk_npc follows it.
bool WorldSimulation::find_place_in_network(NpcEntity& npc, Vec3 enemy_eye, FightPlace kind, const NpcFrame& f, Vec3& out) {
    if (nav_graph_ == nullptr || nav_graph_->empty() || npc_hull(npc) != 1u) return false;
    const Vec3 from{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + kAboveFloor};
    const f32 reach = kind == FightPlace::Flank ? kFlankDistance : kPlaceDistance;
    std::vector<std::pair<f32, i32>> near;
    for (i32 i = 0; i < static_cast<i32>(nav_graph_->node_count()); ++i) {
        const auto& node = nav_graph_->node(i);
        const f32 distance = math::length(math::sub(node.origin_g, from));
        if (distance < 64.0f || distance > reach || (node.flags & (ai::NavNodeFlags::kCrouchOnly | ai::NavNodeFlags::kHazard)) != 0) continue;
        const bool suits = kind == FightPlace::Cover ? (node.flags & ai::NavNodeFlags::kCoverSpot) != 0 : node.half_cover;
        near.emplace_back(distance * (suits ? 0.6f : 1.0f), i);
    }
    std::sort(near.begin(), near.end());
    std::size_t checked = 0;
    for (const auto& [score, i] : near) {
        const Vec3 at = nav_graph_->node(i).origin_g;
        const Vec3 place{at.x, at.y, at.z - kAboveFloor};
        if (kind == FightPlace::Flank) { // Cheap, and most of them fail it
            const Vec3 now{from.x - enemy_eye.x, from.y - enemy_eye.y, 0.0f}, then{place.x - enemy_eye.x, place.y - enemy_eye.y, 0.0f};
            if (math::dot(math::normalize(now), math::normalize(then)) > kFlankAngle) continue;
        }
        if (++checked > kMostChecked) break;
        if (!is_good_place(npc, place, enemy_eye, kind, f)) continue;
        auto way = find_way_in_network(npc, place, f);
        if (way.empty()) continue;
        f32 length = 0.0f, closest = 1e9f;
        Vec3 last = npc.origin_goldsrc;
        for (const Vec3 step : way) {
            length += length_xy(math::sub(step, last));
            closest = std::min(closest, math::length(math::sub(step, enemy_eye)));
            last = step;
        }
        if (length > reach * 1.6f || closest < 160.0f) continue; // Not past the enemy
        npc.way = std::move(way);
        npc.way_goal = out = place;
        return true;
    }
    return false;
}

// The shortest way in the network of the bots. Empty when there is none that somebody can walk.
std::vector<Vec3> WorldSimulation::find_way_in_network(const NpcEntity& npc, Vec3 goal, const NpcFrame& f) const {
    if (nav_graph_ == nullptr || nav_graph_->empty() || npc_hull(npc) != 1u) return {};
    ai::NavPathQuery query{};
    query.start_node = nav_graph_->nearest_node({npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + kAboveFloor}, f.collision, 192.0f);
    query.goal_node = nav_graph_->nearest_node({goal.x, goal.y, goal.z + kAboveFloor}, f.collision, 192.0f);
    query.is_hostage = true; // No ladders, lifts, long falls and jumps
    query.smooth_path = false;
    std::vector<i32> nodes;
    if (query.start_node < 0 || query.goal_node < 0 || !nav_graph_->find_path(query, nodes)) return {};
    std::vector<Vec3> way;
    for (std::size_t k = 0; k < nodes.size(); ++k) {
        if (k > 0) {
            const auto edges = nav_graph_->edges_from(nodes[k - 1]);
            const auto edge = std::find_if(edges.begin(), edges.end(), [&](const ai::NavEdge& e) { return e.to_node == nodes[k]; });
            constexpr u16 kClosed = ai::NavEdgeFlags::kBreakable | ai::NavEdgeFlags::kTeleport;
            if (edge != edges.end() && ((edge->flags & kClosed) != 0 || ((edge->flags & ai::NavEdgeFlags::kDoor) != 0 && !npc.opens_doors))) return {};
        }
        const Vec3 at = nav_graph_->node(nodes[k]).origin_g;
        way.push_back({at.x, at.y, at.z - kAboveFloor});
    }
    return way;
}

bool WorldSimulation::find_fight_place(NpcEntity& npc, Vec3 enemy_eye, FightPlace kind, const NpcFrame& f, Vec3& out) {
    if (f.collision == nullptr) return false;
    const Vec3 from = npc.origin_goldsrc;
    const auto fits = [&](Vec3 place) { return is_good_place(npc, place, enemy_eye, kind, f) && can_walk_straight(npc, from, place, f); };
    if (kind != FightPlace::Flank) {
        const f32 dx = enemy_eye.x - from.x, dy = enemy_eye.y - from.y;
        const f32 length = std::max(1.0f, std::hypot(dx, dy));
        const f32 first_side = npc_random() < 0.5f ? 1.0f : -1.0f;
        for (const f32 steps : {64.0f, 112.0f, 160.0f, 208.0f}) {
            for (const f32 side : {first_side, -first_side}) {
                const Vec3 place{from.x - dy / length * steps * side, from.y + dx / length * steps * side, from.z};
                if (!fits(place)) continue;
                out = place;
                return true;
            }
        }
    }
    std::vector<std::pair<f32, std::size_t>> near;
    for (std::size_t i = 0; i < walk_nodes_.size(); ++i) {
        const f32 distance = math::length(math::sub(walk_floor(i, f), from));
        if (distance > 32.0f && distance <= kPlaceDistance) near.emplace_back(distance, i);
    }
    std::sort(near.begin(), near.end());
    if (near.size() > kMostChecked) near.resize(kMostChecked);
    for (const auto& [distance, i] : near) {
        if (!fits(walk_nodes_[i].at)) continue;
        out = walk_nodes_[i].at;
        return true;
    }
    return find_place_in_network(npc, enemy_eye, kind, f, out);
}

// Away from a grenade: as far as possible, and best around a corner.
bool WorldSimulation::find_way_out(NpcEntity& npc, Vec3 danger, const NpcFrame& f, Vec3& out) {
    if (find_fight_place(npc, {danger.x, danger.y, danger.z + 16.0f}, FightPlace::Cover, f, out)) return true;
    f32 best = length_xy(math::sub(npc.origin_goldsrc, danger)) + 32.0f;
    bool found = false;
    for (int i = 0; i < 8; ++i) {
        const f32 angle = static_cast<f32>(i) * math::kPi / 4.0f;
        const Vec3 place{npc.origin_goldsrc.x + std::cos(angle) * 240.0f, npc.origin_goldsrc.y + std::sin(angle) * 240.0f, npc.origin_goldsrc.z};
        const f32 distance = length_xy(math::sub(place, danger));
        if (distance <= best || (f.collision != nullptr && !can_walk_straight(npc, npc.origin_goldsrc, place, f))) continue;
        best = distance;
        out = place;
        found = true;
    }
    return found;
}

} // namespace gsr::world

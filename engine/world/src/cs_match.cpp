#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace gsr::world {

using namespace cs_detail;

// ============================================================================
// 5. Offline CS Bots & Automatic BSP NavGraph
// ============================================================================

void CsMatchSystem::build_nav_graph(const physics::BspCollisionWorld& col) {
    nav_nodes_.clear();
    ai_nav_graph_.clear();
    last_nav_col_ = col.valid() ? &col : nullptr;
    {
        std::vector<Vec3> seeds;
        seeds.reserve(
            t_spawns_.size() + ct_spawns_.size() + bomb_sites_.size() +
            rescue_zones_.size() + buy_zones_.size() + hostages_.size() +
            extra_nav_seeds_.size() + dm_pickups_.size()
        );
        for (const auto& sp : t_spawns_) seeds.push_back(sp.origin_g);
        for (const auto& sp : ct_spawns_) seeds.push_back(sp.origin_g);
        for (const auto& bs : bomb_sites_) seeds.push_back(bs.center_g);
        for (const auto& hz : rescue_zones_) seeds.push_back(hz.center_g);
        for (const auto& bz : buy_zones_) seeds.push_back(bz.center_g);
        for (const auto& h : hostages_) seeds.push_back(h.origin_g);
        for (const auto& es : extra_nav_seeds_) seeds.push_back(es);
        for (const auto& pk : dm_pickups_) seeds.push_back(pk.origin_g);
        if ((!seeds.empty() || !nav_teleports_.empty() || !nav_platforms_.empty()) && col.valid()) {
            ai::NavGraphConfig cfg{};
            cfg.grid_step = 64.0f;
            const bool large_multi_floor =
                (seeds.size() > 24u) || !nav_teleports_.empty() || !nav_platforms_.empty() || !col.ladder_volumes().empty();
            cfg.max_nodes = large_multi_floor ? 12288 : 8192;
            cfg.max_link_dist = 140.0f;
            cfg.teleports = nav_teleports_;
            cfg.platforms = nav_platforms_;
            ai_nav_graph_.build_from_bsp(col, seeds, cfg);
        }
    }
    nav_build_attempted_ = true;

    if (!col.valid()) {
        return;
    }

    const auto try_settle_node = [&](Vec3 probe, Vec3& out_settled) -> bool {
        physics::TraceResult floor_tr = col.trace_hull(
            {probe.x, probe.y, probe.z + 16.0f},
            {probe.x, probe.y, probe.z - 96.0f},
            1u
        );
        if (floor_tr.all_solid || floor_tr.start_solid) {
            floor_tr = col.trace_hull(
                probe,
                {probe.x, probe.y, probe.z - 96.0f},
                1u
            );
        }
        if (floor_tr.all_solid || floor_tr.start_solid || floor_tr.fraction >= 1.0f) {
            return false;
        }
        if (floor_tr.plane_normal.z < 0.65f) {
            return false;
        }
        const Vec3 settled{floor_tr.end_pos.x, floor_tr.end_pos.y, floor_tr.end_pos.z + 1.0f};
        const physics::TraceResult clear_tr = col.trace_hull(settled, settled, 1u);
        if (clear_tr.all_solid || clear_tr.start_solid) {
            return false;
        }
        out_settled = settled;
        return true;
    };

    const auto can_traverse_edge = [&](Vec3 a, Vec3 b) -> bool {
        if (std::abs(a.z - b.z) > kNavMaxZDiff) {
            return false;
        }
        const Vec3 lo = (a.z <= b.z) ? a : b;
        const Vec3 hi = (a.z <= b.z) ? b : a;

        const physics::TraceResult direct = col.trace_hull(lo, hi, 1u);
        if (!direct.all_solid && !direct.start_solid && direct.fraction >= 0.98f) {
            return true;
        }

        const Vec3 lo_up{lo.x, lo.y, lo.z + kStepHeight};
        const Vec3 hi_up{hi.x, hi.y, hi.z + kStepHeight};
        const physics::TraceResult up_tr = col.trace_hull(lo, lo_up, 1u);
        if (up_tr.all_solid || up_tr.start_solid || up_tr.fraction < 0.85f) {
            return false;
        }
        const physics::TraceResult step_tr = col.trace_hull(up_tr.end_pos, hi_up, 1u);
        return !step_tr.all_solid && !step_tr.start_solid && step_tr.fraction >= 0.98f;
    };

    std::unordered_set<u64> visited;
    visited.reserve(kNavMaxNodes * 2u);
    std::queue<std::size_t> bfs_queue;

    const auto add_seed = [&](Vec3 p) -> bool {
        if (nav_nodes_.size() >= kNavMaxNodes) {
            return false;
        }
        Vec3 settled{};
        if (!try_settle_node(p, settled)) {
            return false;
        }
        const i32 gx = static_cast<i32>(std::lround(settled.x / kNavGridStep));
        const i32 gy = static_cast<i32>(std::lround(settled.y / kNavGridStep));
        const i32 gz = static_cast<i32>(std::lround(settled.z / 72.0f));
        const u64 key = pack_nav_grid_key(gx, gy, gz);
        if (!visited.insert(key).second) {
            return false;
        }
        NavNode node{};
        node.pos_g = settled;
        const std::size_t idx = nav_nodes_.size();
        nav_nodes_.push_back(std::move(node));
        bfs_queue.push(idx);
        return true;
    };

    for (const auto& sp : ct_spawns_) {
        (void)add_seed(sp.origin_g);
    }
    for (const auto& sp : t_spawns_) {
        (void)add_seed(sp.origin_g);
    }
    for (const auto& vol : bomb_sites_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& h : hostages_) {
        (void)add_seed(h.origin_g);
    }
    for (const auto& vol : rescue_zones_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& vol : buy_zones_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& es : extra_nav_seeds_) {
        if (!add_seed(es)) {
            (void)add_seed({es.x, es.y, es.z + 36.0f});
        }
    }
    if (nav_nodes_.empty()) {
        (void)add_seed({0.0f, 0.0f, 40.0f});
    }

    constexpr std::array<std::array<i32, 2>, 4> kDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};

    while (!bfs_queue.empty() && nav_nodes_.size() < kNavMaxNodes) {
        const std::size_t cur_idx = bfs_queue.front();
        bfs_queue.pop();
        const Vec3 cur = nav_nodes_[cur_idx].pos_g;
        const i32 cur_gx = static_cast<i32>(std::lround(cur.x / kNavGridStep));
        const i32 cur_gy = static_cast<i32>(std::lround(cur.y / kNavGridStep));
        const i32 cur_gz = static_cast<i32>(std::lround(cur.z / 72.0f));

        for (const auto& d : kDirs) {
            if (nav_nodes_.size() >= kNavMaxNodes) {
                break;
            }
            const i32 ngx = cur_gx + d[0];
            const i32 ngy = cur_gy + d[1];
            const u64 pre_key = pack_nav_grid_key(ngx, ngy, cur_gz);
            if (visited.find(pre_key) != visited.end()) {
                continue;
            }

            const Vec3 cand{
                static_cast<f32>(ngx) * kNavGridStep,
                static_cast<f32>(ngy) * kNavGridStep,
                cur.z
            };
            Vec3 settled{};
            if (!try_settle_node(cand, settled)) {
                visited.insert(pre_key);
                continue;
            }
            if (!can_traverse_edge(cur, settled)) {
                continue;
            }

            const i32 settled_gz = static_cast<i32>(std::lround(settled.z / 72.0f));
            const u64 settled_key = pack_nav_grid_key(ngx, ngy, settled_gz);
            if (!visited.insert(settled_key).second) {
                continue;
            }
            visited.insert(pre_key);

            NavNode node{};
            node.pos_g = settled;
            const std::size_t new_idx = nav_nodes_.size();
            nav_nodes_.push_back(std::move(node));
            bfs_queue.push(new_idx);
        }
    }

    // Connect nearby walkable nodes with clear horizontal + 18u-step traces
    const std::size_t count = nav_nodes_.size();
    const f32 connect_dist_sq = kNavConnectDist * kNavConnectDist;
    for (std::size_t i = 0; i < count; ++i) {
        const Vec3 pi = nav_nodes_[i].pos_g;
        for (std::size_t j = i + 1u; j < count; ++j) {
            const Vec3 pj = nav_nodes_[j].pos_g;
            if (std::abs(pi.z - pj.z) > kNavMaxZDiff) {
                continue;
            }
            const f32 d2 = vec_len_sq(math::sub(pi, pj));
            if (d2 > connect_dist_sq || d2 < 1.0f) {
                continue;
            }
            if (can_traverse_edge(pi, pj)) {
                nav_nodes_[i].neighbors.push_back(static_cast<u16>(j));
                nav_nodes_[j].neighbors.push_back(static_cast<u16>(i));
            }
        }
    }

    // Pre-reserve A* scratch buffers so subsequent find_nav_path() calls perform zero heap allocations
    nav_g_score_.reserve(count);
    nav_came_from_.reserve(count);
    nav_closed_.reserve(count);
    nav_open_.reserve(count * 2u);
    nav_chain_.reserve(count);
}

bool CsMatchSystem::find_nav_path_waypoints(
    Vec3 from_g,
    Vec3 to_g,
    u8 team_slot,
    f32 aggression,
    std::vector<CsNavWaypoint>& out_waypoints
) const {
    out_waypoints.clear();
    const physics::BspCollisionWorld* smooth_world =
        (last_nav_col_ != nullptr && last_nav_col_->valid()) ? last_nav_col_ : nullptr;
    if (!ai_nav_graph_.empty()) {
        const i32 start_n = ai_nav_graph_.nearest_node(from_g, smooth_world, 420.0f);
        const i32 goal_n = ai_nav_graph_.nearest_node(to_g, smooth_world, 420.0f);
        if (start_n >= 0 && goal_n >= 0) {
            std::vector<i32> node_ids;
            ai::NavPathQuery q{};
            q.start_node = start_n;
            q.goal_node = goal_n;
            q.team_slot = (team_slot < 2u) ? team_slot : 0u;
            q.aggression = aggression;
            q.is_hostage = false;
            q.smooth_path = true;
            q.world_for_smoothing = smooth_world;
            if (ai_nav_graph_.find_path(q, node_ids)) {
                out_waypoints.reserve(node_ids.size() + 1u);
                for (std::size_t k = 0; k < node_ids.size(); ++k) {
                    const i32 nid = node_ids[k];
                    const auto& nd = ai_nav_graph_.node(nid);
                    CsNavWaypoint wp{};
                    wp.pos_g = nd.origin_g;
                    if ((nd.flags & ai::NavNodeFlags::kCrouchOnly) != 0u) {
                        wp.edge_flags |= ai::NavEdgeFlags::kCrouch;
                    }
                    if (k > 0u) {
                        for (const auto& ed : ai_nav_graph_.edges_from(node_ids[k - 1u])) {
                            if (ed.to_node == nid) {
                                wp.edge_flags |= ed.flags;
                                wp.ladder_normal_g = ed.ladder_normal_g;
                                break;
                            }
                        }
                    }
                    out_waypoints.push_back(wp);
                }
                if (out_waypoints.empty() || vec_dist_xy(out_waypoints.back().pos_g, to_g) > 20.0f) {
                    out_waypoints.push_back(CsNavWaypoint{to_g, 0u, {}});
                }
                return true;
            }
        }
    }
    if (!ai_nav_graph_.empty()) {
        // Already checked ai_nav_graph_ above; if unreachable, fall back to legacy nav_nodes_ A*
    }
    if (nav_nodes_.empty()) {
        return false;
    }
    const auto nearest_node = [&](Vec3 p) -> std::size_t {
        std::size_t best_idx = 0u;
        f32 best_score = std::numeric_limits<f32>::max();
        for (std::size_t i = 0; i < nav_nodes_.size(); ++i) {
            const Vec3 d = math::sub(nav_nodes_[i].pos_g, p);
            const f32 score = d.x * d.x + d.y * d.y + 4.0f * d.z * d.z;
            if (score < best_score) {
                best_score = score;
                best_idx = i;
            }
        }
        return best_idx;
    };
    const std::size_t start_idx = nearest_node(from_g);
    const std::size_t goal_idx = nearest_node(to_g);
    if (start_idx == goal_idx) {
        out_waypoints.push_back(CsNavWaypoint{to_g, 0u, {}});
        return true;
    }
    const std::size_t n = nav_nodes_.size();
    constexpr u16 kInvalidParent = 0xFFFFu;
    nav_g_score_.assign(n, std::numeric_limits<f32>::max());
    nav_came_from_.assign(n, kInvalidParent);
    nav_closed_.assign(n, 0u);
    nav_open_.clear();

    const auto open_cmp = [](const NavOpenEntry& a, const NavOpenEntry& b) noexcept {
        return a.f > b.f;
    };
    const Vec3 goal_pos = nav_nodes_[goal_idx].pos_g;
    nav_g_score_[start_idx] = 0.0f;
    nav_open_.push_back(NavOpenEntry{vec_dist(nav_nodes_[start_idx].pos_g, goal_pos), static_cast<u16>(start_idx)});
    std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);

    bool reached = false;
    while (!nav_open_.empty()) {
        std::pop_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
        const NavOpenEntry cur = nav_open_.back();
        nav_open_.pop_back();
        const std::size_t u = static_cast<std::size_t>(cur.idx);
        if (nav_closed_[u] != 0u) continue;
        if (u == goal_idx) {
            reached = true;
            break;
        }
        nav_closed_[u] = 1u;
        const Vec3 pu = nav_nodes_[u].pos_g;
        for (const u16 nb_u16 : nav_nodes_[u].neighbors) {
            const std::size_t v = static_cast<std::size_t>(nb_u16);
            if (v >= n || nav_closed_[v] != 0u) continue;
            const f32 tentative_g = nav_g_score_[u] + vec_dist(pu, nav_nodes_[v].pos_g);
            if (tentative_g < nav_g_score_[v]) {
                nav_came_from_[v] = static_cast<u16>(u);
                nav_g_score_[v] = tentative_g;
                nav_open_.push_back(NavOpenEntry{tentative_g + vec_dist(nav_nodes_[v].pos_g, goal_pos), nb_u16});
                std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
            }
        }
    }
    if (!reached) {
        return false;
    }
    nav_chain_.clear();
    std::size_t cur = goal_idx;
    while (cur != start_idx && nav_chain_.size() <= n) {
        nav_chain_.push_back(static_cast<u16>(cur));
        cur = nav_came_from_[cur];
        if (cur == kInvalidParent) return false;
    }
    out_waypoints.reserve(nav_chain_.size() + 1u);
    for (auto it = nav_chain_.rbegin(); it != nav_chain_.rend(); ++it) {
        out_waypoints.push_back(CsNavWaypoint{nav_nodes_[*it].pos_g, 0u, {}});
    }
    out_waypoints.push_back(CsNavWaypoint{to_g, 0u, {}});
    return true;
}

bool CsMatchSystem::find_nav_path(Vec3 from_g, Vec3 to_g, std::vector<Vec3>& out_path) const {
    out_path.clear();
    if (!ai_nav_graph_.empty()) {
        std::vector<CsNavWaypoint> wps;
        if (find_nav_path_waypoints(from_g, to_g, 0u, 0.5f, wps)) {
            out_path.reserve(wps.size());
            for (const auto& wp : wps) {
                out_path.push_back(wp.pos_g);
            }
            return true;
        }
    }
    if (nav_nodes_.empty()) {
        return false;
    }

    const auto nearest_node = [&](Vec3 p) -> std::size_t {
        std::size_t best_idx = 0u;
        f32 best_score = std::numeric_limits<f32>::max();
        for (std::size_t i = 0; i < nav_nodes_.size(); ++i) {
            const Vec3 d = math::sub(nav_nodes_[i].pos_g, p);
            const f32 score = d.x * d.x + d.y * d.y + 4.0f * d.z * d.z;
            if (score < best_score) {
                best_score = score;
                best_idx = i;
            }
        }
        return best_idx;
    };

    const std::size_t start_idx = nearest_node(from_g);
    const std::size_t goal_idx = nearest_node(to_g);
    if (start_idx == goal_idx) {
        out_path.push_back(to_g);
        return true;
    }

    const std::size_t n = nav_nodes_.size();
    constexpr u16 kInvalidParent = 0xFFFFu;
    nav_g_score_.assign(n, std::numeric_limits<f32>::max());
    nav_came_from_.assign(n, kInvalidParent);
    nav_closed_.assign(n, 0u);
    nav_open_.clear();

    const auto open_cmp = [](const NavOpenEntry& a, const NavOpenEntry& b) noexcept {
        return a.f > b.f;
    };

    const Vec3 goal_pos = nav_nodes_[goal_idx].pos_g;
    nav_g_score_[start_idx] = 0.0f;
    nav_open_.push_back(NavOpenEntry{vec_dist(nav_nodes_[start_idx].pos_g, goal_pos), static_cast<u16>(start_idx)});
    std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);

    bool reached = false;
    while (!nav_open_.empty()) {
        std::pop_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
        const NavOpenEntry cur = nav_open_.back();
        nav_open_.pop_back();
        const std::size_t u = static_cast<std::size_t>(cur.idx);
        if (nav_closed_[u] != 0u) {
            continue;
        }
        if (u == goal_idx) {
            reached = true;
            break;
        }
        nav_closed_[u] = 1u;

        const Vec3 pu = nav_nodes_[u].pos_g;
        for (const u16 nb_u16 : nav_nodes_[u].neighbors) {
            const std::size_t v = static_cast<std::size_t>(nb_u16);
            if (v >= n || nav_closed_[v] != 0u) {
                continue;
            }
            const f32 tentative_g = nav_g_score_[u] + vec_dist(pu, nav_nodes_[v].pos_g);
            if (tentative_g < nav_g_score_[v]) {
                nav_came_from_[v] = static_cast<u16>(u);
                nav_g_score_[v] = tentative_g;
                const f32 f = tentative_g + vec_dist(nav_nodes_[v].pos_g, goal_pos);
                nav_open_.push_back(NavOpenEntry{f, nb_u16});
                std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
            }
        }
    }

    if (!reached) {
        return false;
    }

    nav_chain_.clear();
    std::size_t cur = goal_idx;
    while (cur != start_idx && nav_chain_.size() <= n) {
        nav_chain_.push_back(static_cast<u16>(cur));
        const u16 p = nav_came_from_[cur];
        if (p == kInvalidParent) {
            return false;
        }
        cur = static_cast<std::size_t>(p);
    }
    nav_chain_.push_back(static_cast<u16>(start_idx));
    std::reverse(nav_chain_.begin(), nav_chain_.end());

    std::size_t first_idx = 0u;
    if (nav_chain_.size() > 1u && vec_dist_xy(from_g, nav_nodes_[nav_chain_[0]].pos_g) <= kNavWaypointReach) {
        first_idx = 1u;
    }
    out_path.reserve(nav_chain_.size() - first_idx + 1u);
    for (std::size_t i = first_idx; i < nav_chain_.size(); ++i) {
        out_path.push_back(nav_nodes_[nav_chain_[i]].pos_g);
    }
    if (out_path.empty() || vec_dist_xy(out_path.back(), to_g) > 24.0f) {
        out_path.push_back(to_g);
    }
    return true;
}

void CsMatchSystem::execute_bot_repath(CsBot& bot) {
    bot.repath_pending = false;
    bot.force_repath_pending = false;
    bot.nav_path.clear();
    bot.nav_waypoints.clear();
    bot.nav_path_idx = 0u;
    const u8 t_slot = (bot.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
    if (!ai_nav_graph_.empty()) {
        if (find_nav_path_waypoints(bot.pos_g, bot.goal_g, t_slot, bot.ai_agent.personality().aggression, bot.nav_waypoints)) {
            bot.nav_path.reserve(bot.nav_waypoints.size());
            for (const auto& wp : bot.nav_waypoints) {
                bot.nav_path.push_back(wp.pos_g);
            }
        }
    } else if (find_nav_path(bot.pos_g, bot.goal_g, bot.nav_path)) {
        bot.nav_waypoints.reserve(bot.nav_path.size());
        for (const Vec3& p : bot.nav_path) {
            bot.nav_waypoints.push_back(CsNavWaypoint{p, 0u, {}});
        }
    }
    bot.path_recalc_timer = kBotPathRecalcIntervalS;
}

void CsMatchSystem::assign_bot_goal(CsBot& bot, Vec3 goal_g, bool force_repath) {
    const bool goal_shifted = vec_dist_xy(bot.goal_g, goal_g) > 44.0f;
    bot.goal_g = goal_g;
    if (goal_shifted) {
        bot.stuck_skipped_wp = false;
    }
    if ((!ai_nav_graph_.empty() || !nav_nodes_.empty()) && vec_dist_xy(bot.pos_g, goal_g) > kNavGoalThreshold) {
        if (force_repath || goal_shifted || bot.nav_waypoints.empty() || bot.path_recalc_timer <= 0.0f) {
            if (goal_shifted && !bot.nav_waypoints.empty()) {
                // Never leave stale waypoints pointing toward an abandoned goal!
                bot.nav_path.clear();
                bot.nav_waypoints.clear();
                bot.nav_path_idx = 0u;
            }
            static constexpr u32 kMaxPathSolvesPerTick = 4u;
            if (in_step_bots_ && path_solves_this_tick_ >= kMaxPathSolvesPerTick) {
                bot.repath_pending = true;
                bot.force_repath_pending = bot.force_repath_pending || force_repath || goal_shifted;
            } else {
                if (in_step_bots_) ++path_solves_this_tick_;
                execute_bot_repath(bot);
            }
        }
    } else {
        bot.nav_path.clear();
        bot.nav_waypoints.clear();
        bot.nav_path_idx = 0u;
        bot.repath_pending = false;
        bot.force_repath_pending = false;
    }
}

void CsMatchSystem::emit_ai_sound(const physics::BspCollisionWorld* col, const ai::SoundEvent& evt) {
    if (evt.base_radius <= 0.0f || bots_.empty()) {
        return;
    }
    ai::SoundEvent stamped = evt;
    if (stamped.timestamp_s <= 0.0f) {
        stamped.timestamp_s = ai_sim_time_s_;
    }
    static constexpr std::span<const ai::SmokeVolume> kNoSmokes{};
    const physics::BspCollisionWorld empty_col;
    const physics::BspCollisionWorld& use_col =
        (col != nullptr) ? *col : ((last_nav_col_ != nullptr) ? *last_nav_col_ : empty_col);
    BspAiWorldView wv(use_col, ai_sim_time_s_, kNoSmokes);
    const i32 active_bounty_id = is_bounty_coalition_active() ? ai_squads_[0].bounty().target_entity_id : -1;

    for (auto& bot : bots_) {
        if (!bot.alive || bot.blind_timer > 0.0f || bot.id == stamped.source_entity_id) {
            continue;
        }
        if (!deathmatch_ffa_ && stamped.source_team != kCsTeamNone && bot.team == stamped.source_team) {
            continue;
        }
        // Coalition hunters ignore fellow hunters' footsteps/gunfire so they stay focused on the bounty target (#42)
        if (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id &&
            stamped.source_entity_id >= 0 && stamped.source_entity_id != active_bounty_id) {
            continue;
        }
        const auto* prev_snd = bot.ai_agent.perception().strongest_recent_sound(ai_sim_time_s_, 3.0f);
        const f32 prev_ts = prev_snd ? prev_snd->timestamp_s : -999.0f;
        bot.ai_agent.perception().process_sound(
            wv, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
            bot.pos_g, stamped, bot.ai_agent.rng_state()
        );
        const auto* new_snd = bot.ai_agent.perception().strongest_recent_sound(ai_sim_time_s_, 3.0f);
        if (new_snd != nullptr && new_snd->timestamp_s >= stamped.timestamp_s - 0.001f && new_snd->timestamp_s >= prev_ts) {
            bot.los_check_timer = 0.0f;
            if (!bot.has_active_target) {
                bot.investigate_pos_g = new_snd->estimated_pos_g;
                bot.investigate_timer = 4.0f;
                const bool urgent_sound =
                    (stamped.source_entity_id == active_bounty_id && active_bounty_id >= 0) ||
                    (stamped.kind != ai::SoundKind::FootstepRun && vec_dist(bot.pos_g, new_snd->estimated_pos_g) <= 520.0f);
                if ((bot.coalition_goal_lock_timer <= 0.0f && bot.goal_commit_timer <= 0.0f) || urgent_sound) {
                    assign_bot_goal(bot, new_snd->estimated_pos_g);
                    bot.goal_commit_timer = 1.6f;
                }
            }
        }
    }
}

void CsMatchSystem::alert_sound(Vec3 pos_g, u8 source_team, f32 hear_radius) {
    if (hear_radius <= 0.0f) {
        return;
    }
    emit_ai_sound(last_nav_col_, ai::SoundEvent{
        pos_g, -1, source_team, ai::SoundKind::GunshotRifle, hear_radius, ai_sim_time_s_
    });
    for (auto& bot : bots_) {
        if (!bot.alive || bot.blind_timer > 0.0f || bot.has_active_target) {
            continue;
        }
        if (!deathmatch_ffa_ && source_team != kCsTeamNone && bot.team == source_team) {
            continue;
        }
        const bool wall_ok = (last_nav_col_ == nullptr || !last_nav_col_->valid());
        if (wall_ok && vec_dist(bot.pos_g, pos_g) <= hear_radius) {
            bot.investigate_pos_g = pos_g;
            bot.investigate_timer = 4.5f;
            bot.los_check_timer = 0.0f;
            assign_bot_goal(bot, pos_g);
        }
    }
}

void CsMatchSystem::try_play_radio(u8 team, std::string_view wav, Vec3 pos_g, CsMatchEvents& out_events) {
    if (deathmatch_ffa_) {
        return;
    }
    const std::size_t idx = (team < radio_cooldown_s_.size()) ? static_cast<std::size_t>(team) : 0u;
    if (radio_cooldown_s_[idx] > 0.0f) {
        return;
    }
    radio_cooldown_s_[idx] = kRadioCooldownS;
    push_sound(out_events, wav, pos_g, 0.85f, true);
}

CsMatchSystem::BotWeaponStats CsMatchSystem::weapon_stats_for(std::string_view classname) noexcept {
    // Half-Life 1 Deathmatch weapons (used when deathmatch_ffa_ is active)
    if (classname == "weapon_crowbar") {
        return {"weapon_crowbar", "Crowbar", "models/w_crowbar.mdl", "weapons/cbar_miss1.wav",
                0, 0, 0, 25.0f, 0.80f, 0.45f, 0.0f, 68.0f, false, true};
    }
    if (classname == "weapon_9mmhandgun") {
        return {"weapon_9mmhandgun", "9mm Handgun", "models/w_9mmhandgun.mdl", "weapons/pl_gun3.wav",
                0, 17, 68, 12.0f, 0.50f, 0.22f, 2.0f, 1600.0f, false, false};
    }
    if (classname == "weapon_9mmar") {
        return {"weapon_9mmar", "MP5", "models/w_9mmar.mdl", "weapons/hks1.wav",
                0, 50, 150, 14.0f, 0.58f, 0.10f, 2.2f, 2100.0f, true, false};
    }
    if (classname == "weapon_shotgun") {
        return {"weapon_shotgun", "Shotgun", "models/w_shotgun.mdl", "weapons/sbarrel1.wav",
                0, 8, 32, 38.0f, 0.65f, 0.78f, 2.6f, 1200.0f, false, false};
    }
    if (classname == "weapon_357") {
        return {"weapon_357", ".357 Magnum", "models/w_357.mdl", "weapons/357_shot1.wav",
                0, 6, 36, 40.0f, 0.85f, 0.75f, 2.5f, 2400.0f, false, false};
    }
    if (classname == "weapon_crossbow") {
        return {"weapon_crossbow", "Crossbow", "models/w_crossbow.mdl", "weapons/xbow_fire1.wav",
                0, 5, 25, 50.0f, 0.90f, 1.10f, 2.8f, 2800.0f, false, false};
    }
    if (classname == "weapon_gauss") {
        return {"weapon_gauss", "Tau Cannon", "models/w_gauss.mdl", "weapons/gauss2.wav",
                0, 40, 100, 24.0f, 0.80f, 0.20f, 2.2f, 2600.0f, true, false};
    }
    if (classname == "weapon_egon") {
        return {"weapon_egon", "Gluon Gun", "models/w_egon.mdl", "weapons/egon_run3.wav",
                0, 40, 100, 16.0f, 0.82f, 0.12f, 2.2f, 2000.0f, true, false};
    }
    if (classname == "weapon_rpg") {
        return {"weapon_rpg", "RPG", "models/w_rpg.mdl", "weapons/rocketfire1.wav",
                0, 1, 5, 90.0f, 0.90f, 1.45f, 2.5f, 2600.0f, true, false};
    }
    if (classname == "weapon_knife") {
        return {"weapon_knife", "Knife", "models/w_knife.mdl", "weapons/knife_slash1.wav",
                0, 0, 0, 35.0f, 0.85f, 0.50f, 0.0f, 68.0f, false, true};
    }
    if (classname == "weapon_ak47") {
        return {"weapon_ak47", "AK-47", "models/w_ak47.mdl", "weapons/ak47-1.wav",
                2500, 30, 90, 34.0f, 0.775f, 0.105f, 2.5f, 2800.0f, true, false};
    }
    if (classname == "weapon_m4a1") {
        return {"weapon_m4a1", "M4A1", "models/w_m4a1.mdl", "weapons/m4a1_unsil-1.wav",
                3100, 30, 90, 31.0f, 0.70f, 0.095f, 2.6f, 2800.0f, true, false};
    }
    if (classname == "weapon_awp") {
        return {"weapon_awp", "AWP", "models/w_awp.mdl", "weapons/awp1.wav",
                4750, 10, 30, 105.0f, 0.975f, 1.45f, 3.6f, 3600.0f, true, false};
    }
    if (classname == "weapon_mp5navy") {
        return {"weapon_mp5navy", "MP5 Navy", "models/w_mp5.mdl", "weapons/mp5-1.wav",
                1500, 30, 120, 22.0f, 0.55f, 0.085f, 2.4f, 1800.0f, true, false};
    }
    if (classname == "weapon_famas") {
        return {"weapon_famas", "FAMAS", "models/w_famas.mdl", "weapons/famas-1.wav",
                2250, 25, 90, 28.0f, 0.70f, 0.095f, 2.8f, 2400.0f, true, false};
    }
    if (classname == "weapon_galil") {
        return {"weapon_galil", "Galil", "models/w_galil.mdl", "weapons/galil-1.wav",
                2000, 35, 90, 29.0f, 0.775f, 0.095f, 2.6f, 2400.0f, true, false};
    }
    if (classname == "weapon_deagle") {
        return {"weapon_deagle", "Desert Eagle", "models/w_deagle.mdl", "weapons/deagle-1.wav",
                650, 7, 35, 48.0f, 0.93f, 0.26f, 2.2f, 2000.0f, false, false};
    }
    if (classname == "weapon_usp") {
        return {"weapon_usp", "USP .45", "models/w_usp.mdl", "weapons/usp_unsil-1.wav",
                500, 12, 100, 26.0f, 0.52f, 0.16f, 2.3f, 1700.0f, false, false};
    }
    return {"weapon_glock18", "Glock 18", "models/w_glock18.mdl", "weapons/glock18-2.wav",
            400, 20, 120, 21.0f, 0.48f, 0.15f, 2.2f, 1600.0f, false, false};
}

void CsMatchSystem::set_bot_difficulty(int difficulty) noexcept {
    settings_.bot_difficulty = std::clamp(difficulty, 0, 3);
    const auto tier = static_cast<ai::BotDifficulty>(settings_.bot_difficulty);
    for (auto& b : bots_) {
        const i8 saved_morale = b.ai_agent.personality().morale;
        b.ai_agent.personality() = ai::generate_personality(tier, static_cast<u32>(b.id * 977 + 17));
        b.ai_agent.personality().morale = saved_morale;
        if (settings_.bot_aggression >= 0.0f) b.ai_agent.personality().aggression = settings_.bot_aggression;
        if (settings_.bot_teamwork >= 0.0f) b.ai_agent.personality().teamwork = settings_.bot_teamwork;
    }
}

void CsMatchSystem::set_bot_aggression(f32 value) noexcept {
    if (!std::isfinite(value) || value < 0.0f) {
        settings_.bot_aggression = -1.0f;
        return;
    }
    settings_.bot_aggression = std::clamp(value, 0.0f, 1.0f);
    for (auto& b : bots_) {
        b.ai_agent.personality().aggression = settings_.bot_aggression;
    }
}

void CsMatchSystem::set_bot_teamwork(f32 value) noexcept {
    if (!std::isfinite(value) || value < 0.0f) {
        settings_.bot_teamwork = -1.0f;
        return;
    }
    settings_.bot_teamwork = std::clamp(value, 0.0f, 1.0f);
    for (auto& b : bots_) {
        b.ai_agent.personality().teamwork = settings_.bot_teamwork;
    }
}

void CsMatchSystem::set_bot_confidence_override(i32 bot_id, f32 value) noexcept {
    const f32 clamped = (!std::isfinite(value) || value < 0.0f) ? -1.0f : std::clamp(value, 0.0f, 1.0f);
    for (auto& b : bots_) {
        if (bot_id < 0 || b.id == bot_id) {
            b.confidence_override = clamped;
            if (clamped >= 0.0f) {
                b.confidence.total = clamped;
                b.confidence.override_active = true;
            } else {
                b.confidence.override_active = false;
            }
        }
    }
}

const char* CsMatchSystem::dm_weapon_classname(WeaponId id) noexcept {
    switch (id) {
        case WeaponId::Crowbar:     return "weapon_crowbar";
        case WeaponId::Handgun9mm:  return "weapon_9mmhandgun";
        case WeaponId::Magnum357:   return "weapon_357";
        case WeaponId::Shotgun:     return "weapon_shotgun";
        case WeaponId::Mp5:         return "weapon_9mmar";
        case WeaponId::HandGrenade: return "weapon_handgrenade";
        case WeaponId::Crossbow:    return "weapon_crossbow";
        case WeaponId::Rpg:         return "weapon_rpg";
        case WeaponId::Gauss:       return "weapon_gauss";
        case WeaponId::Egon:        return "weapon_egon";
        case WeaponId::Satchel:     return "weapon_satchel";
        case WeaponId::Count:       break;
    }
    return "weapon_9mmhandgun";
}

WeaponId CsMatchSystem::dm_weapon_id_from_classname(std::string_view cls) noexcept {
    if (cls == "weapon_crowbar") return WeaponId::Crowbar;
    if (cls == "weapon_9mmhandgun") return WeaponId::Handgun9mm;
    if (cls == "weapon_357") return WeaponId::Magnum357;
    if (cls == "weapon_shotgun") return WeaponId::Shotgun;
    if (cls == "weapon_9mmar") return WeaponId::Mp5;
    if (cls == "weapon_handgrenade") return WeaponId::HandGrenade;
    if (cls == "weapon_crossbow") return WeaponId::Crossbow;
    if (cls == "weapon_rpg") return WeaponId::Rpg;
    if (cls == "weapon_gauss") return WeaponId::Gauss;
    if (cls == "weapon_egon") return WeaponId::Egon;
    if (cls == "weapon_satchel") return WeaponId::Satchel;
    return WeaponId::Handgun9mm;
}

f32 CsMatchSystem::dm_weapon_tier_score(WeaponId id) noexcept {
    switch (id) {
        case WeaponId::Crowbar:     return 0.12f;
        case WeaponId::Handgun9mm:  return 0.34f;
        case WeaponId::HandGrenade: return 0.42f;
        case WeaponId::Satchel:     return 0.45f;
        case WeaponId::Shotgun:     return 0.64f;
        case WeaponId::Mp5:         return 0.68f;
        case WeaponId::Magnum357:   return 0.78f;
        case WeaponId::Crossbow:    return 0.80f;
        case WeaponId::Rpg:         return 0.90f;
        case WeaponId::Egon:        return 0.94f;
        case WeaponId::Gauss:       return 0.96f;
        case WeaponId::Count:       break;
    }
    return 0.30f;
}

void CsMatchSystem::switch_bot_dm_weapon(CsBot& bot, WeaponId next_id) noexcept {
    const std::size_t idx = static_cast<std::size_t>(next_id);
    if (idx >= bot.dm_inventory.size() || !bot.dm_inventory[idx].owned) {
        return;
    }
    // Save current clip back into active slot before switching
    const std::size_t cur_idx = static_cast<std::size_t>(bot.active_dm_weapon);
    if (cur_idx < bot.dm_inventory.size() && bot.dm_inventory[cur_idx].owned) {
        bot.dm_inventory[cur_idx].clip = std::max(0, bot.clip);
    }

    bot.active_dm_weapon = next_id;
    const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(next_id));
    bot.weapon_classname = st.classname;
    bot.weapon_name = st.display_name;
    bot.weapon_worldmodel = st.worldmodel;
    bot.max_clip = static_cast<i32>(st.clip_size);
    bot.clip = bot.dm_inventory[idx].clip;
    bot.reload_timer = 0.0f;
    bot.shoot_pose_hold_s = 0.0f;
    bot.upper_anim_time_s = 0.0f;
    bot.burst_shots = 0;
    bot.burst_timer = 0.0f;
}

WeaponId CsMatchSystem::select_best_dm_weapon(const CsBot& bot, f32 target_dist) const noexcept {
    if (settings_.bot_knives_only) {
        return WeaponId::Crowbar;
    }
    if (settings_.bot_pistols_only) {
        const auto& p = bot.dm_inventory[static_cast<std::size_t>(WeaponId::Handgun9mm)];
        return (p.owned && (p.clip > 0 || p.reserve > 0)) ? WeaponId::Handgun9mm : WeaponId::Crowbar;
    }

    WeaponId best_id = WeaponId::Crowbar;
    f32 best_score = 0.05f;
    const f32 dist = std::clamp(std::isfinite(target_dist) ? target_dist : 450.0f, 32.0f, 2600.0f);

    for (std::size_t s = 0; s < bot.dm_inventory.size(); ++s) {
        const auto id = static_cast<WeaponId>(s);
        if (id == WeaponId::Satchel || id == WeaponId::HandGrenade) {
            continue;
        }
        const auto& slot = bot.dm_inventory[s];
        if (!slot.owned) {
            continue;
        }
        if (id != WeaponId::Crowbar && slot.clip <= 0 && slot.reserve <= 0) {
            continue;
        }
        f32 sc = dm_weapon_tier_score(id);
        // Range-appropriate tactical weighting
        if (id == WeaponId::Shotgun) {
            sc += (dist <= 340.0f) ? 0.24f : (dist > 820.0f ? -0.34f : 0.0f);
        } else if (id == WeaponId::Crossbow || id == WeaponId::Magnum357) {
            sc += (dist >= 560.0f) ? 0.14f : (dist < 180.0f ? -0.10f : 0.0f);
        } else if (id == WeaponId::Rpg) {
            // Never fire RPG point-blank at own feet
            if (dist < 220.0f) sc -= 0.75f;
            else if (dist >= 420.0f) sc += 0.06f;
        } else if (id == WeaponId::Mp5) {
            sc += (dist >= 160.0f && dist <= 900.0f) ? 0.08f : 0.0f;
        } else if (id == WeaponId::Crowbar) {
            sc = (dist <= 78.0f) ? 0.20f : 0.05f;
        }
        // Small hysteresis bonus for currently equipped weapon with rounds in clip
        if (id == bot.active_dm_weapon && slot.clip > 0) {
            sc += 0.05f;
        }
        if (sc > best_score) {
            best_score = sc;
            best_id = id;
        }
    }
    return best_id;
}

bool CsMatchSystem::bot_needs_dm_pickup(std::size_t bot_index, PickupKind kind, WeaponId weapon) const noexcept {
    if (!deathmatch_ffa_ || bot_index >= bots_.size()) {
        return false;
    }
    const CsBot& bot = bots_[bot_index];
    if (!bot.alive) {
        return false;
    }
    if (kind == PickupKind::Health) {
        return bot.health < 99.0f;
    }
    if (kind == PickupKind::Battery) {
        return bot.armor < 99.0f;
    }
    if (kind == PickupKind::Mp5GrenadeAmmo) {
        return !settings_.bot_knives_only && !settings_.bot_pistols_only &&
               bot.dm_inventory[static_cast<std::size_t>(WeaponId::Mp5)].owned &&
               bot.mp5_grenades < 10;
    }
    if (kind == PickupKind::Weapon) {
        if (settings_.bot_knives_only && weapon != WeaponId::Crowbar) return false;
        if (settings_.bot_pistols_only && weapon != WeaponId::Handgun9mm && weapon != WeaponId::Crowbar) return false;
        if (weapon == WeaponId::Satchel) {
            return !bot.has_satchel;
        }
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const auto& slot = bot.dm_inventory[idx];
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        if (!slot.owned) return true;
        return st.reserve_size > 0 && slot.reserve < st.reserve_size;
    }
    if (kind == PickupKind::Ammo) {
        if (settings_.bot_knives_only) return false;
        if (settings_.bot_pistols_only && weapon != WeaponId::Handgun9mm) return false;
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const auto& slot = bot.dm_inventory[idx];
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        // HL1 allows picking up ammo for owned or standard reserve pools
        return st.reserve_size > 0 && slot.reserve < st.reserve_size;
    }
    return false;
}

bool CsMatchSystem::apply_dm_pickup_to_bot(std::size_t bot_index, PickupKind kind, WeaponId weapon, int amount) {
    if (!deathmatch_ffa_ || bot_index >= bots_.size()) {
        return false;
    }
    CsBot& bot = bots_[bot_index];
    if (!bot.alive) {
        return false;
    }
    if (kind == PickupKind::Health) {
        if (bot.health >= 100.0f) return false;
        bot.health = std::min(100.0f, bot.health + static_cast<f32>(std::max(1, amount)));
        return true;
    }
    if (kind == PickupKind::Battery) {
        if (bot.armor >= 100.0f) return false;
        bot.armor = std::min(100.0f, bot.armor + static_cast<f32>(std::max(1, amount)));
        return true;
    }
    if (kind == PickupKind::Mp5GrenadeAmmo) {
        const i32 prev = bot.mp5_grenades;
        bot.mp5_grenades = std::min(10, bot.mp5_grenades + std::max(1, amount));
        return bot.mp5_grenades > prev;
    }
    if (kind == PickupKind::Weapon) {
        if (weapon == WeaponId::Satchel) {
            bot.has_satchel = true;
            bot.dm_inventory[static_cast<std::size_t>(WeaponId::Satchel)].owned = true;
            bot.dm_inventory[static_cast<std::size_t>(WeaponId::Satchel)].reserve =
                std::min(5, bot.dm_inventory[static_cast<std::size_t>(WeaponId::Satchel)].reserve + std::max(1, amount));
            return true;
        }
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        auto& slot = bot.dm_inventory[idx];
        const bool was_owned = slot.owned;
        const i32 grant = (amount > 0) ? amount : std::max(st.clip_size, 10);
        if (!was_owned) {
            slot.owned = true;
            slot.clip = std::min<i32>(st.clip_size, grant);
            const i32 leftover = std::max(0, grant - slot.clip);
            slot.reserve = std::min<i32>(st.reserve_size, slot.reserve + leftover + st.clip_size);
            // Auto-upgrade active weapon if newly picked up weapon is stronger
            if (dm_weapon_tier_score(weapon) > dm_weapon_tier_score(bot.active_dm_weapon) ||
                (bot.clip <= 0 && bot.dm_inventory[static_cast<std::size_t>(bot.active_dm_weapon)].reserve <= 0)) {
                switch_bot_dm_weapon(bot, weapon);
            }
            return true;
        }
        if (st.reserve_size > 0 && slot.reserve < st.reserve_size) {
            slot.reserve = std::min<i32>(st.reserve_size, slot.reserve + grant);
            return true;
        }
        return false;
    }
    if (kind == PickupKind::Ammo) {
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        auto& slot = bot.dm_inventory[idx];
        if (st.reserve_size <= 0 || slot.reserve >= st.reserve_size) {
            return false;
        }
        slot.reserve = std::min<i32>(st.reserve_size, slot.reserve + std::max(1, amount));
        // Also replenish 9mm reserve for MP5 <-> Handgun9mm shared 9mm ammo pool in HL1!
        if (weapon == WeaponId::Handgun9mm && bot.dm_inventory[static_cast<std::size_t>(WeaponId::Mp5)].owned) {
            auto& mp5 = bot.dm_inventory[static_cast<std::size_t>(WeaponId::Mp5)];
            mp5.reserve = std::min(150, mp5.reserve + std::max(1, amount));
        }
        return true;
    }
    return false;
}

f32 CsMatchSystem::score_dm_pickup_for_bot(const CsBot& bot, const ai::PickupView& pk) const noexcept {
    if (!pk.available) {
        return 0.0f;
    }
    if (bot.failed_pickup_cooldown > 0.0f && pk.entity_id >= 0 && pk.entity_id == bot.last_failed_pickup_id) {
        return 0.0f;
    }
    f32 desirability = 0.0f;
    if (pk.health_value > 0.0f) {
        if (bot.health >= 92.0f) return 0.0f;
        desirability = ((100.0f - bot.health) / 100.0f) * 1.45f;
    } else if (pk.armor_value > 0.0f) {
        if (bot.armor >= 85.0f) return 0.0f;
        desirability = ((100.0f - bot.armor) / 100.0f) * 0.95f;
    } else if (pk.weapon_slot < static_cast<u8>(WeaponId::Count)) {
        const auto wid = static_cast<WeaponId>(pk.weapon_slot);
        if (settings_.bot_knives_only) return 0.0f;
        if (settings_.bot_pistols_only && wid != WeaponId::Handgun9mm) return 0.0f;
        const auto& slot = bot.dm_inventory[static_cast<std::size_t>(wid)];
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(wid));
        const f32 cur_best = dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f));
        if (!pk.is_ammo && wid != WeaponId::Satchel) {
            const f32 tier = dm_weapon_tier_score(wid);
            if (!slot.owned) {
                desirability = (tier > cur_best) ? (0.85f + (tier - cur_best) * 1.6f) : (0.35f * tier);
            } else if (st.reserve_size > 0 && slot.reserve < st.reserve_size / 2) {
                desirability = 0.55f * (1.0f - static_cast<f32>(slot.reserve) / static_cast<f32>(st.reserve_size));
            }
        } else if (!pk.is_ammo && wid == WeaponId::Satchel) {
            desirability = bot.has_satchel ? 0.0f : 0.48f;
        } else {
            // Ammo box
            if (slot.owned && st.reserve_size > 0 && slot.reserve < (st.reserve_size * 3) / 4) {
                const f32 deficit = 1.0f - static_cast<f32>(slot.reserve) / static_cast<f32>(st.reserve_size);
                desirability = (0.35f + 0.75f * deficit) * std::max(0.45f, dm_weapon_tier_score(wid));
            }
        }
    } else if (pk.weapon_value > 0.0f) {
        desirability = 0.75f;
    }

    if (desirability <= 0.02f) {
        return 0.0f;
    }
    const f32 dist = vec_dist(bot.pos_g, pk.origin_g);
    const f32 dist_factor = 1.0f / (1.0f + dist / 420.0f);
    // Avoid multiple bots piling on the exact same claimed pickup
    f32 contest_scale = 1.0f;
    for (const auto& ob : bots_) {
        if (ob.alive && ob.id != bot.id && ob.claimed_pickup_id == pk.entity_id) {
            contest_scale = 0.45f;
            break;
        }
    }
    const f32 hysteresis = (bot.claimed_pickup_id >= 0 && bot.claimed_pickup_id == pk.entity_id) ? 1.24f : 1.0f;
    return desirability * dist_factor * contest_scale * hysteresis;
}

i32 CsMatchSystem::select_best_dm_pickup_index(const CsBot& bot, f32 max_dist, f32& out_best_score) const noexcept {
    i32 best_idx = -1;
    f32 best_sc = 0.0f;
    for (std::size_t pi = 0; pi < dm_pickups_.size(); ++pi) {
        const auto& pk = dm_pickups_[pi];
        if (!pk.available) continue;
        if (vec_dist(bot.pos_g, pk.origin_g) > max_dist) continue;
        const f32 sc = score_dm_pickup_for_bot(bot, pk);
        if (sc > best_sc) {
            best_sc = sc;
            best_idx = static_cast<i32>(pi);
        }
    }
    out_best_score = best_sc;
    return best_idx;
}

void CsMatchSystem::set_deathmatch_mode(bool enabled) noexcept {
    const bool changed = (deathmatch_ffa_ != enabled);
    deathmatch_ffa_ = enabled;
    if (!deathmatch_ffa_) {
        ai_squads_[0].clear_bounty();
        ai_squads_[1].clear_bounty();
        if (changed) {
            int t_cnt = 0;
            int ct_cnt = 0;
            for (auto& b : bots_) {
                if (b.team != kCsTeamT && b.team != kCsTeamCT) {
                    b.team = (t_cnt <= ct_cnt) ? kCsTeamT : kCsTeamCT;
                }
                if (b.team == kCsTeamT) ++t_cnt;
                else ++ct_cnt;
            }
        }
    } else if (changed) {
        for (auto& b : bots_) {
            b.team = kCsTeamNone;
            b.money = 0;
            b.has_c4 = false;
            b.has_defuse_kit = false;
            b.model_variant = static_cast<u8>(std::max(0, b.id - 1) % 7);
        }
    }
}

void CsMatchSystem::set_custom_bot_names(std::string_view csv) {
    custom_bot_names_.clear();
    std::size_t pos = 0;
    while (pos < csv.size() && custom_bot_names_.size() < 32u) {
        const std::size_t comma = csv.find(',', pos);
        std::string_view item = (comma == std::string_view::npos) ? csv.substr(pos) : csv.substr(pos, comma - pos);
        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.front()))) item.remove_prefix(1);
        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.back()))) item.remove_suffix(1);
        if (!item.empty()) {
            std::string clean;
            clean.reserve(std::min<std::size_t>(item.size(), 24u));
            for (char ch : item) {
                if (clean.size() >= 24u) break;
                const auto uc = static_cast<unsigned char>(ch);
                if (uc >= 32u && uc < 127u && ch != '"' && ch != ';') {
                    clean.push_back(ch);
                }
            }
            if (!clean.empty()) {
                custom_bot_names_.push_back(std::move(clean));
            }
        }
        if (comma == std::string_view::npos) break;
        pos = comma + 1u;
    }
}

void CsMatchSystem::disarm_bot_satchels(i32 bot_id) noexcept {
    dm_satchel_traps_.erase(
        std::remove_if(
            dm_satchel_traps_.begin(),
            dm_satchel_traps_.end(),
            [bot_id](const ai::DmSatchelTrap& t) noexcept { return t.owner_bot_id == bot_id; }
        ),
        dm_satchel_traps_.end()
    );
}

std::string CsMatchSystem::resolve_bot_sound(std::string_view cs_sound) const {
    if (!deathmatch_ffa_) {
        return std::string(cs_sound);
    }
    // Remap CS-only weapon sounds to HL1 equivalents, while preserving authentic HL1 weapon sounds!
    if (cs_sound == "weapons/knife_slash1.wav") return "weapons/cbar_miss1.wav";
    if (cs_sound == "weapons/glock18-2.wav" || cs_sound == "weapons/usp_unsil-1.wav" ||
        cs_sound == "weapons/usp1.wav") return "weapons/pl_gun3.wav";
    if (cs_sound == "weapons/awp1.wav" || cs_sound == "weapons/deagle-1.wav") return "weapons/357_shot1.wav";
    if (cs_sound == "items/9mmclip1.wav") return "weapons/reload1.wav";
    if (cs_sound == "weapons/ak47-1.wav" || cs_sound == "weapons/m4a1_unsil-1.wav" ||
        cs_sound == "weapons/m4a1-1.wav" || cs_sound == "weapons/mp5-1.wav" ||
        cs_sound == "weapons/famas-1.wav" || cs_sound == "weapons/galil-1.wav") {
        return "weapons/hks1.wav";
    }
    if (cs_sound.rfind("player/die", 0) == 0 || cs_sound.rfind("player/death", 0) == 0) {
        static constexpr std::array<const char*, 4> kHl1Pain = {
            "player/pl_pain2.wav", "player/pl_pain4.wav", "player/pl_pain5.wav", "player/pl_pain6.wav"
        };
        return kHl1Pain[static_cast<std::size_t>(rng_state_) % kHl1Pain.size()];
    }
    return std::string(cs_sound);
}

Vec3 CsMatchSystem::pick_dm_spawn(Vec3 avoid_pos_g, f32& out_yaw) noexcept {
    const auto& pool = !t_spawns_.empty() ? t_spawns_ : ct_spawns_;
    if (pool.empty()) {
        out_yaw = 0.0f;
        const f32 ang = static_cast<f32>(dm_spawn_cursor_++) * 1.1f;
        return {std::cos(ang) * 160.0f, std::sin(ang) * 160.0f, 40.0f};
    }
    const std::size_t n = pool.size();
    std::size_t best_idx = (dm_spawn_cursor_++) % n;
    if (n > 1u) {
        // Prefer a rotating spawnpoint that isn't right on top of avoid_pos_g
        f32 best_dist = -1.0f;
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t idx = (best_idx + k) % n;
            const f32 d = vec_dist(pool[idx].origin_g, avoid_pos_g);
            if (d > 96.0f) {
                best_idx = idx;
                dm_spawn_cursor_ = (idx + 1u) % n;
                break;
            }
            if (d > best_dist) {
                best_dist = d;
                best_idx = idx;
            }
        }
    }
    out_yaw = pool[best_idx].yaw_rad;
    return pool[best_idx].origin_g;
}

Vec3 CsMatchSystem::pick_spawn_for_team(u8 team, std::size_t index, f32& out_yaw) const noexcept {
    const auto& primary = (deathmatch_ffa_ || team != kCsTeamCT) ? t_spawns_ : ct_spawns_;
    const auto& fallback = (deathmatch_ffa_ || team != kCsTeamCT) ? ct_spawns_ : t_spawns_;
    if (!primary.empty()) {
        const auto& sp = primary[index % primary.size()];
        out_yaw = sp.yaw_rad;
        return sp.origin_g;
    }
    if (!fallback.empty()) {
        const auto& sp = fallback[index % fallback.size()];
        out_yaw = sp.yaw_rad;
        return sp.origin_g;
    }
    out_yaw = 0.0f;
    const f32 angle = static_cast<f32>(index) * 0.8f;
    const f32 side = (team == kCsTeamCT) ? 160.0f : -160.0f;
    return {side + std::cos(angle) * 48.0f, std::sin(angle) * 48.0f, 40.0f};
}

void CsMatchSystem::equip_bot_for_round(CsBot& bot) {
    const auto apply_weapon = [&](const BotWeaponStats& st) {
        bot.weapon_classname = st.classname;
        bot.weapon_name = st.display_name;
        bot.weapon_worldmodel = st.worldmodel;
        bot.clip = static_cast<i32>(st.clip_size);
        bot.max_clip = static_cast<i32>(st.clip_size);
    };

    bot.saving_weapon = false;
    bot.fake_defuse_timer = 0.0f;
    bot.last_fake_defuse_s = -100.0f;
    bot.tactical_intent = BotTacticalIntent::None;
    if (deathmatch_ffa_) {
        bot.has_he = false;
        bot.has_flash = false;
        bot.has_smoke = false;
        bot.has_defuse_kit = false;
        // Authentic HL1 Deathmatch spawn (#50): Crowbar + 9mm Handgun ONLY — zero free Tau Cannon or Satchels!
        // Bots must physically scavenge power weapons, ammo, and satchels from real world pickups.
        bot.dm_inventory.fill(BotWeaponSlot{});
        bot.mp5_grenades = 0;
        bot.has_satchel = false;
        bot.active_satchels = 0;
        bot.satchel_cooldown = 0.0f;
        bot.claimed_pickup_id = -1;
        bot.stealth_walking = false;
        bot.ambush_timer = 0.0f;
        bot.dm_inventory[static_cast<std::size_t>(WeaponId::Crowbar)] = {true, 0, 0};
        if (settings_.bot_knives_only) {
            bot.active_dm_weapon = WeaponId::Crowbar;
            apply_weapon(weapon_stats_for("weapon_crowbar"));
            return;
        }
        bot.dm_inventory[static_cast<std::size_t>(WeaponId::Handgun9mm)] = {true, 17, 68};
        bot.active_dm_weapon = WeaponId::Handgun9mm;
        apply_weapon(weapon_stats_for("weapon_9mmhandgun"));
        return;
    }

    // v0.10.0 Phase 3: Team-aware CS 1.6 economy planner (FullBuy / Eco / ForceBuy)
    i32 team_money_sum = 0;
    i32 team_count = 0;
    i32 team_kits = 0;
    for (const auto& mate : bots_) {
        if (mate.team == bot.team) {
            team_money_sum += mate.money;
            ++team_count;
            if (mate.has_defuse_kit) ++team_kits;
        }
    }
    const i32 team_avg_money = (team_count > 0) ? (team_money_sum / team_count) : bot.money;
    const i32 loss_streak = (bot.team == kCsTeamT) ? t_loss_streak_ : ct_loss_streak_;
    u32 buy_rng = next_rand();
    const bool map_has_bomb_sites = has_bomb_sites();
    const ai::CsBuyPlan plan = ai::plan_cs_buy(
        bot.team,
        bot.money,
        team_avg_money,
        loss_streak,
        is_primary_classname(bot.weapon_classname),
        bot.armor >= 80.0f,
        bot.has_helmet,
        bot.has_defuse_kit || !map_has_bomb_sites,
        map_has_bomb_sites ? team_kits : 99,
        settings_.bot_knives_only,
        settings_.bot_pistols_only,
        bot.ai_agent.personality(),
        buy_rng,
        bot.has_he,
        bot.has_flash,
        bot.has_smoke
    );
    bot.money = std::max(0, bot.money - plan.total_cost);
    if (plan.buy_armor) bot.armor = 100.0f;
    if (plan.buy_helmet) bot.has_helmet = true;
    if (plan.buy_defuse_kit && has_bomb_sites()) bot.has_defuse_kit = true;
    if (plan.buy_he) bot.has_he = true;
    if (plan.buy_flash) bot.has_flash = true;
    if (plan.buy_smoke) bot.has_smoke = true;
    if (plan.weapon_classname != nullptr) {
        apply_weapon(weapon_stats_for(plan.weapon_classname));
    } else if (bot.weapon_classname.empty()) {
        apply_weapon(weapon_stats_for(bot.team == kCsTeamCT ? "weapon_usp" : "weapon_glock18"));
    } else {
        apply_weapon(weapon_stats_for(bot.weapon_classname));
    }
    if (settings_.bot_knives_only) {
        bot.has_he = false;
        bot.has_flash = false;
        bot.has_smoke = false;
    }
}

i32 CsMatchSystem::add_bot(u8 team, u8 player_team, bool spawn_alive) {
    if (static_cast<int>(bots_.size()) >= kMaxBots) {
        return -1;
    }

    u8 assigned_team = kCsTeamNone;
    if (!deathmatch_ffa_) {
        assigned_team = team;
        if (assigned_team != kCsTeamT && assigned_team != kCsTeamCT) {
            int t_count = (player_team == kCsTeamT) ? 1 : 0;
            int ct_count = (player_team == kCsTeamCT) ? 1 : 0;
            for (const auto& b : bots_) {
                if (b.team == kCsTeamT) ++t_count;
                else if (b.team == kCsTeamCT) ++ct_count;
            }
            assigned_team = (t_count <= ct_count) ? kCsTeamT : kCsTeamCT;
        }
    }

    CsBot bot{};
    bot.id = next_bot_id_++;
    bot.team = assigned_team;

    if (!custom_bot_names_.empty()) {
        const std::size_t cidx = static_cast<std::size_t>(bot.id - 1) % custom_bot_names_.size();
        bot.name = custom_bot_names_[cidx];
    } else if (deathmatch_ffa_) {
        const std::size_t name_idx = static_cast<std::size_t>(bot.id - 1) % kHlDmBotRosterNames.size();
        bot.name = std::string(kHlDmBotRosterNames[name_idx]);
    } else {
        const std::size_t name_idx = static_cast<std::size_t>(bot.id - 1) % kBotRosterNames.size();
        bot.name = std::string(kBotRosterNames[name_idx]);
    }
    bot.health = spawn_alive ? 100.0f : 0.0f;
    bot.armor = 0.0f;
    bot.alive = spawn_alive;
    bot.crouching = false;
    bot.anim_state = spawn_alive ? CsBotAnimState::Idle : CsBotAnimState::Dead;
    bot.death_timer = 0.0f;
    bot.money = deathmatch_ffa_ ? 0 : 800;

    std::size_t team_idx = 0;
    for (const auto& b : bots_) {
        if (b.team == assigned_team) {
            ++team_idx;
        }
    }
    bot.model_variant = deathmatch_ffa_
        ? static_cast<u8>(static_cast<std::size_t>(bot.id - 1) % 7u)
        : static_cast<u8>(team_idx % 4u);
    bot.pos_g = deathmatch_ffa_ ? pick_dm_spawn({}, bot.yaw_rad) : pick_spawn_for_team(assigned_team, team_idx, bot.yaw_rad);
    bot.ai_agent.init(
        bot.id,
        static_cast<ai::BotDifficulty>(std::clamp(settings_.bot_difficulty, 0, 3)),
        next_rand(),
        bot.yaw_rad * (180.0f / math::kPi)
    );
    if (settings_.bot_aggression >= 0.0f) bot.ai_agent.personality().aggression = settings_.bot_aggression;
    if (settings_.bot_teamwork >= 0.0f) bot.ai_agent.personality().teamwork = settings_.bot_teamwork;
    bot.last_pos_g = bot.pos_g;
    equip_bot_for_round(bot);
    assign_bot_goal(bot, pick_bot_goal(bot));
    bot.strafe_dir = ((bot.id & 1) == 0) ? 1.0f : -1.0f;
    bot.steer_dir = ((bot.id & 1) == 0) ? 1.0f : -1.0f;
    bot.detour_timer = 0.0f;
    bot.strafe_timer = rand_range(0.4f, 1.1f);
    bot.burst_timer = 0.0f;
    bot.burst_shots = 0;
    bot.alt_fire_cooldown = 1.2f;
    bot.grenade_cooldown = 8.0f;
    bot.investigate_timer = 0.0f;
    bot.has_active_target = false;
    bot.los_check_timer = static_cast<f32>(bot.id % 5) * 0.016f;
    bot.path_recalc_timer = static_cast<f32>(bot.id % 6) * 0.075f;
    bot.cached_enemy_visible = false;
    bot.cached_enemy_is_player = false;
    bot.cached_enemy_bot_id = -1;
    bot.cached_enemy_pos_g = {};

    bots_.push_back(std::move(bot));
    settings_.bot_quota = static_cast<int>(bots_.size());
    return bots_.back().id;
}

void CsMatchSystem::set_bot_quota(int n, u8 local_team) {
    const int target = std::clamp(n, 0, kMaxBots);
    settings_.bot_quota = target;

    while (static_cast<int>(bots_.size()) > target) {
        disarm_bot_satchels(bots_.back().id);
        if (bots_.back().has_c4 && !bomb_.c4_planted) {
            drop_bot_gear(bots_.back());
        }
        bots_.pop_back();
    }

    while (static_cast<int>(bots_.size()) < target) {
        if (deathmatch_ffa_) {
            (void)add_bot(kCsTeamNone, kCsTeamNone, true);
        } else {
            int t_total = (local_team == kCsTeamT) ? 1 : 0;
            int ct_total = (local_team == kCsTeamCT) ? 1 : 0;
            for (const auto& b : bots_) {
                if (b.team == kCsTeamT) ++t_total;
                else if (b.team == kCsTeamCT) ++ct_total;
            }
            const u8 pick_team = (t_total <= ct_total) ? kCsTeamT : kCsTeamCT;
            (void)add_bot(pick_team, local_team, true);
        }
    }
    settings_.bot_quota = static_cast<int>(bots_.size());
}

int CsMatchSystem::kick_bots(std::string_view filter) {
    const std::string low = to_lower_ascii(filter);
    int kicked = 0;

    if (low.empty() || low == "all") {
        for (auto& b : bots_) {
            if (b.has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(b);
            }
        }
        kicked = static_cast<int>(bots_.size());
        bots_.clear();
        dm_satchel_traps_.clear();
        settings_.bot_quota = 0;
        ai_squads_[0].reset();
        ai_squads_[1].reset();
        return kicked;
    }

    for (auto it = bots_.begin(); it != bots_.end();) {
        bool match = false;
        if (low == "t" || low == "terrorist" || low == "terrorists") {
            match = (it->team == kCsTeamT);
        } else if (low == "ct" || low == "counter-terrorist" || low == "counter-terrorists") {
            match = (it->team == kCsTeamCT);
        } else {
            const std::string bname = to_lower_ascii(it->name);
            match = (bname.find(low) != std::string::npos);
        }

        if (match) {
            disarm_bot_satchels(it->id);
            if (it->has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(*it);
            }
            it = bots_.erase(it);
            ++kicked;
        } else {
            ++it;
        }
    }

    settings_.bot_quota = static_cast<int>(bots_.size());
    return kicked;
}

int CsMatchSystem::kill_all_bots() {
    int killed = 0;
    for (auto& b : bots_) {
        if (b.alive) {
            b.alive = false;
            b.health = 0.0f;
            b.crouching = false;
            b.anim_state = CsBotAnimState::Dead;
            b.death_timer = 0.0f;
            b.has_active_target = false;
            b.cached_enemy_visible = false;
            b.cached_enemy_is_player = false;
            b.cached_enemy_bot_id = -1;
            b.investigate_timer = 0.0f;
            b.nav_path.clear();
            b.nav_waypoints.clear();
            b.nav_path_idx = 0u;
            b.active_satchels = 0;
            disarm_bot_satchels(b.id);
            if (b.has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(b);
            }
            b.has_c4 = false;
            ++killed;
        }
    }
    return killed;
}

void CsMatchSystem::reset_bots_for_new_round(
    bool reset_scores,
    int start_money,
    u8 winning_team,
    int t_loss_streak,
    int ct_loss_streak
) {
    t_loss_streak_ = std::max(0, t_loss_streak);
    ct_loss_streak_ = std::max(0, ct_loss_streak);
    dropped_weapons_.clear();
    grenades_.clear();
    dm_satchel_traps_.clear();
    ai_squads_[0].reset();
    ai_squads_[1].reset();
    prev_bounty_active_ = false;
    prev_bounty_target_id_ = -1;
    radio_cooldown_s_ = {{0.0f, 0.0f, 0.0f}};

    // Reset hostages back to their home positions
    for (auto& h : hostages_) {
        h.origin_g = h.home_origin_g;
        h.health = h.is_chicken ? 15.0f : 100.0f;
        h.alive = true;
        h.rescued = false;
        h.following_player = false;
        h.following_bot_id = -1;
        h.anim_phase = 0.0f;
        h.vel_z = 0.0f;
    }

    const bool keep_player_c4 = bomb_.player_has_c4;
    reset_bomb_state(keep_player_c4);

    // Reserve spawn slot 0 on each team for the local player so teammates never spawn inside you
    std::size_t t_idx = (t_spawns_.size() > 1u) ? 1u : 0u;
    std::size_t ct_idx = (ct_spawns_.size() > 1u) ? 1u : 0u;
    std::vector<std::size_t> t_bot_indices;

    for (std::size_t i = 0; i < bots_.size(); ++i) {
        auto& b = bots_[i];
        if (reset_scores) {
            b.kills = 0;
            b.deaths = 0;
            b.money = std::clamp(start_money, 0, 16000);
            b.weapon_classname = (b.team == kCsTeamCT) ? "weapon_usp" : "weapon_glock18";
            b.armor = 0.0f;
            b.has_helmet = false;
            b.has_defuse_kit = false;
            b.has_he = false;
            b.has_flash = false;
            b.has_smoke = false;
        } else {
            if (!b.alive) {
                // Dead bots lose primary and gear
                b.weapon_classname = (b.team == kCsTeamCT) ? "weapon_usp" : "weapon_glock18";
                b.armor = 0.0f;
                b.has_helmet = false;
                b.has_defuse_kit = false;
                b.has_he = false;
                b.has_flash = false;
                b.has_smoke = false;
            }
            int round_bonus = b.alive ? 2400 : 1400;
            if (winning_team == kCsTeamT || winning_team == kCsTeamCT) {
                if (b.team == winning_team) {
                    round_bonus = 3250;
                } else {
                    const int streak = std::clamp(
                        (b.team == kCsTeamT) ? t_loss_streak : ct_loss_streak, 0, 4
                    );
                    round_bonus = 1400 + 500 * streak;
                }
            }
            b.money = std::min(16000, b.money + round_bonus);
        }

        b.alive = true;
        b.health = 100.0f;
        b.crouching = false;
        b.anim_state = CsBotAnimState::Idle;
        b.upper_anim_time_s = 0.0f;
        b.shoot_pose_hold_s = 0.0f;
        b.aim_pitch_rad = 0.0f;
        b.walking_gait = false;
        b.death_timer = 0.0f;
        b.has_c4 = false;
        b.vel_g = {};
        b.fire_cooldown = 0.0f;
        b.reload_timer = 0.0f;
        b.reaction_timer = 0.0f;
        b.burst_timer = 0.0f;
        b.burst_shots = 0;
        b.grenade_cooldown = 8.0f;
        b.investigate_pos_g = {};
        b.investigate_timer = 0.0f;
        b.nav_path.clear();
        b.nav_waypoints.clear();
        b.nav_path_idx = 0u;
        b.repath_pending = false;
        b.force_repath_pending = false;
        b.coalition_goal_lock_timer = 0.0f;
        b.active_satchels = 0;
        b.last_damage_taken_s = -100.0f;
        b.last_attacker_entity_id = -1;
        b.stuck_timer = 0.0f;
        b.stuck_skipped_wp = false;
        b.ambush_timer = 0.0f;
        b.ambush_cooldown = 0.0f;
        b.last_ambush_sound_ts = -100.0f;
        b.goal_commit_timer = 0.0f;
        b.last_failed_pickup_id = -1;
        b.failed_pickup_cooldown = 0.0f;
        b.plant_timer = 0.0f;
        b.defuse_timer = 0.0f;
        b.blind_timer = 0.0f;
        b.detour_timer = 0.0f;
        b.has_active_target = false;
        b.roam_timer = rand_range(2.0f, 5.0f);

        if (deathmatch_ffa_) {
            b.pos_g = pick_dm_spawn(b.pos_g, b.yaw_rad);
        } else {
            const std::size_t sp_idx = (b.team == kCsTeamCT) ? ct_idx++ : t_idx++;
            b.pos_g = pick_spawn_for_team(b.team, sp_idx, b.yaw_rad);
        }
        b.last_pos_g = b.pos_g;
        {
            const i8 saved_morale = b.ai_agent.personality().morale;
            b.ai_agent.reset(b.yaw_rad * (180.0f / math::kPi));
            if (!reset_scores) {
                b.ai_agent.personality().morale = saved_morale;
            }
            if (settings_.bot_aggression >= 0.0f) b.ai_agent.personality().aggression = settings_.bot_aggression;
            if (settings_.bot_teamwork >= 0.0f) b.ai_agent.personality().teamwork = settings_.bot_teamwork;
        }
        equip_bot_for_round(b);

        if (b.team == kCsTeamT) {
            t_bot_indices.push_back(i);
        }
    }

    // Give C4 to one Terrorist bot if map has bomb sites and player does not carry C4
    if (has_bomb_sites() && !bomb_.player_has_c4 && !t_bot_indices.empty()) {
        const std::size_t carrier = t_bot_indices[next_rand() % t_bot_indices.size()];
        bots_[carrier].has_c4 = true;
    }

    for (auto& b : bots_) {
        b.cached_enemy_visible = false;
        b.cached_enemy_is_player = false;
        b.cached_enemy_bot_id = -1;
        b.cached_enemy_pos_g = {};
        assign_bot_goal(b, pick_bot_goal(b), true);
        b.los_check_timer = static_cast<f32>(b.id % 5) * 0.016f;
        b.path_recalc_timer = static_cast<f32>(b.id % 6) * 0.075f;
    }
}

Vec3 CsMatchSystem::pick_bot_goal(const CsBot& bot) {
    // HL1 DM Bounty Coalition cooperative search (#30) + Coalition Pinching & Quick Scavenge (v0.10.3)
    if (deathmatch_ffa_ && bounty_coalition_enabled_ && ai_squads_[0].bounty().active &&
        ai_squads_[0].bounty().target_entity_id != bot.id) {
        // If pistol-only / dry, grab an immediately nearby weapon or ammo pickup on the way to the hunt!
        if (!dm_pickups_.empty() && dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f)) <= 0.36f) {
            f32 quick_sc = 0.0f;
            const i32 quick_idx = select_best_dm_pickup_index(bot, 450.0f, quick_sc);
            if (quick_idx >= 0 && quick_sc >= 0.42f) {
                return dm_pickups_[static_cast<std::size_t>(quick_idx)].origin_g;
            }
        }
        const i32 bid = ai_squads_[0].bounty().target_entity_id;
        std::array<ai::SquadThreatRecord, ai::SquadBlackboard::kMaxThreats> threats{};
        const std::size_t n_threats = ai_squads_[0].collect_deliverable_threats(ai_sim_time_s_, threats);
        for (std::size_t ti = 0; ti < n_threats; ++ti) {
            if (threats[ti].target_entity_id == bid &&
                (ai_sim_time_s_ - threats[ti].report_time_s) <= 6.0f &&
                !ai_squads_[0].is_sector_recently_cleared(threats[ti].pos_g, ai_sim_time_s_, 180.0f, 4.0f)) {
                // Coalition Pinching: confident hunters push LKP directly; lower-confidence hunters flank from an offset angle!
                if (bot.confidence.total < 0.55f && !ai_nav_graph_.empty()) {
                    const Vec3 lkp = threats[ti].pos_g;
                    const std::size_t n_graph = ai_nav_graph_.node_count();
                    const std::size_t start = static_cast<std::size_t>((bot.id * 29 + next_rand()) % n_graph);
                    for (std::size_t probe = 0; probe < std::min<std::size_t>(n_graph, 36u); ++probe) {
                        const Vec3 cand = ai_nav_graph_.node(static_cast<i32>((start + probe * 5u) % n_graph)).origin_g;
                        const f32 d_lkp = vec_dist_xy(cand, lkp);
                        if (d_lkp >= 220.0f && d_lkp <= 560.0f && std::abs(cand.z - lkp.z) <= 128.0f &&
                            !ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 180.0f, 6.0f)) {
                            return cand;
                        }
                    }
                }
                return threats[ti].pos_g;
            }
        }
        // Pick an uncleared nav node (or spawnpoint) spread away from other coalition teammates' goals
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>((bot.id * 37 + next_rand()) % n_graph);
            for (std::size_t probe = 0; probe < std::min<std::size_t>(n_graph, 48u); ++probe) {
                const std::size_t idx = (start + probe * 7u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                if (vec_dist_xy(bot.pos_g, cand) < 220.0f) continue;
                if (ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 260.0f, 12.0f)) continue;
                bool claimed = false;
                for (const auto& ob : bots_) {
                    if (ob.alive && ob.id != bot.id && ob.id != bid &&
                        vec_dist_xy(ob.goal_g, cand) < 220.0f) {
                        claimed = true;
                        break;
                    }
                }
                if (!claimed) return cand;
            }
        }
        if (!t_spawns_.empty()) {
            const std::size_t n = t_spawns_.size();
            for (std::size_t k = 0; k < n; ++k) {
                const Vec3 cand = t_spawns_[(static_cast<std::size_t>(bot.id) + k + next_rand()) % n].origin_g;
                if (!ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 240.0f, 12.0f)) {
                    return cand;
                }
            }
        }
    }

    // Normal HL1 DM scavenging & full-arena FFA patrol (strictly isolated from CS T/CT bomb/hostage logic!)
    if (deathmatch_ffa_) {
        if (bot.detour_timer <= 0.0f && !dm_pickups_.empty()) {
            f32 pk_score = 0.0f;
            const i32 pk_idx = select_best_dm_pickup_index(bot, 1600.0f, pk_score);
            if (pk_idx >= 0 && pk_score >= 0.22f) {
                return dm_pickups_[static_cast<std::size_t>(pk_idx)].origin_g;
            }
        }
        // Full-arena HL1 DM patrol: choose a distant reachable NavGraph node (>= 300u away, uncrowded)
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>((bot.id * 41 + next_rand()) % n_graph);
            Vec3 fallback_cand{};
            bool has_fb = false;
            for (std::size_t probe = 0; probe < std::min<std::size_t>(n_graph, 48u); ++probe) {
                const std::size_t idx = (start + probe * 7u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                const f32 d = vec_dist_xy(bot.pos_g, cand);
                if (d < 180.0f) continue;
                if (!has_fb) {
                    fallback_cand = cand;
                    has_fb = true;
                }
                if (d < 320.0f) continue;
                bool crowded = false;
                for (const auto& ob : bots_) {
                    if (ob.alive && ob.id != bot.id && vec_dist_xy(ob.goal_g, cand) < 180.0f) {
                        crowded = true;
                        break;
                    }
                }
                if (!crowded) {
                    return cand;
                }
            }
            if (has_fb) {
                return fallback_cand;
            }
        }
        // Secondary HL1 DM fallback: cycle across distant info_player_deathmatch / info_player_start spawnpoints
        const std::size_t total_sp = t_spawns_.size() + ct_spawns_.size();
        if (total_sp > 0u) {
            const std::size_t base = static_cast<std::size_t>(bot.id * 3 + next_rand()) % total_sp;
            for (std::size_t k = 0; k < total_sp; ++k) {
                const std::size_t si = (base + k) % total_sp;
                const Vec3 sp = (si < t_spawns_.size())
                    ? t_spawns_[si].origin_g
                    : ct_spawns_[si - t_spawns_.size()].origin_g;
                if (vec_dist_xy(bot.pos_g, sp) >= 240.0f) {
                    return sp;
                }
            }
        }
    }

    // When detouring around an obstacle, prefer a reachable nav node over a blind point inside a wall (#31)
    if (bot.detour_timer > 0.0f) {
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>(next_rand() % n_graph);
            for (std::size_t k = 0; k < std::min<std::size_t>(n_graph, 24u); ++k) {
                const std::size_t idx = (start + k * 5u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                const f32 d = vec_dist_xy(bot.pos_g, cand);
                if (d >= 160.0f && d <= 520.0f && std::abs(cand.z - bot.pos_g.z) <= 96.0f) {
                    return cand;
                }
            }
        }
        const f32 ang = bot.yaw_rad + bot.steer_dir * rand_range(1.1f, 2.2f);
        const f32 dist = rand_range(200.0f, 340.0f);
        return {
            bot.pos_g.x + std::cos(ang) * dist,
            bot.pos_g.y + std::sin(ang) * dist,
            bot.pos_g.z
        };
    }

    if (bot.team == kCsTeamT) {
        if (bomb_.c4_planted) {
            // Guard planted C4 from slight offset
            return {
                bomb_.c4_pos_g.x + rand_range(-120.0f, 120.0f),
                bomb_.c4_pos_g.y + rand_range(-120.0f, 120.0f),
                bomb_.c4_pos_g.z + 28.0f
            };
        }
        // Steer T bots toward dropped C4 if nobody is carrying it
        if (!bomb_.player_has_c4) {
            bool any_bot_has_c4 = false;
            for (const auto& other : bots_) {
                if (other.alive && other.has_c4) {
                    any_bot_has_c4 = true;
                    break;
                }
            }
            if (!any_bot_has_c4) {
                for (const auto& dw : dropped_weapons_) {
                    if (dw.is_c4) {
                        return dw.pos_g;
                    }
                }
            }
        }
        if (!bomb_sites_.empty()) {
            const auto& site = bomb_sites_[next_rand() % bomb_sites_.size()];
            return site.center_g;
        }
        if (!hostages_.empty()) {
            std::vector<const CsHostage*> valid_h;
            for (const auto& h : hostages_) {
                if (!h.is_chicken) valid_h.push_back(&h);
            }
            if (!valid_h.empty()) {
                return valid_h[next_rand() % valid_h.size()]->origin_g;
            }
        }
        if (!ct_spawns_.empty()) {
            return ct_spawns_[next_rand() % ct_spawns_.size()].origin_g;
        }
    } else {
        if (bomb_.c4_planted) {
            return {bomb_.c4_pos_g.x, bomb_.c4_pos_g.y, bomb_.c4_pos_g.z + 28.0f};
        }
        if (!hostages_.empty()) {
            // Head toward an unrescued alive hostage, or rescue zone if escorting one
            for (const auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && h.following_bot_id == bot.id && !rescue_zones_.empty()) {
                    return rescue_zones_[0].center_g;
                }
            }
            for (const auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && !h.following_player && h.following_bot_id < 0) {
                    return h.origin_g;
                }
            }
        }
        if (!bomb_sites_.empty()) {
            const auto& site = bomb_sites_[next_rand() % bomb_sites_.size()];
            return site.center_g;
        }
        if (!t_spawns_.empty()) {
            return t_spawns_[next_rand() % t_spawns_.size()].origin_g;
        }
    }

    return {
        bot.pos_g.x + rand_range(-320.0f, 320.0f),
        bot.pos_g.y + rand_range(-320.0f, 320.0f),
        bot.pos_g.z
    };
}


MapLearningStats CsMatchSystem::map_learning_stats() const noexcept {
    MapLearningStats stats{};
    stats.nav_nodes = ai_nav_graph_.node_count();
    stats.nav_edges = ai_nav_graph_.edge_count();
    for (std::size_t i = 0; i < ai_nav_graph_.node_count(); ++i) {
        const auto& n = ai_nav_graph_.node(static_cast<i32>(i));
        if ((n.flags & ai::NavNodeFlags::kChokepoint) != 0u) ++stats.choke_nodes;
        if ((n.flags & ai::NavNodeFlags::kSniperSpot) != 0u) ++stats.sniper_nodes;
        if ((n.flags & ai::NavNodeFlags::kCoverSpot) != 0u) ++stats.cover_nodes;
        if ((n.flags & ai::NavNodeFlags::kShelter) != 0u) ++stats.bunker_nodes;
        stats.total_danger += std::max(n.danger[0], n.danger[1]);
    }
    stats.death_memories = ai_squads_[0].active_death_memory_count(ai_sim_time_s_) +
                           ai_squads_[1].active_death_memory_count(ai_sim_time_s_);
    return stats;
}

std::vector<SectorCallout> CsMatchSystem::sector_callouts(std::size_t max_count) const {
    std::vector<SectorCallout> out;
    for (std::size_t i = 0; i < ai_nav_graph_.node_count(); ++i) {
        const auto& n = ai_nav_graph_.node(static_cast<i32>(i));
        if ((n.flags & ai::NavNodeFlags::kShelter) != 0u) {
            out.push_back({SectorCalloutKind::Bunker, n.origin_g, 1.0f, "BUNKER"});
        } else if ((n.flags & ai::NavNodeFlags::kSniperSpot) != 0u) {
            out.push_back({SectorCalloutKind::Sniper, n.origin_g, ai::compute_lane_exposure_score(n), "SNIPER"});
        } else if ((n.flags & ai::NavNodeFlags::kChokepoint) != 0u) {
            out.push_back({SectorCalloutKind::Choke, n.origin_g, static_cast<f32>(n.traffic_count), "CHOKE"});
        } else if ((n.flags & ai::NavNodeFlags::kCoverSpot) != 0u) {
            out.push_back({SectorCalloutKind::Cover, n.origin_g, 0.5f, "COVER"});
        }
    }
    for (const auto& pk : dm_pickups_) {
        if (pk.weapon_value >= 1.5f || pk.armor_value >= 50.0f || pk.health_value >= 25.0f) {
            out.push_back({SectorCalloutKind::Item, pk.origin_g, pk.weapon_value + pk.armor_value * 0.02f, "ITEM"});
        }
    }
    std::sort(out.begin(), out.end(), [](const SectorCallout& a, const SectorCallout& b) {
        return a.score > b.score;
    });
    if (out.size() > max_count) {
        out.resize(max_count);
    }
    return out;
}

std::vector<BotDebugColorEdge> CsMatchSystem::collect_bot_debug_edges(Vec3 center_g, f32 radius) const {
    std::vector<BotDebugColorEdge> out;
    if (ai_nav_graph_.empty()) return out;
    std::vector<ai::NavDebugEdge> raw;
    ai_nav_graph_.collect_debug_edges(center_g, radius, raw);
    out.reserve(raw.size());
    for (const auto& e : raw) {
        BotDebugColorEdge ce{};
        ce.a_g = e.a_g;
        ce.b_g = e.b_g;
        ce.flags = e.flags;
        ce.danger = e.max_danger;
        if ((e.flags & ai::NavEdgeFlags::kLadder) != 0u) {
            ce.rgb = {0.95f, 0.25f, 0.95f};
            ce.kind_label = "LADDER";
        } else if ((e.flags & ai::NavEdgeFlags::kDoor) != 0u) {
            ce.rgb = {1.0f, 0.55f, 0.15f};
            ce.kind_label = "DOOR";
        } else if ((e.flags & ai::NavEdgeFlags::kBreakable) != 0u) {
            ce.rgb = {0.95f, 0.35f, 0.35f};
            ce.kind_label = "BREAKABLE";
        } else if ((e.flags & ai::NavEdgeFlags::kCrouchJump) != 0u) {
            ce.rgb = {0.15f, 1.0f, 0.55f};
            ce.kind_label = "LONGJUMP";
        } else if ((e.flags & ai::NavEdgeFlags::kJump) != 0u) {
            ce.rgb = {0.25f, 0.95f, 0.25f};
            ce.kind_label = "JUMP";
        } else if ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u) {
            ce.rgb = {0.95f, 0.90f, 0.20f};
            ce.kind_label = "CROUCH";
        } else {
            const f32 d = std::clamp(e.max_danger * 0.5f, 0.0f, 1.0f);
            ce.rgb = {0.15f + 0.85f * d, 0.85f * (1.0f - d), 0.90f * (1.0f - d)};
            ce.kind_label = "WALK";
        }
        out.push_back(ce);
    }
    return out;
}

std::vector<BotBrainInspector> CsMatchSystem::collect_bot_brain_inspectors() const {
    std::vector<BotBrainInspector> out;
    out.reserve(bots_.size());
    for (const auto& b : bots_) {
        if (!b.alive) continue;
        const u8 sq_slot = (b.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        BotBrainInspector ins{};
        ins.bot_id = b.id;
        ins.top3 = b.top3_utility;
        ins.utility_scores = b.utility_scores;
        ins.slot = ai_squads_[sq_slot].bot_slot(b.id, ai_sim_time_s_);
        ins.awareness_pct = b.last_awareness_pct;
        ins.intent = b.tactical_intent;
        ins.confidence = b.confidence;
        out.push_back(ins);
    }
    return out;
}

std::vector<std::string> CsMatchSystem::build_bot_debug_lines(int debug_level) const {
    std::vector<std::string> lines;
    if (debug_level <= 0) return lines;

    const MapLearningStats ml = map_learning_stats();
    char hdr[208];
    std::snprintf(
        hdr, sizeof(hdr),
        "%s BOT_DEBUG %d | NAV:%zu EDGES:%zu CHOKE:%zu SNIPER:%zu COVER:%zu BUNKER:%zu DEATH_MEM:%zu DANGER:%.1f",
        deathmatch_ffa_ ? "HL1_DM" : "CS_16",
        debug_level, ml.nav_nodes, ml.nav_edges, ml.choke_nodes, ml.sniper_nodes,
        ml.cover_nodes, ml.bunker_nodes, ml.death_memories, ml.total_danger
    );
    lines.emplace_back(hdr);

    if (debug_level >= 2) {
        const auto callouts = sector_callouts(12u);
        for (const auto& c : callouts) {
            char cl[128];
            std::snprintf(cl, sizeof(cl), "SECTOR [%s] (%.0f, %.0f, %.0f) score=%.2f",
                          c.label, c.pos_g.x, c.pos_g.y, c.pos_g.z, c.score);
            lines.emplace_back(cl);
        }
    }

    if (debug_level >= 3) {
        const auto inspectors = collect_bot_brain_inspectors();
        for (const auto& ins : inspectors) {
            char bl[256];
            std::snprintf(
                bl, sizeof(bl),
                "BRAIN #%d INTENT:%s CONF:%.0f%% SLOT:%d AWARE:%.0f%% TOP3:[%s:%.2f, %s:%.2f, %s:%.2f]",
                ins.bot_id,
                bot_tactical_intent_name(ins.intent),
                ins.confidence.total * 100.0f,
                static_cast<int>(ins.slot),
                ins.awareness_pct,
                ins.top3[0].action_name ? ins.top3[0].action_name : "-", ins.top3[0].score,
                ins.top3[1].action_name ? ins.top3[1].action_name : "-", ins.top3[1].score,
                ins.top3[2].action_name ? ins.top3[2].action_name : "-", ins.top3[2].score
            );
            lines.emplace_back(bl);
        }
    }
    return lines;
}


} // namespace gsr::world

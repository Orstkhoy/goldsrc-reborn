// The three big ones: monster_tentacle, monster_bigmomma (Gonarch) with its info_bigmomma path, and monster_nihilanth.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace gsr::world {

using namespace sim_detail;

namespace {

// NpcEntity::ai_phase of a tentacle
constexpr i32 kListens = 0;
constexpr i32 kSwings = 1;  // About to hit `enemy_last_seen`
constexpr i32 kRetreats = 2;

constexpr f32 kTentacleHidden = 32.0f;    // Height while it is down in its pit
constexpr f32 kTentacleHearing = 2.0f;    // Hears twice as far as others
constexpr f32 kTentacleRetreatSeconds = 6.0f;
constexpr f32 kTentacleSwingSeconds = 0.6f;
constexpr f32 kNoiseSeconds = 0.3f;
constexpr std::size_t kMaxNoises = 32;

// NpcEntity::ai_phase of a Gonarch. `prey_id` is the node it is busy with, or -1 at the end of the path.
constexpr i32 kWalksToNode = 0;
constexpr i32 kStaysAtNode = 1;
constexpr i32 kLeavesNode = 2;

constexpr f32 kGonarchHealthFactor = 1.5f; // Skill "medium"
constexpr f32 kGonarchRunFactor = 2.0f;
constexpr f32 kGonarchFallSpeed = 500.0f;
constexpr f32 kGonarchLeap = 96.0f; // It jumps to a node that is this much lower and close by
constexpr f32 kMortarGravity = 400.0f;
constexpr f32 kBossStuckSeconds = 3.0f;
constexpr f32 kNodeSequenceSeconds = 1.5f; // How long an animation at a node is at least seen

// Spawnflags of info_bigmomma
constexpr int kNodeRun = 1;
constexpr int kNodeWait = 2;

// NpcEntity::ai_phase of a Nihilanth that is dying
constexpr i32 kFallsApart = 100;
constexpr i32 kGone = 101;
constexpr f32 kNihilanthDeathSeconds = 8.0f;


} // namespace

// ----------------------------------------------------------------------------------------------------------------
// Noises
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::report_noise(Vec3 pos_goldsrc, f32 radius) {
    if (radius <= 0.0f) return;
    if (noises_.size() >= kMaxNoises) noises_.erase(noises_.begin());
    noises_.push_back({pos_goldsrc, radius, 0.0f});
}

void WorldSimulation::step_noises(const NpcFrame& f) {
    std::erase_if(noises_, [&](Noise& n) { return (n.age += f.dt) > kNoiseSeconds; });
    if (has_noise_player_pos_ && f.dt > 0.0f && player_health_ > 0.0f) {
        // The faster the player walks, the louder. Who crouches or stands still is hard to hear.
        const f32 speed = length_xy(math::sub(f.player, noise_player_pos_)) / f.dt;
        if (speed > 20.0f && speed < 2000.0f) { // One noise that goes along, so that it does not push out the shots
            auto steps = std::find_if(noises_.begin(), noises_.end(), [](const Noise& n) { return n.steps; });
            if (steps == noises_.end()) {
                report_noise(f.player, 1.0f);
                steps = std::prev(noises_.end());
            }
            *steps = {f.player, std::min(speed, 512.0f), 0.0f, true};
        }
    }
    noise_player_pos_ = f.player;
    has_noise_player_pos_ = true;
}

// ----------------------------------------------------------------------------------------------------------------
// monster_tentacle
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::strike_with_tentacle(NpcEntity& npc, Vec3 at, f32 reach, f32 damage, const NpcFrame& f) {
    const auto hit = [&](Vec3 pos, i32 id) {
        const Vec3 d = math::sub(pos, at);
        if (length_xy(d) > reach || std::abs(d.z) > 72.0f) return false;
        if (f.collision == nullptr) return true;
        const Vec3 axis{npc.origin_goldsrc.x, npc.origin_goldsrc.y, pos.z};
        const auto tr = f.collision->trace_hull_ignoring(axis, pos, 0u, npc_solid_id(npc.id));
        return !tr.all_solid && (tr.fraction >= 0.999f || tr.hit_entity_id == npc_solid_id(id)); // Walls protect
    };
    play_npc_sound(npc, npc.sound_attack, 1.0f);
    if (player_health_ > 0.0f && hit(f.player, kNpcEnemyPlayer)) damage_events_.push_back({damage, false});
    for (auto& other : npcs_) {
        if (other.id != npc.id && other.alive && other.faction != NpcFaction::Hostile && hit(npc_middle(other), other.id)) {
            (void)damage_npc(other.id, damage);
        }
    }
}

// Blind, but it hears everything around its pit.
void WorldSimulation::step_tentacle(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    npc.ai_timer = std::max(0.0f, npc.ai_timer - f.dt);

    // A hazard that starts while it is there burns it. Some pits hurt the player from the beginning: that is no news.
    npc.height = npc.active && npc.ai_phase != kRetreats ? kTentacleHeight : kTentacleHidden;
    const Vec3 at = npc.origin_goldsrc;
    const auto burning = std::count_if(entities_.begin(), entities_.end(), [&](const BrushEntity& ent) {
        if (ent.kind != BrushEntityKind::TriggerHurt || ent.killed || !ent.active || ent.hurt_damage <= 0.0f) return false;
        if ((ent.spawnflags & 32) != 0 || !is_master_triggered(ent.master)) return false; // 32 = only for players
        Vec3 mins{}, maxs{};
        entity_world_aabb(ent, mins, maxs);
        return aabb_overlaps({at.x - npc.radius, at.y - npc.radius, at.z}, {at.x + npc.radius, at.y + npc.radius, at.z + npc.height}, mins, maxs);
    });
    if (npc.active && npc.prey_id >= 0 && burning > npc.prey_id) { // `prey_id` = the hazards it has got used to
        npc.active = false;
        play_npc_sound(npc, npc.sound_die, 1.0f);
    }
    if (npc.prey_id < 0 || npc.ai_phase != kRetreats) npc.prey_id = static_cast<i32>(burning);
    if (!npc.active) { // Beaten. It lies in its pit for good
        npc.height = kTentacleHidden;
        npc.active_sequence_name = "Pit_Idle";
        return;
    }

    if (npc.ai_phase == kRetreats) {
        if (npc.ai_timer > 0.0f) return;
        npc.ai_phase = kListens;
        npc.height = kTentacleHeight;
    }
    if (npc.ai_phase == kSwings) {
        npc.state = NpcState::Attack;
        if (npc.ai_timer > 0.0f) return;
        npc.ai_phase = kListens;
        npc.attack_cooldown = 0.8f;
        const Vec3 d = math::sub(npc.enemy_last_seen, at);
        if (length_xy(d) > npc.radius + 128.0f) strike_with_tentacle(npc, npc.enemy_last_seen, 64.0f, npc.attack_damage, f);
        else { // Too close for a blow from above: sweeps over this side of the floor
            const Vec3 ahead{std::cos(npc.yaw_radians) * 112.0f, std::sin(npc.yaw_radians) * 112.0f, d.z};
            strike_with_tentacle(npc, math::add(npc.origin_goldsrc, ahead), 128.0f, npc.attack_damage * 0.25f, f);
        }
        return;
    }
    if (npc.attack_cooldown > 0.0f) return;

    const Noise* loudest = nullptr;
    f32 best = 0.0f;
    for (const auto& n : noises_) {
        const f32 dz = n.pos.z - npc.origin_goldsrc.z;
        if (dz < -72.0f || dz > npc.height + 72.0f) continue;
        const f32 left = n.radius * kTentacleHearing - length_xy(math::sub(n.pos, npc.origin_goldsrc));
        if (left <= best) continue;
        best = left;
        loudest = &n;
    }
    if (loudest == nullptr) {
        npc.yaw_radians += 0.3f * f.dt; // Sways and feels its way around
        return;
    }
    const Vec3 d = math::sub(loudest->pos, npc.origin_goldsrc);
    const f32 dist = std::max(1.0f, length_xy(d));
    const f32 k = std::min(1.0f, npc.reach / dist); // Hits the edge when the noise is too far away
    npc.yaw_radians = std::atan2(d.y, d.x);
    npc.enemy_last_seen = {npc.origin_goldsrc.x + d.x * k, npc.origin_goldsrc.y + d.y * k, loudest->pos.z};
    if (f.collision != nullptr) {
        const Vec3 axis{npc.origin_goldsrc.x, npc.origin_goldsrc.y, loudest->pos.z};
        const auto tr = f.collision->trace_hull_ignoring(axis, npc.enemy_last_seen, 0u, npc_solid_id(npc.id));
        if (!tr.start_solid && !tr.all_solid) npc.enemy_last_seen = tr.end_pos; // Hits the wall
    }
    npc.ai_phase = kSwings;
    npc.ai_timer = kTentacleSwingSeconds;
    npc.state = NpcState::Attack;
    play_npc_sound(npc, npc.sound_use, 0.9f);
}

// Its model has animations of its own for the floor and for three heights above it. All others show it deep in its pit.
void WorldSimulation::animate_tentacle(NpcEntity& npc, f32 dt) {
    std::string want = "Pit_Idle";
    if (npc.active && npc.ai_phase != kRetreats) {
        const f32 reaches = npc.enemy_last_seen.z - npc.origin_goldsrc.z; // The height of the last noise
        want = reaches < 216.0f ? "Floor" : (reaches < 408.0f ? "Lev1" : (reaches < 600.0f ? "Lev2" : "Lev3"));
        want += npc.ai_phase == kSwings ? "_Strike" : "_Idle";
    }
    const bool still_strikes = npc.active_sequence_name.ends_with("_Strike") && want.ends_with("_Idle") && npc.sequence_time < 1.0f;
    npc.sequence_time += dt;
    if (still_strikes || npc.active_sequence_name == want) return;
    npc.active_sequence_name = std::move(want);
    npc.sequence_time = 0.0f;
}

// ----------------------------------------------------------------------------------------------------------------
// monster_bigmomma
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::load_boss_node(const formats::BspEntityData& ent) {
    BossNode node{};
    node.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    node.target = to_lower(get_kv_str(ent.kv, "target"));
    node.reach_target = to_lower(get_kv_str(ent.kv, "reachtarget"));
    if (node.reach_target.empty()) node.reach_target = to_lower(get_kv_str(ent.kv, "message"));
    node.sequence = get_kv_str(ent.kv, "reachsequence");
    node.presequence = get_kv_str(ent.kv, "presequence");
    const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
    node.runs = (flags & kNodeRun) != 0;
    node.waits = (flags & kNodeWait) != 0;
    if (!parse_vec3(get_kv_str(ent.kv, "origin"), node.origin_goldsrc)) return;
    Vec3 angles{0.0f, get_kv_float(ent.kv, "angle", 0.0f), 0.0f};
    (void)parse_vec3(get_kv_str(ent.kv, "angles"), angles);
    node.yaw_radians = angles.y * math::kPi / 180.0f;
    node.radius = std::max(0.0f, get_kv_float(ent.kv, "radius", 0.0f));
    node.delay = std::max(0.0f, get_kv_float(ent.kv, "reachdelay", 0.0f));
    node.health = std::max(0.0f, get_kv_float(ent.kv, "health", 0.0f));
    boss_nodes_.push_back(std::move(node));
}

void WorldSimulation::prepare_bosses() {
    const auto find = [&](const std::string& name) {
        for (std::size_t i = 0; i < boss_nodes_.size(); ++i) {
            if (!name.empty() && boss_nodes_[i].targetname == name) return static_cast<i32>(i);
        }
        return -1;
    };
    for (auto& npc : npcs_) {
        if (npc.kind != NpcKind::BigMomma) continue;
        // `netname` or `target` names the first node. If `target` does not, it is what fires on death. Without a
        // name, the path starts at the node that no other node leads to.
        i32 first = find(to_lower(get_kv_str(npc.spawn_keys, "netname")));
        const bool lost = first < 0 || npc.spawn_keys.contains(kKeyAtNode);
        if (const i32 named = find(npc.target); named >= 0) {
            if (first < 0) first = named;
            npc.target.clear();
        }
        for (std::size_t i = 0; first < 0 && i < boss_nodes_.size(); ++i) {
            const bool follows = std::any_of(boss_nodes_.begin(), boss_nodes_.end(), [&](const BossNode& n) {
                return !n.target.empty() && n.target == boss_nodes_[i].targetname;
            });
            if (!follows) first = static_cast<i32>(i);
        }
        npc.prey_id = first;
        npc.ai_phase = first >= 0 ? kWalksToNode : kStaysAtNode;
        if (first >= 0 && lost && npc.spawn_keys.contains(kKeyHome)) { // From another map, and not from the seam
            npc.origin_goldsrc = npc.spawn_origin_goldsrc = boss_nodes_[static_cast<std::size_t>(first)].origin_goldsrc;
        }
        // Where the path ends, the last node can name something that is no node: that fires on death, too
        i32 last = first;
        for (std::size_t i = 0; last >= 0 && i < boss_nodes_.size() && npc.target.empty(); ++i) {
            const std::string& next = boss_nodes_[static_cast<std::size_t>(last)].target;
            last = find(next);
            if (last < 0) npc.target = next;
        }
    }
}

// What another map has to know about a Gonarch: the name of the node it is busy with. The maps of its fight share a
// landmark, and the node where it waits is right behind the seam. From anywhere else, it starts at a node there.
std::unordered_map<std::string, std::string> WorldSimulation::boss_travel_keys(const NpcEntity& npc) const {
    auto keys = npc.spawn_keys;
    keys.erase(kKeyAtNode);
    const bool has_node = npc.prey_id >= 0 && npc.prey_id < static_cast<i32>(boss_nodes_.size());
    if (has_node) keys["netname"] = boss_nodes_[static_cast<std::size_t>(npc.prey_id)].targetname;
    else keys.erase("netname");
    const bool waits = has_node && npc.ai_phase == kStaysAtNode && boss_nodes_[static_cast<std::size_t>(npc.prey_id)].waits;
    if (!waits) keys[kKeyAtNode] = "1";
    return keys;
}

void WorldSimulation::reach_boss_node(NpcEntity& npc) {
    const BossNode node = boss_nodes_[static_cast<std::size_t>(npc.prey_id)]; // A copy: targets can change a lot
    npc.ai_phase = kStaysAtNode;
    npc.ai_timer = node.sequence.empty() ? node.delay : std::max(node.delay, kNodeSequenceSeconds);
    npc.script_stuck_timer = 0.0f;
    npc.yaw_radians = node.yaw_radians;
    npc.active_sequence_name = node.sequence;
    if (node.health > 0.0f) npc.health = npc.max_health = node.health * kGonarchHealthFactor;
    const bool last = std::none_of(boss_nodes_.begin(), boss_nodes_.end(), [&](const BossNode& n) {
        return !node.target.empty() && n.targetname == node.target;
    });
    if (last && !node.waits) npc.prey_id = -1; // Now it can die
    if (!node.reach_target.empty()) fire_target(node.reach_target);
}

// Off the ledge first, then down. Where a wall is in the way, straight down.
void WorldSimulation::leap_down(NpcEntity& npc, Vec3 d, const NpcFrame& f) {
    npc.moving = true;
    const Vec3 middle{0.0f, 0.0f, 32.0f}; // Of hull 2
    const auto fly = [&](Vec3 step) {
        const Vec3 from = npc.origin_goldsrc;
        Vec3 to = math::add(from, step);
        if (f.collision != nullptr) {
            const auto tr = f.collision->trace_hull_ignoring(math::add(from, middle), math::add(to, middle), 2u, npc_solid_id(npc));
            if (tr.start_solid || tr.all_solid) return false;
            to = math::sub(tr.end_pos, middle);
        }
        return !npc_runs_into_player(npc, to, f) && place_npc(npc, to) && math::length(math::sub(npc.origin_goldsrc, from)) > math::length(step) * 0.5f;
    };
    const f32 share = npc.move_speed * kGonarchRunFactor * f.dt / std::max(length_xy(d), 1.0f);
    const Vec3 ahead{d.x * share, d.y * share, 0.0f};
    const Vec3 at = math::add(npc.origin_goldsrc, middle);
    const bool on_ledge = f.collision != nullptr &&
                          f.collision->trace_hull_ignoring(at, {at.x, at.y, at.z - kGonarchLeap}, 2u, npc_solid_id(npc)).fraction < 1.0f;
    const Vec3 fall{0.0f, 0.0f, on_ledge ? 0.0f : -kGonarchFallSpeed * f.dt};
    if (!fly(math::add(ahead, fall)) && !on_ledge) (void)fly(fall);
}

void WorldSimulation::step_big_momma(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    npc.ai_timer = std::max(0.0f, npc.ai_timer - f.dt);
    look_for_enemy(npc, f);
    NpcEnemy enemy{};
    if (npc.enemy_id >= 0 && !find_npc_enemy(npc.enemy_id, f, enemy)) npc.enemy_id = -1;
    const bool sees = npc.enemy_id >= 0 && npc.sees_enemy;
    if (sees) npc.enemy_last_seen = enemy.pos;

    // An index from a damaged saved game must not lead anywhere
    if (npc.prey_id >= static_cast<i32>(boss_nodes_.size())) npc.prey_id = -1;
    if (npc.ai_timer <= 0.0f) npc.active_sequence_name.clear();
    if (npc.prey_id >= 0) {
        const BossNode& node = boss_nodes_[static_cast<std::size_t>(npc.prey_id)];
        if (npc.ai_phase == kStaysAtNode && node.health <= 0.0f && npc.ai_timer <= 0.0f && !node.waits) npc.ai_phase = kLeavesNode;
        if (npc.ai_phase == kLeavesNode) {
            const auto next = std::find_if(boss_nodes_.begin(), boss_nodes_.end(), [&](const BossNode& n) {
                return !node.target.empty() && n.targetname == node.target;
            });
            npc.prey_id = next != boss_nodes_.end() ? static_cast<i32>(next - boss_nodes_.begin()) : -1;
            npc.ai_phase = npc.prey_id >= 0 ? kWalksToNode : kStaysAtNode;
            npc.active_sequence_name.clear();
            if (npc.prey_id >= 0 && !next->presequence.empty()) {
                npc.active_sequence_name = next->presequence;
                npc.ai_timer = kNodeSequenceSeconds;
            }
        }
    }

    const Vec3 to_enemy = math::sub(npc.enemy_last_seen, npc_middle(npc));
    const f32 enemy_dist = length_xy(to_enemy);
    const auto walk = [&](Vec3 d, f32 stop, f32 speed) {
        const f32 dist = length_xy(d);
        if (dist <= stop) return;
        npc.moving = true;
        npc.state = NpcState::Chase;
        walk_npc(npc, math::add(npc.origin_goldsrc, d), std::min(speed * f.dt, dist - stop), f);
    };

    if (npc.prey_id >= 0 && npc.ai_phase == kWalksToNode && npc.active_sequence_name.empty()) {
        const BossNode& node = boss_nodes_[static_cast<std::size_t>(npc.prey_id)];
        const Vec3 d = math::sub(node.origin_goldsrc, npc.origin_goldsrc);
        const f32 near = std::max(node.radius, 16.0f);
        if (length_xy(d) <= near) {
            reach_boss_node(npc);
            return;
        }
        npc.yaw_radians = std::atan2(d.y, d.x);
        const Vec3 before = npc.origin_goldsrc;
        if (d.z < -kGonarchLeap && -d.z * 2.0f > length_xy(d)) { // Down a shaft
            leap_down(npc, d, f);
        } else {
            walk(d, near * 0.5f, node.runs ? npc.move_speed * kGonarchRunFactor : npc.move_speed);
        }
        // There are no paths around corners here. A boss that cannot get on would stop the whole map.
        const bool stuck = math::length(math::sub(npc.origin_goldsrc, before)) < npc.move_speed * f.dt * 0.1f;
        npc.script_stuck_timer = stuck ? npc.script_stuck_timer + f.dt : 0.0f;
        if (npc.script_stuck_timer > kBossStuckSeconds && !npc_runs_into_player(npc, node.origin_goldsrc, f)) {
            npc.script_stuck_timer = 0.0f;
            npc.origin_goldsrc = node.origin_goldsrc;
        }
    } else if (sees && npc.active_sequence_name.empty()) {
        npc.yaw_radians = std::atan2(to_enemy.y, to_enemy.x);
        if (npc.prey_id < 0 && enemy_dist > 600.0f) walk(to_enemy, 600.0f, npc.move_speed); // Its path is over: comes after the enemy
    }
    if (f.collision != nullptr && !npc.moving) move_npc(npc, 0.0f, 0.0f, f);

    if (!sees || npc.attack_cooldown > 0.0f || !npc.active_sequence_name.empty()) return;
    if (enemy_dist <= npc.attack_range && std::abs(to_enemy.z) <= npc.height) {
        npc.state = NpcState::Attack;
        npc.attack_cooldown = 1.2f;
        play_npc_sound(npc, npc.sound_attack, 1.0f);
        hurt_npc_enemy(npc, npc.attack_damage);
        return;
    }
    if (npc_shots_.size() >= kMaxNpcShots) return;
    // A lump of acid that flies in a high arc
    npc.state = NpcState::Attack;
    npc.attack_cooldown = 3.0f;
    NpcShot shot{};
    shot.pos = {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height};
    const Vec3 d = math::sub(enemy.pos, shot.pos);
    const f32 seconds = std::clamp(length_xy(d) / 500.0f, 0.8f, 2.5f);
    shot.velocity = {d.x / seconds, d.y / seconds, d.z / seconds + 0.5f * kMortarGravity * seconds};
    shot.gravity = kMortarGravity;
    shot.splash_radius = 200.0f;
    shot.damage = 60.0f;
    shot.seconds_left = 6.0f;
    shot.owner_id = npc.id;
    npc_shots_.push_back(shot);
    play_npc_sound(npc, npc.sound_use, 1.0f);
}

// ----------------------------------------------------------------------------------------------------------------
// monster_nihilanth
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::step_nihilanth(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    look_for_enemy(npc, f);
    NpcEnemy enemy{};
    if (npc.enemy_id >= 0 && !find_npc_enemy(npc.enemy_id, f, enemy)) npc.enemy_id = -1;
    if (npc.enemy_id < 0) return;
    if (npc.sees_enemy) npc.enemy_last_seen = enemy.pos;

    const Vec3 d = math::sub(npc.enemy_last_seen, npc_middle(npc));
    const f32 dist = std::max(1.0f, length_xy(d));
    npc.yaw_radians = std::atan2(d.y, d.x);
    npc.ai_timer -= f.dt;
    if (npc.ai_timer <= 0.0f) {
        npc.ai_timer = 5.0f;
        npc.ai_phase ^= 1; // Circles the other way round
    }
    const f32 side = (npc.ai_phase & 1) != 0 ? 0.5f : -0.5f;
    const f32 approach = dist > 900.0f ? 1.0f : (dist < 500.0f ? -1.0f : 0.0f);
    // The map can say how low and how high it flies
    f32 height = npc.enemy_last_seen.z + 220.0f;
    const auto low = named_origins_.find("n_min"), high = named_origins_.find("n_max");
    if (high != named_origins_.end()) height = std::min(height, high->second.z);
    if (low != named_origins_.end()) height = std::max(height, low->second.z);
    const f32 climb = std::clamp((height - npc_middle(npc).z) / 64.0f, -1.0f, 1.0f);
    const Vec3 ahead{d.x / dist, d.y / dist, 0.0f};
    npc.moving = true;
    npc.state = NpcState::Chase;
    fly_npc(npc, scaled({ahead.x * approach - ahead.y * side, ahead.y * approach + ahead.x * side, climb}, npc.move_speed * f.dt), f);

    if (!npc.sees_enemy || math::length(d) > npc.attack_range) return;
    npc.state = NpcState::Attack;
    if (npc.attack_cooldown > 0.0f || npc_shots_.size() >= kMaxNpcShots || !npc_sees(npc, enemy, f)) return;
    // Volleys of five. Once it has lost half its health, the last ball of each follows its victim, and it hurries.
    const bool angry = npc.health <= npc.max_health * 0.5f;
    const i32 shot_index = std::clamp(npc.ai_phase >> 1, 0, 4);
    npc.ai_phase = (npc.ai_phase & 1) | (((shot_index + 1) % 5) << 1);
    const bool last = shot_index == 4;
    npc.attack_cooldown = last ? (angry ? 1.5f : 3.0f) : 0.25f;
    NpcShot shot{};
    shot.pos = {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.75f};
    shot.homing = last && angry;
    shot.velocity = scaled(math::normalize(math::sub(enemy.pos, shot.pos)), shot.homing ? 300.0f : 800.0f);
    shot.damage = npc.attack_damage;
    shot.seconds_left = shot.homing ? 8.0f : 5.0f;
    shot.owner_id = npc.id;
    shot.target_id = npc.enemy_id;
    npc_shots_.push_back(shot);
    if (shot_index == 0) play_npc_sound(npc, npc.sound_attack, 1.0f);
}

// Fires "n_dead" when it is beaten. The map of the original then triggers it once more to end the game (trigger_npcs).
void WorldSimulation::step_dying_nihilanth(NpcEntity& npc, const NpcFrame& f) {
    if (npc.ai_phase == kGone) {
        npc.visible = false; // Again after loading a saved game
        return;
    }
    if (npc.ai_phase != kFallsApart) {
        npc.ai_phase = kFallsApart;
        npc.ai_timer = kNihilanthDeathSeconds;
        std::erase_if(npc_shots_, [&](const NpcShot& s) { return s.owner_id == npc.id; });
        fire_target("n_dead");
    }
    const i32 flashes = static_cast<i32>(npc.ai_timer * 4.0f);
    npc.ai_timer -= f.dt;
    fly_npc(npc, {0.0f, 0.0f, 24.0f * f.dt}, f);
    if (npc.ai_timer > 0.0f && static_cast<i32>(npc.ai_timer * 4.0f) != flashes) { // Light breaks out of its head
        const f32 a = static_cast<f32>(flashes) * 2.4f; // Never the same way twice
        const Vec3 head{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.8f};
        WorldFxEvent fx{};
        fx.kind = WorldFxKind::Beam;
        fx.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(head);
        fx.end_position_yup = physics::BspCollisionWorld::goldsrc_to_yup(
            math::add(head, {std::cos(a) * 512.0f, std::sin(a) * 512.0f, std::sin(a * 1.7f) * 384.0f}));
        fx.duration = 0.4f;
        fx.color_r = 120;
        fx.color_g = 255;
        fx.color_b = 120;
        fx_events_.push_back(fx);
    }
    if (npc.ai_timer <= 0.0f) {
        npc.ai_phase = kGone;
        npc.visible = false;
    }
}

// ----------------------------------------------------------------------------------------------------------------

// Bosses that a weapon cannot kill now. Returns whether that is so. If not, the damage counts as usual.
bool WorldSimulation::survive_boss_damage(NpcEntity& npc, f32 damage) {
    if (npc.kind == NpcKind::Tentacle) {
        if (!npc.active || npc.ai_phase == kRetreats) return true;
        npc.health -= damage;
        if (npc.health <= 0.0f) { // Only a hazard or a trigger ends it
            npc.health = npc.max_health;
            npc.ai_phase = kRetreats;
            npc.ai_timer = kTentacleRetreatSeconds;
            npc.height = kTentacleHidden;
            play_npc_sound(npc, npc.sound_pain, 1.0f);
        }
        fire_npc_condition(npc, 2);
        return true;
    }
    if (npc.kind == NpcKind::BigMomma && npc.prey_id >= 0 && npc.health <= damage) { // On to the next node
        npc.health = 1.0f;
        const auto node = static_cast<std::size_t>(npc.prey_id);
        const bool waits = node < boss_nodes_.size() && boss_nodes_[node].waits;
        if (npc.ai_phase == kStaysAtNode && !waits) npc.ai_phase = kLeavesNode;
        play_npc_sound(npc, npc.sound_pain, 1.0f);
        fire_npc_condition(npc, 2);
        return true;
    }
    return false;
}

} // namespace gsr::world

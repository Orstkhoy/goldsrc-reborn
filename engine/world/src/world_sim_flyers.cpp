// What flies over a campaign map: the Apache, the Osprey with its soldiers, and the birds of the last map.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

namespace {

// NpcEntity::ai_phase of an aircraft. `prey_id` is the path_corner that it flies to, or -1 before the first one.
constexpr i32 kFlies = 0;
constexpr i32 kDropsSoldiers = 1;
constexpr i32 kCrashes = 2;

constexpr i32 kNoWreck = 8; // Spawnflag of an Apache that blows up in the air

constexpr f32 kApacheSpeed = 400.0f;
constexpr f32 kApacheGunRange = 2048.0f;
constexpr f32 kApacheGunSeconds = 0.1f;
constexpr int kApacheHitsEvery = 4; // Of its bullets, the others go past
constexpr f32 kApacheRocketSeconds = 10.0f;
constexpr f32 kRocketSpeed = 900.0f;

constexpr f32 kOspreySpeed = 500.0f;
constexpr f32 kOspreyCruise = 400.0f; // Slower corners are the way down to where it drops soldiers
constexpr std::size_t kOspreySeats = 4;
constexpr f32 kRopeSpeed = 200.0f;
constexpr f32 kRopeSeconds = 8.0f;

constexpr f32 kBirdSpeed = 150.0f;
constexpr f32 kFlockRange = 700.0f; // How far a flock goes from where it starts

f32 length_xy(Vec3 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }

// An aircraft hangs below its origin, and the corners are for the origin
Vec3 model_origin(const NpcEntity& npc) noexcept {
    return {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.model_offset_z};
}

f32 turned_to(f32 yaw, f32 wish, f32 by) noexcept {
    const f32 d = std::remainder(wish - yaw, 2.0f * math::kPi);
    return yaw + std::clamp(d, -by, by);
}

} // namespace

// ----------------------------------------------------------------------------------------------------------------
// Aircraft
// ----------------------------------------------------------------------------------------------------------------

i32 WorldSimulation::path_corner_after(const NpcEntity& npc) const {
    const std::string& name = npc.prey_id < 0 || npc.prey_id >= static_cast<i32>(path_nodes_.size())
                                  ? npc.path_start
                                  : path_nodes_[static_cast<std::size_t>(npc.prey_id)].target;
    const auto found = std::find_if(path_nodes_.begin(), path_nodes_.end(), [&](const PathNode& n) { return !name.empty() && n.targetname == name; });
    return found != path_nodes_.end() ? static_cast<i32>(found - path_nodes_.begin()) : -1;
}

// Changes the speed smoothly. The paths of the maps are in free air, and what sticks out a bit must not stop an aircraft.
void WorldSimulation::fly_aircraft(NpcEntity& npc, Vec3 wish, const NpcFrame& f) {
    const f32 share = std::min(1.0f, 1.2f * f.dt);
    npc.velocity = math::add(npc.velocity, scaled(math::sub(wish, npc.velocity), share));
    npc.origin_goldsrc = math::add(npc.origin_goldsrc, scaled(npc.velocity, f.dt));
    npc.moving = true;
    npc.ai_timer -= f.dt;
    if (npc.ai_timer <= 0.0f) {
        npc.ai_timer = 3.0f; // The length of the rotor sound
        play_npc_sound(npc, npc.sound_use, 1.0f);
    }
}

void WorldSimulation::step_apache(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    if (!npc.active) return; // Stands until somebody triggers it
    if (npc.prey_id < 0) npc.prey_id = path_corner_after(npc);
    look_for_enemy(npc, f);
    NpcEnemy enemy{};
    const bool sees = npc.sees_enemy && find_npc_enemy(npc.enemy_id, f, enemy);

    Vec3 wish{};
    if (npc.prey_id >= 0 && npc.prey_id < static_cast<i32>(path_nodes_.size())) {
        const Vec3 d = math::sub(path_nodes_[static_cast<std::size_t>(npc.prey_id)].origin, model_origin(npc));
        const f32 dist = math::length(d);
        if (dist < 128.0f) {
            if (const i32 next = path_corner_after(npc); next >= 0) npc.prey_id = next;
        }
        if (dist > 1.0f) wish = scaled(d, std::min(kApacheSpeed, dist) / dist);
    }
    fly_aircraft(npc, wish, f);
    const Vec3 d = sees ? math::sub(enemy.pos, npc_middle(npc)) : npc.velocity;
    if (length_xy(d) > 8.0f) npc.yaw_radians = turned_to(npc.yaw_radians, std::atan2(d.y, d.x), 1.5f * f.dt);

    npc.special_cooldown = std::max(0.0f, npc.special_cooldown - f.dt);
    const bool aims = sees && math::length(d) <= kApacheGunRange &&
                      std::abs(std::remainder(std::atan2(d.y, d.x) - npc.yaw_radians, 2.0f * math::kPi)) < 0.5f;
    if (!aims) return;
    npc.state = NpcState::Attack;
    const Vec3 ahead{std::cos(npc.yaw_radians), std::sin(npc.yaw_radians), 0.0f};
    const Vec3 nose = math::add(npc_middle(npc), scaled(ahead, 100.0f));
    if (npc.attack_cooldown <= 0.0f && std::fmod(npc.anim_time, 3.0f) < 2.0f) { // Two seconds of fire, one of rest
        npc.attack_cooldown = kApacheGunSeconds;
        const int shot = npc.shots_fired++;
        const bool hits = shot % kApacheHitsEvery == 0;
        const f32 off = hits ? 0.0f : (shot % 2 == 0 ? 40.0f : -40.0f);
        push_beam_fx(nose, {enemy.pos.x - ahead.y * off, enemy.pos.y + ahead.x * off, enemy.pos.z}, 0.06f, 255, 210, 120);
        play_npc_sound(npc, npc.sound_attack, 0.7f);
        if (hits) hurt_npc_enemy(npc.enemy_id, npc.attack_damage);
    }
    if (npc.special_cooldown <= 0.0f && npc_shots_.size() + 2 <= kMaxNpcShots) {
        npc.special_cooldown = kApacheRocketSeconds;
        for (const f32 side : {-80.0f, 80.0f}) {
            NpcShot rocket{};
            rocket.pos = {nose.x - ahead.y * side, nose.y + ahead.x * side, nose.z};
            rocket.velocity = scaled(math::normalize(math::sub(enemy.pos, rocket.pos)), kRocketSpeed);
            rocket.damage = 100.0f;
            rocket.splash_radius = 200.0f;
            rocket.explodes = true;
            rocket.seconds_left = 6.0f;
            rocket.owner_id = npc.id;
            npc_shots_.push_back(rocket);
        }
    }
}

// It circles over the map. When some of the soldiers there are dead, it brings others.
void WorldSimulation::step_osprey(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    if (!npc.active) return;
    const auto is_soldier = [](const NpcEntity& n) { return n.classname == "monster_human_grunt" && !n.dormant; };
    const auto dead_soldiers = [&] {
        std::vector<NpcEntity*> dead;
        for (auto& n : npcs_) {
            if (is_soldier(n) && !n.alive && dead.size() < kOspreySeats) dead.push_back(&n);
        }
        return dead;
    };
    const auto speed_at = [&](i32 node) { return node >= 0 ? path_nodes_[static_cast<std::size_t>(node)].speed : 0.0f; };
    if (npc.prey_id < 0) npc.prey_id = path_corner_after(npc);
    if (npc.prey_id < 0 || npc.prey_id >= static_cast<i32>(path_nodes_.size())) return;

    if (npc.ai_phase == kDropsSoldiers) {
        fly_aircraft(npc, {}, f);
        npc.special_cooldown -= f.dt;
        const bool on_ropes = std::any_of(npcs_.begin(), npcs_.end(), [](const NpcEntity& n) { return n.alive && n.on_rope; });
        if (on_ropes && npc.special_cooldown > 0.0f) return;
        npc.ai_phase = kFlies;
        if (const i32 next = path_corner_after(npc); next >= 0) npc.prey_id = next;
    }

    const PathNode& corner = path_nodes_[static_cast<std::size_t>(npc.prey_id)];
    const Vec3 d = math::sub(corner.origin, model_origin(npc));
    const f32 dist = std::max(1.0f, math::length(d));
    const f32 arrives_with = std::min(corner.speed, kOspreySpeed);
    fly_aircraft(npc, scaled(d, std::min(kOspreySpeed, std::max(arrives_with, dist * 0.8f)) / dist), f);
    if (length_xy(npc.velocity) > 32.0f) {
        npc.yaw_radians = turned_to(npc.yaw_radians, std::atan2(npc.velocity.y, npc.velocity.x), 1.0f * f.dt);
    }
    if (dist > std::max(32.0f, arrives_with * 0.4f)) return;

    if (corner.speed <= 0.0f) {
        const auto dead = dead_soldiers();
        for (std::size_t i = 0; i < dead.size(); ++i) let_down_soldier(*dead[i], npc, i);
        if (!dead.empty()) {
            npc.ai_phase = kDropsSoldiers;
            npc.special_cooldown = kRopeSeconds;
            return;
        }
    }
    const bool needed = !dead_soldiers().empty();
    for (std::size_t i = 0; i < path_nodes_.size(); ++i) { // Past the way down when nobody is missing
        const i32 next = path_corner_after(npc);
        if (next < 0) return;
        npc.prey_id = next;
        if (needed || speed_at(next) >= kOspreyCruise) return;
    }
}

// A soldier who died makes room for the next one, so the number of NPCs stays the same.
void WorldSimulation::let_down_soldier(NpcEntity& soldier, const NpcEntity& osprey, std::size_t seat) {
    const f32 along = seat < 2 ? 100.0f : -100.0f;
    const f32 side = seat % 2 == 0 ? 40.0f : -40.0f;
    const Vec3 ahead{std::cos(osprey.yaw_radians), std::sin(osprey.yaw_radians), 0.0f};
    soldier.origin_goldsrc = {osprey.origin_goldsrc.x + ahead.x * along - ahead.y * side, osprey.origin_goldsrc.y + ahead.y * along + ahead.x * side,
                              osprey.origin_goldsrc.z - soldier.height - 8.0f};
    soldier.yaw_radians = osprey.yaw_radians;
    soldier.alive = true;
    soldier.visible = true;
    soldier.health = soldier.max_health;
    soldier.state = NpcState::Idle;
    soldier.anim_time = 0.0f;
    soldier.active_sequence_name.clear();
    soldier.target.clear(); // That one died already
    soldier.killtarget.clear();
    soldier.trigger_target.clear();
    soldier.ai_flags = 0;
    soldier.enemy_id = -1;
    soldier.way.clear();
    soldier.on_rope = true;
    soldier.reach = osprey.origin_goldsrc.z;
}

void WorldSimulation::step_rope(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    const Vec3 at = npc.origin_goldsrc;
    push_beam_fx({at.x, at.y, npc.reach}, {at.x, at.y, at.z + npc.height}, 0.05f, 60, 60, 60);
    Vec3 to{at.x, at.y, at.z - kRopeSpeed * f.dt};
    if (f.collision != nullptr) {
        const f32 half = npc_hull_half_height(1u);
        const auto tr = f.collision->trace_hull_ignoring({at.x, at.y, at.z + half}, {to.x, to.y, to.z + half}, 1u, npc_solid_id(npc));
        to.z = tr.end_pos.z - half;
        npc.on_rope = !tr.start_solid && !tr.all_solid && tr.fraction >= 1.0f;
    }
    if (npc_runs_into_player(npc, to, f)) return; // Waits above the player
    npc.origin_goldsrc = to;
}

bool WorldSimulation::is_aircraft(const NpcEntity& npc) noexcept { return npc.kind == NpcKind::Apache || npc.kind == NpcKind::Osprey; }

void WorldSimulation::explode_npc(NpcEntity& npc, f32 damage, f32 radius) {
    WorldFxEvent fx{};
    fx.kind = WorldFxKind::Explosion;
    fx.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc_middle(npc));
    fx.magnitude = damage;
    fx.radius = radius;
    fx.duration = 0.5f;
    fx_events_.push_back(fx);
}

void WorldSimulation::shoot_down(NpcEntity& npc) {
    explode_npc(npc, 0.0f, 0.0f);
    npc.ai_phase = kCrashes;
    if (npc.kind == NpcKind::Apache && (static_cast<i32>(get_kv_float(npc.spawn_keys, "spawnflags", 0.0f)) & kNoWreck) != 0) npc.visible = false;
}

// Spins down to the ground and blows up there
void WorldSimulation::step_crash(NpcEntity& npc, const NpcFrame& f) {
    if (!npc.visible || npc.ai_phase != kCrashes) return;
    npc.yaw_radians += 3.0f * f.dt;
    npc.velocity.z -= 400.0f * f.dt;
    const Vec3 from = npc_middle(npc);
    const Vec3 to = math::add(from, scaled(npc.velocity, f.dt));
    bool lands = npc.anim_time > 10.0f;
    if (f.collision != nullptr) {
        const auto tr = f.collision->trace_hull_ignoring(from, to, 0u, npc_solid_id(npc));
        lands = lands || tr.start_solid || tr.all_solid || tr.fraction < 1.0f;
    }
    npc.origin_goldsrc = math::add(npc.origin_goldsrc, math::sub(to, from));
    if (!lands) return;
    npc.visible = false;
    explode_npc(npc, 150.0f, 300.0f);
}

// ----------------------------------------------------------------------------------------------------------------
// Birds
// ----------------------------------------------------------------------------------------------------------------

// A flock is one entity with many birds. A real map gives us its keys in small letters. The first one leads, and the others keep their places around it.
void WorldSimulation::load_flock(const formats::BspEntityData& ent) {
    NpcEntity bird{};
    if (!parse_vec3(get_kv_str(ent.kv, "origin"), bird.origin_goldsrc)) return;
    const int size = std::clamp(static_cast<int>(get_kv_float(ent.kv, "iflocksize", get_kv_float(ent.kv, "iFlockSize", 1.0f))), 1, 32);
    const f32 radius = std::clamp(get_kv_float(ent.kv, "flflockradius", get_kv_float(ent.kv, "flFlockRadius", 128.0f)), 16.0f, 1024.0f);
    bird.classname = "monster_flyer";
    bird.model_path = "models/aflock.mdl";
    bird.active_sequence_name = "fly";
    bird.kind = NpcKind::Bird;
    bird.airborne = true;
    bird.solid = false;
    bird.invulnerable = true;
    bird.radius = 5.0f;
    bird.height = 4.0f;
    bird.move_speed = kBirdSpeed;
    bird.health = bird.max_health = 1.0f;
    bird.spawn_origin_goldsrc = bird.origin_goldsrc;
    const i32 leader = 10000 + static_cast<i32>(npcs_.size());
    for (int i = 0; i < size; ++i) {
        const f32 a = 2.4f * static_cast<f32>(i); // Never two at the same angle
        const f32 r = radius * std::sqrt(static_cast<f32>(i) / static_cast<f32>(size));
        bird.id = leader + i;
        bird.prey_id = leader;
        bird.aim_goldsrc = {std::cos(a) * r, std::sin(a) * r, 12.0f * std::sin(a * 1.7f)}; // Its place in the flock
        bird.origin_goldsrc = math::add(bird.spawn_origin_goldsrc, bird.aim_goldsrc);
        bird.anim_time = 0.13f * static_cast<f32>(i);
        npcs_.push_back(bird);
    }
}

void WorldSimulation::step_bird(NpcEntity& npc, const NpcFrame& f) {
    npc.moving = true;
    Vec3 step{};
    if (npc.prey_id == npc.id) {
        // Leads in wide curves, back when it is too far away, and away from walls
        const Vec3 home = math::sub(npc.spawn_origin_goldsrc, npc.origin_goldsrc);
        const Vec3 ahead{std::cos(npc.yaw_radians), std::sin(npc.yaw_radians), 0.0f};
        const Vec3 at = npc_middle(npc);
        const bool wall = f.collision != nullptr && f.collision->trace_hull_ignoring(at, math::add(at, scaled(ahead, 200.0f)), 0u, npc_solid_id(npc)).fraction < 1.0f;
        if (wall) npc.yaw_radians += 2.5f * f.dt;
        else if (length_xy(home) > kFlockRange) npc.yaw_radians = turned_to(npc.yaw_radians, std::atan2(home.y, home.x), 1.0f * f.dt);
        else npc.yaw_radians += 0.35f * std::sin(npc.anim_time * 0.4f) * f.dt;
        step = {ahead.x * npc.move_speed, ahead.y * npc.move_speed, std::clamp(home.z, -20.0f, 20.0f)};
    } else {
        const auto leader = std::find_if(npcs_.begin(), npcs_.end(), [&](const NpcEntity& n) { return n.id == npc.prey_id; });
        if (leader == npcs_.end()) return;
        const Vec3 d = math::sub(math::add(leader->origin_goldsrc, npc.aim_goldsrc), npc.origin_goldsrc);
        const f32 dist = math::length(d);
        npc.yaw_radians = turned_to(npc.yaw_radians, leader->yaw_radians, 1.5f * f.dt);
        if (dist < 0.5f) return;
        step = scaled(d, std::min(npc.move_speed * 1.5f, dist * 4.0f) / dist);
    }
    fly_npc(npc, scaled(step, f.dt), f);
}

} // namespace gsr::world

// The soldiers of the campaign: they shoot in bursts, reload, kick, throw grenades, look for cover, and work together in squads.
// Also here: what soldiers and guards leave behind when they die.

#include "gsr/world/cs_spread.hpp"
#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <istream>
#include <iterator>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

namespace {

using Task = SoldierMind::Task;

// What the key `weapons` of the map says
constexpr i32 kHandGrenades = 2;
constexpr i32 kLauncher = 4;
constexpr i32 kShotgun = 8;
constexpr i32 kStandardWeapons = 1 | kHandGrenades;

// Spawnflags
constexpr i32 kSilent = 2;
constexpr i32 kLeader = 32;
constexpr i32 kDropsNothing = 1024;

// The parts of models/hgrunt.mdl: 4 heads, and for each of them a gun, a shotgun or empty hands
constexpr i32 kHeads = 4;
constexpr i32 kHeadLeader = 1;
constexpr i32 kHeadShotgun = 2;
constexpr i32 kHeadLauncher = 3;

constexpr std::size_t kShootersAtOnce = 2; // Of one squad, at the same enemy
constexpr f32 kEyeHeight = 60.0f;
constexpr f32 kBulletDamage = 4.0f;
constexpr f32 kBulletSpread = 0.0872f;
constexpr f32 kPelletDamage = 5.0f;
constexpr f32 kPelletSpread = 0.1305f;
constexpr int kPellets = 5;
constexpr f32 kBulletRange = 2048.0f;
constexpr f32 kShootRange = 1536.0f;
constexpr f32 kShotgunRange = 768.0f;
constexpr f32 kKickRange = 64.0f;
constexpr f32 kKickDamage = 10.0f;
constexpr f32 kGrenadeClosest = 256.0f; // Closer than this it would hurt the soldier too
constexpr f32 kGrenadeFarthest = 1024.0f;
constexpr f32 kGrenadePause = 6.0f;     // For the whole squad
constexpr f32 kMemorySeconds = 12.0f;
constexpr f32 kCoverDistance = 600.0f;
constexpr f32 kPlaceReached = 20.0f;
constexpr f32 kPersonalSpace = 48.0f;

// How long the animations of the model take, and when something happens in them
constexpr f32 kBurstSeconds = 0.6f;
constexpr f32 kPumpSeconds = 1.0f;
constexpr f32 kReloadSeconds = 1.75f;
constexpr f32 kMagazineInAt = 1.17f;
constexpr f32 kThrowSeconds = 1.83f;
constexpr f32 kLetsGoAt = 1.2f;
constexpr f32 kLaunchSeconds = 1.5f;
constexpr f32 kLaunchAt = 0.53f;
constexpr f32 kKickSeconds = 0.89f;
constexpr f32 kKickLandsAt = 0.4f;
constexpr f32 kSignalSeconds = 0.67f;

i32 flags_of(const NpcEntity& npc) { return static_cast<i32>(get_kv_float(npc.spawn_keys, "spawnflags", 0.0f)); }

i32 weapons_of(const NpcEntity& npc) {
    const i32 weapons = static_cast<i32>(get_kv_float(npc.spawn_keys, "weapons", 0.0f));
    return weapons != 0 ? weapons : kStandardWeapons;
}

bool has(const NpcEntity& npc, i32 weapon) { return (weapons_of(npc) & weapon) != 0; }
i32 full_magazine(const NpcEntity& npc) { return has(npc, kShotgun) ? 8 : 36; }

Vec3 eye_of(const NpcEntity& npc) noexcept { return {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + kEyeHeight}; }

f32 distance_xy(Vec3 a, Vec3 b) noexcept { return std::hypot(a.x - b.x, a.y - b.y); }

void begin(NpcEntity& npc, Task task) {
    npc.soldier.task = task;
    npc.soldier.elapsed = 0.0f;
    npc.soldier.done = 0;
}

} // namespace

// ----------------------------------------------------------------------------------------------------------------
// Setting up
// ----------------------------------------------------------------------------------------------------------------

void sim_detail::set_up_soldier(NpcEntity& npc) {
    npc.is_soldier = true;
    npc.view_cone = 0.2f;
    npc.aggro_range = 2048.0f;
    npc.attack_range = has(npc, kShotgun) ? kShotgunRange : kShootRange;
    npc.soldier.rounds = full_magazine(npc);
    const i32 head = (flags_of(npc) & kLeader) != 0 ? kHeadLeader : has(npc, kShotgun) ? kHeadShotgun : has(npc, kLauncher) ? kHeadLauncher : 0;
    npc.body = head + (has(npc, kShotgun) ? kHeads : 0);
}

f32 WorldSimulation::npc_random() noexcept {
    npc_rng_ = npc_rng_ * 1664525u + 1013904223u;
    return static_cast<f32>(npc_rng_ >> 8) / 16777216.0f;
}

// ----------------------------------------------------------------------------------------------------------------
// The squad
// ----------------------------------------------------------------------------------------------------------------

bool WorldSimulation::is_squad_mate(const NpcEntity& npc, const NpcEntity& other) noexcept {
    if (&npc == &other || !other.is_soldier || !other.alive || !other.visible) return false;
    const auto name = npc.spawn_keys.find("netname");
    const auto other_name = other.spawn_keys.find("netname");
    return name != npc.spawn_keys.end() && other_name != other.spawn_keys.end() && !name->second.empty() && name->second == other_name->second;
}

// Everybody in the squad learns where the enemy is.
void WorldSimulation::alarm_squad(const NpcEntity& npc) {
    for (auto& mate : npcs_) {
        if (!is_squad_mate(npc, mate) || mate.enemy_id >= 0 || (mate.ai_flags & (kNpcPrisoner | kNpcWaitForScript)) != 0) continue;
        mate.enemy_id = npc.enemy_id;
        mate.enemy_last_seen = npc.enemy_last_seen;
        mate.enemy_memory = kMemorySeconds;
    }
}

// One of the sentences HG_<about>0, HG_<about>1 and so on. Only one soldier talks at a time.
void WorldSimulation::soldier_says(const NpcEntity& npc, const char* about, f32 chance) {
    if (soldier_talk_wait_ > 0.0f || (flags_of(npc) & kSilent) != 0 || npc_random() > chance) return;
    soldier_talk_wait_ = 1.5f + npc_random();
    SentenceEvent said{};
    said.sentence = std::string("HG_") + about;
    said.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(eye_of(npc));
    said.one_of_group = true;
    sentence_events_.push_back(std::move(said));
}

// ----------------------------------------------------------------------------------------------------------------
// Places
// ----------------------------------------------------------------------------------------------------------------

// A place nearby that the enemy cannot see, or one from where the soldier sees the enemy.
bool WorldSimulation::find_soldier_place(const NpcEntity& npc, Vec3 enemy_eye, bool hidden, const NpcFrame& f, Vec3& out) {
    if (f.collision == nullptr) return false;
    const Vec3 from = npc.origin_goldsrc;
    const auto is_good = [&](Vec3 place) {
        for (const auto& other : npcs_) {
            if (&other == &npc || !other.alive || !other.is_soldier) continue;
            const bool goes = other.soldier.task == Task::Hide || other.soldier.task == Task::Move;
            if (distance_xy(goes ? other.soldier.place : other.origin_goldsrc, place) < kPersonalSpace) return false;
        }
        if (hidden && math::length(math::sub(place, enemy_eye)) < 128.0f) return false;
        const Vec3 eye{place.x, place.y, place.z + (hidden ? 48.0f : kEyeHeight)};
        return is_free_view(enemy_eye, eye, npc_solid_id(npc), f) != hidden && can_walk_straight(npc, from, place, f);
    };
    const f32 dx = enemy_eye.x - from.x, dy = enemy_eye.y - from.y;
    const f32 length = std::max(1.0f, std::hypot(dx, dy));
    const f32 first_side = npc_random() < 0.5f ? 1.0f : -1.0f;
    for (const f32 steps : {64.0f, 112.0f, 160.0f, 208.0f}) {
        for (const f32 side : {first_side, -first_side}) {
            const Vec3 place{from.x - dy / length * steps * side, from.y + dx / length * steps * side, from.z};
            if (!is_good(place)) continue;
            out = place;
            return true;
        }
    }
    std::vector<std::pair<f32, std::size_t>> near;
    for (std::size_t i = 0; i < walk_nodes_.size(); ++i) {
        const f32 distance = math::length(math::sub(walk_floor(i, f), from));
        if (distance > 32.0f && distance <= kCoverDistance) near.emplace_back(distance, i);
    }
    std::sort(near.begin(), near.end());
    if (near.size() > 12) near.resize(12);
    for (const auto& [distance, i] : near) {
        if (!is_good(walk_nodes_[i].at)) continue;
        out = walk_nodes_[i].at;
        return true;
    }
    return false;
}

// Away from a grenade: as far as possible, and best around a corner.
bool WorldSimulation::find_way_out(const NpcEntity& npc, Vec3 danger, const NpcFrame& f, Vec3& out) {
    if (find_soldier_place(npc, {danger.x, danger.y, danger.z + 16.0f}, true, f, out)) return true;
    f32 best = distance_xy(npc.origin_goldsrc, danger) + 32.0f;
    bool found = false;
    for (int i = 0; i < 8; ++i) {
        const f32 angle = static_cast<f32>(i) * math::kPi / 4.0f;
        const Vec3 place{npc.origin_goldsrc.x + std::cos(angle) * 240.0f, npc.origin_goldsrc.y + std::sin(angle) * 240.0f, npc.origin_goldsrc.z};
        const f32 distance = distance_xy(place, danger);
        if (distance <= best || (f.collision != nullptr && !can_walk_straight(npc, npc.origin_goldsrc, place, f))) continue;
        best = distance;
        out = place;
        found = true;
    }
    return found;
}

// ----------------------------------------------------------------------------------------------------------------
// Weapons
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::report_danger(Vec3 pos_goldsrc, f32 radius) { dangers_.push_back({pos_goldsrc, radius, 0.0f}); }
std::vector<NpcBulletEvent> WorldSimulation::take_npc_bullets() { return std::exchange(npc_bullets_, {}); }
std::vector<NpcGrenadeEvent> WorldSimulation::take_npc_grenades() { return std::exchange(npc_grenades_, {}); }

// Would a shot hit a friend first?
bool WorldSimulation::friend_in_the_way(const NpcEntity& npc, Vec3 target) const noexcept {
    const Vec3 eye = eye_of(npc);
    return std::any_of(npcs_.begin(), npcs_.end(), [&](const NpcEntity& other) {
        if (&other == &npc || !other.alive || !other.visible || are_enemies(npc, other)) return false;
        const f32 r = npc_solid_radius(other) + 4.0f;
        const Vec3 at = other.origin_goldsrc;
        f32 t = 0.0f;
        return segment_intersects_aabb(eye, target, {at.x - r, at.y - r, at.z}, {at.x + r, at.y + r, at.z + npc_solid_height(other)}, t);
    });
}

// Bullets fly where the gun points, more or less. They hit the first thing in their way.
void WorldSimulation::shoot_bullets(const NpcEntity& npc, Vec3 target, int count, f32 spread, f32 damage, const NpcFrame& f) {
    const Vec3 eye = eye_of(npc);
    const Vec3 look = math::normalize(math::sub(target, eye));
    const Vec3 right = math::normalize({look.y, -look.x, 0.0f});
    const Vec3 up = math::cross(right, look);
    for (int i = 0; i < count; ++i) {
        const Vec2 offset = next_bullet_offset(npc_rng_);
        const Vec3 dir = math::normalize(math::add(look, math::add(scaled(right, offset.x * spread), scaled(up, offset.y * spread))));
        NpcBulletEvent bullet{};
        bullet.from_goldsrc = math::add(math::add(eye, scaled(look, 24.0f)), {right.x * 6.0f, right.y * 6.0f, -6.0f});
        bullet.to_goldsrc = math::add(eye, scaled(dir, kBulletRange));
        bullet.first = i == 0;
        f32 reached = 1.0f;
        i32 hit_npc = -1;
        if (f.collision != nullptr) {
            const auto tr = f.collision->trace_hull_ignoring(eye, bullet.to_goldsrc, 0u, npc_solid_id(npc));
            reached = tr.fraction;
            if (tr.fraction < 1.0f && !tr.start_solid) {
                bullet.normal_goldsrc = tr.plane_normal;
                if (tr.hit_entity_id <= npc_solid_id(10000)) hit_npc = npc_solid_id(tr.hit_entity_id);
                else bullet.hit = is_entity_moving(tr.hit_entity_id) ? NpcBulletEvent::Hit::Mover : NpcBulletEvent::Hit::Wall;
            }
        }
        f32 at_player = 1.0f;
        const bool meets_player = player_health_ > 0.0f && segment_intersects_aabb(eye, bullet.to_goldsrc, f.player_min, f.player_max, at_player);
        if (meets_player && at_player < reached) {
            reached = at_player;
            bullet.hit = NpcBulletEvent::Hit::Player;
            damage_events_.push_back({damage, false});
        } else if (hit_npc >= 0) {
            const auto victim = std::find_if(npcs_.begin(), npcs_.end(), [&](const NpcEntity& other) { return other.id == hit_npc; });
            if (victim != npcs_.end() && are_enemies(npc, *victim)) {
                bullet.hit = NpcBulletEvent::Hit::Body;
                (void)damage_npc(hit_npc, damage, npc.id);
            }
        }
        bullet.to_goldsrc = math::add(eye, scaled(math::sub(bullet.to_goldsrc, eye), reached));
        npc_bullets_.push_back(bullet);
    }
    report_noise(npc.origin_goldsrc, 512.0f);
}

// How fast a grenade has to leave the hand to come down at the target. False when something is in its way, or a friend stands there.
bool WorldSimulation::aim_grenade(const NpcEntity& npc, Vec3 target, bool launched, const NpcFrame& f, Vec3& velocity) const {
    const Vec3 from = eye_of(npc);
    const f32 distance = distance_xy(target, from);
    if (distance < kGrenadeClosest || distance > kGrenadeFarthest) return false;
    for (const auto& other : npcs_) {
        if (other.alive && other.visible && !are_enemies(npc, other) && math::length(math::sub(other.origin_goldsrc, target)) < kGrenadeClosest) return false;
    }
    const f32 gravity = projectile_gravity(launched ? ProjectileKind::Mp5Grenade : ProjectileKind::HandGrenade);
    const f32 seconds = std::clamp(distance / (launched ? 800.0f : 500.0f), 0.6f, 1.8f);
    const Vec3 d = math::sub(target, from);
    velocity = {d.x / seconds, d.y / seconds, d.z / seconds + gravity * seconds * 0.5f};
    if (f.collision == nullptr) return true;
    constexpr int kParts = 10;
    Vec3 at = from;
    for (int i = 1; i <= kParts; ++i) {
        const f32 t = seconds * static_cast<f32>(i) / static_cast<f32>(kParts);
        const Vec3 next{from.x + velocity.x * t, from.y + velocity.y * t, from.z + velocity.z * t - gravity * t * t * 0.5f};
        const auto tr = f.collision->trace_hull_ignoring(at, next, 0u, npc_solid_id(npc));
        if (tr.fraction < 1.0f) return math::length(math::sub(tr.end_pos, target)) < 96.0f;
        at = next;
    }
    return true;
}

// ----------------------------------------------------------------------------------------------------------------
// Thinking
// ----------------------------------------------------------------------------------------------------------------

// Goes on with what he has begun. Returns false when it is over.
bool WorldSimulation::go_on_with_task(NpcEntity& npc, const NpcEnemy& enemy, const NpcFrame& f) {
    auto& mind = npc.soldier;
    const auto once = [&](int step, f32 at) { // True a single time, when that moment comes
        if (mind.done != step || mind.elapsed < at) return false;
        ++mind.done;
        return true;
    };
    const auto face_enemy = [&] {
        npc.yaw_radians = std::atan2(npc.enemy_last_seen.y - npc.origin_goldsrc.y, npc.enemy_last_seen.x - npc.origin_goldsrc.x);
    };
    switch (mind.task) {
        case Task::None: return false;
        case Task::Shoot: {
            npc.state = NpcState::Attack;
            face_enemy();
            const bool shotgun = has(npc, kShotgun);
            const int shots = shotgun ? 1 : 3;
            while (mind.done < shots && mind.rounds > 0 && mind.elapsed >= 0.1f * static_cast<f32>(mind.done)) {
                if (mind.done == 0) play_npc_sound(npc, shotgun ? "weapons/sbarrel1.wav" : npc.sound_attack, 1.0f);
                shoot_bullets(npc, enemy.pos, shotgun ? kPellets : 1, shotgun ? kPelletSpread : kBulletSpread, shotgun ? kPelletDamage : kBulletDamage, f);
                ++mind.done;
                --mind.rounds;
            }
            if (mind.elapsed < (shotgun ? kPumpSeconds : kBurstSeconds)) return true;
            if (--mind.bursts > 0 && npc.sees_enemy && mind.rounds > 0 && !mind.was_hurt) {
                begin(npc, Task::Shoot);
                return true;
            }
            mind.pause = 0.3f + 0.6f * npc_random();
            break;
        }
        case Task::Reload:
            mind.crouches = false;
            if (once(0, 0.0f)) play_npc_sound(npc, "hgrunt/gr_reload1.wav", 0.9f);
            if (once(1, kMagazineInAt)) mind.rounds = full_magazine(npc);
            if (mind.elapsed < kReloadSeconds) return true;
            break;
        case Task::Throw:
        case Task::Launch: {
            const bool launched = mind.task == Task::Launch;
            face_enemy();
            if (once(0, launched ? kLaunchAt : kLetsGoAt)) {
                npc_grenades_.push_back({math::add(eye_of(npc), scaled(math::normalize(mind.throw_velocity), 20.0f)), mind.throw_velocity, 3.5f, launched});
                if (launched) play_npc_sound(npc, "weapons/glauncher.wav", 0.9f);
            }
            if (mind.elapsed < (launched ? kLaunchSeconds : kThrowSeconds)) return true;
            break;
        }
        case Task::Kick:
            face_enemy();
            if (once(0, kKickLandsAt)) {
                const bool lands = npc.sees_enemy && math::length(math::sub(enemy.pos, npc_middle(npc))) <= kKickRange + enemy.radius;
                play_npc_sound(npc, lands ? "zombie/claw_strike1.wav" : "zombie/claw_miss2.wav", 0.8f);
                if (lands) hurt_npc_enemy(npc, kKickDamage);
            }
            if (mind.elapsed < kKickSeconds) return true;
            break;
        case Task::Signal:
            face_enemy();
            if (mind.elapsed < kSignalSeconds) return true;
            break;
        case Task::Move:
        case Task::Hide:
        case Task::Flee: {
            const f32 left = distance_xy(mind.place, npc.origin_goldsrc);
            const bool stands_still = math::length(math::sub(npc.origin_goldsrc, mind.was_at)) < 8.0f;
            if (!stands_still) {
                mind.was_at = npc.origin_goldsrc;
                mind.moved_at = mind.elapsed;
            }
            const bool gets_on = mind.elapsed < 8.0f && mind.elapsed - mind.moved_at < 1.0f;
            // Somebody on his way to the enemy stops as soon as he sees him
            const bool found = mind.task == Task::Move && mind.to_enemy && npc.sees_enemy && math::length(math::sub(enemy.pos, npc.origin_goldsrc)) < npc.attack_range;
            if (left > kPlaceReached && gets_on && !found) {
                npc.state = NpcState::Chase;
                npc.running = true;
                walk_npc(npc, mind.place, std::min(npc_speed(npc, true) * f.dt, left), f);
                return true;
            }
            if (mind.task == Task::Move && mind.to_enemy && left <= kPlaceReached && !npc.sees_enemy) npc.enemy_memory = std::min(npc.enemy_memory, 1.5f);
            if (mind.task == Task::Hide) {
                if (left <= kPlaceReached * 2.0f) mind.stays = 1.0f + 1.5f * npc_random();
                face_enemy();
                if (mind.rounds < full_magazine(npc) / 2) {
                    begin(npc, Task::Reload);
                    return true;
                }
            }
            break;
        }
    }
    begin(npc, Task::None);
    return false;
}

// What to do next, with an enemy around.
void WorldSimulation::choose_task(NpcEntity& npc, const NpcEnemy& enemy, const NpcFrame& f) {
    auto& mind = npc.soldier;
    const auto run_to = [&](Task task, Vec3 place, bool to_enemy) {
        mind.place = place;
        mind.to_enemy = to_enemy;
        mind.was_at = npc.origin_goldsrc;
        mind.moved_at = 0.0f;
        mind.stays = 0.0f;
        begin(npc, task);
    };
    const Vec3 enemy_eye{npc.enemy_last_seen.x, npc.enemy_last_seen.y, npc.enemy_last_seen.z + 24.0f};
    const f32 distance = math::length(math::sub(npc.enemy_last_seen, npc_middle(npc)));
    const bool was_hurt = std::exchange(mind.was_hurt, false);
    npc.yaw_radians = std::atan2(npc.enemy_last_seen.y - npc.origin_goldsrc.y, npc.enemy_last_seen.x - npc.origin_goldsrc.x);

    if (npc.sees_enemy && distance <= kKickRange) return begin(npc, Task::Kick);
    Vec3 place{};
    const bool needs_cover = mind.rounds <= 0 || (was_hurt && npc_random() < 0.5f);
    if (needs_cover && mind.cover_wait <= 0.0f) {
        mind.cover_wait = 4.0f;
        if (find_soldier_place(npc, enemy_eye, true, f, place)) {
            soldier_says(npc, "COVER", 0.7f);
            return run_to(Task::Hide, place, false);
        }
    }
    if (mind.rounds <= 0) return begin(npc, Task::Reload);

    // A grenade for somebody who hides, and sometimes for somebody who does not
    if (soldier_grenade_wait_ <= 0.0f && mind.grenade_wait <= 0.0f && has(npc, kHandGrenades | kLauncher)) {
        mind.grenade_wait = 1.0f;
        const bool launched = has(npc, kLauncher);
        const bool hides = !npc.sees_enemy && npc.enemy_memory < kMemorySeconds - 1.0f;
        const Vec3 feet{npc.enemy_last_seen.x, npc.enemy_last_seen.y, npc.enemy_last_seen.z - 24.0f};
        if ((hides || npc_random() < 0.15f) && aim_grenade(npc, feet, launched, f, mind.throw_velocity)) {
            soldier_grenade_wait_ = kGrenadePause;
            soldier_says(npc, "THROW", 1.0f);
            return begin(npc, launched ? Task::Launch : Task::Throw);
        }
    }
    if (mind.pause > 0.0f) return;
    if (npc.sees_enemy && distance <= npc.attack_range) {
        mind.stays = 0.0f;
        const auto shoots_too = std::count_if(npcs_.begin(), npcs_.end(), [&](const NpcEntity& mate) {
            return is_squad_mate(npc, mate) && mate.enemy_id == npc.enemy_id && mate.soldier.task == Task::Shoot;
        });
        const bool waits = static_cast<std::size_t>(shoots_too) >= kShootersAtOnce;
        const bool blocked = friend_in_the_way(npc, enemy.pos);
        mind.crouches = !waits && !blocked && distance > 384.0f && npc_random() < 0.4f;
        if ((waits || blocked || npc_random() < 0.25f) && find_soldier_place(npc, enemy_eye, false, f, place)) return run_to(Task::Move, place, false);
        if (waits || blocked) {
            mind.crouches = waits;
            mind.pause = 0.5f;
            return;
        }
        mind.bursts = 1 + static_cast<i32>(npc_random() * 3.0f);
        return begin(npc, Task::Shoot);
    }
    if (mind.stays > 0.0f) { // In cover
        mind.crouches = true;
        return;
    }
    if (!npc.sees_enemy && npc.enemy_memory > kMemorySeconds - 0.7f) return; // He may be back in a moment
    soldier_says(npc, "CHARGE", 0.5f);
    run_to(Task::Move, feet_below(npc.enemy_last_seen), true);
}

void WorldSimulation::step_soldier(NpcEntity& npc, const NpcFrame& f) {
    auto& mind = npc.soldier;
    npc.state = NpcState::Idle;
    mind.elapsed += f.dt;
    for (f32* timer : {&mind.pause, &mind.grenade_wait, &mind.cover_wait, &mind.stays}) *timer = std::max(0.0f, *timer - f.dt);
    look_for_enemy(npc, f);

    for (const auto& danger : dangers_) {
        const bool flees = mind.task == Task::Flee;
        if (flees || math::length(math::sub(npc_middle(npc), danger.pos)) > danger.radius) continue;
        if (!find_way_out(npc, danger.pos, f, mind.place)) continue;
        soldier_says(npc, "GREN", 1.0f);
        mind.was_at = npc.origin_goldsrc;
        mind.moved_at = 0.0f;
        begin(npc, Task::Flee);
    }

    NpcEnemy enemy{};
    if (npc.enemy_id >= 0 && !find_npc_enemy(npc.enemy_id, f, enemy)) {
        soldier_says(npc, "TAUNT", 0.6f); // He is dead
        npc.enemy_id = -1;
    }
    if (npc.enemy_id >= 0 && npc.sees_enemy) {
        npc.enemy_last_seen = enemy.pos;
        npc.enemy_memory = kMemorySeconds;
    } else if (npc.enemy_id >= 0) {
        npc.enemy_memory -= f.dt;
        if (npc.enemy_memory <= 0.0f) {
            npc.enemy_id = -1;
            soldier_says(npc, "CLEAR", 0.8f);
        }
    }
    if (npc.enemy_id < 0) {
        npc.sees_enemy = false;
        mind.alarmed = false;
        mind.crouches = false;
        mind.was_hurt = false;
        npc.enemy_last_seen = math::add(npc_middle(npc), {std::cos(npc.yaw_radians) * 64.0f, std::sin(npc.yaw_radians) * 64.0f, 0.0f});
        const bool goes_on = (mind.task == Task::Reload || mind.task == Task::Flee) && go_on_with_task(npc, enemy, f);
        if (goes_on) return;
        begin(npc, mind.rounds < full_magazine(npc) / 2 ? Task::Reload : Task::None);
        if (math::length(math::sub(f.player, npc.origin_goldsrc)) < 1024.0f && npc.ai_flags == 0) chat(npc, f.dt);
        return;
    }
    if (!mind.alarmed) { // He needs a moment
        mind.alarmed = true;
        mind.pause = std::max(mind.pause, 0.35f + 0.35f * npc_random());
        const bool is_first = std::none_of(npcs_.begin(), npcs_.end(), [&](const NpcEntity& mate) { return is_squad_mate(npc, mate) && mate.soldier.alarmed; });
        if (is_first) {
            soldier_says(npc, npc.enemy_id == kNpcEnemyPlayer ? "ALERT" : "MONST", 1.0f);
            if ((flags_of(npc) & kLeader) != 0) begin(npc, Task::Signal);
        }
        alarm_squad(npc);
    }
    if (!go_on_with_task(npc, enemy, f)) choose_task(npc, enemy, f);
}

// Nothing happens: now and then somebody says something, and a mate answers.
void WorldSimulation::chat(NpcEntity& npc, f32 dt) {
    auto& wait = npc.soldier.chat_wait;
    if (wait < 0.0f) wait = 5.0f + 40.0f * npc_random();
    wait -= dt;
    if (wait > 0.0f) return;
    wait = -1.0f;
    if (npc.soldier.answers) {
        npc.soldier.answers = false;
        return soldier_says(npc, "ANSWER", 1.0f);
    }
    const f32 what = npc_random();
    if (what < 0.5f) return soldier_says(npc, "IDLE", 1.0f);
    soldier_says(npc, what < 0.75f ? "QUEST" : "CHECK", 1.0f);
    for (auto& mate : npcs_) {
        if (!is_squad_mate(npc, mate) || mate.enemy_id >= 0) continue;
        mate.soldier.answers = true;
        mate.soldier.chat_wait = 3.0f;
        return;
    }
}

// ----------------------------------------------------------------------------------------------------------------
// What the dead leave behind
// ----------------------------------------------------------------------------------------------------------------

// Like the items in crates, the weapons are there from the start, and nobody can see them until their owner dies.
void WorldSimulation::prepare_dropped_weapons() {
    for (const auto& npc : npcs_) {
        std::vector<const char*> items;
        if (npc.is_soldier && (flags_of(npc) & kDropsNothing) == 0) {
            items.push_back(has(npc, kShotgun) ? "weapon_shotgun" : "weapon_9mmar");
            if (has(npc, kLauncher)) items.push_back("ammo_argrenades");
        } else if (npc.classname == "monster_barney") {
            items.push_back("weapon_9mmhandgun");
        }
        for (const char* name : items) {
            PickupEvent what{};
            if (!try_map_pickup_classname(name, what)) continue;
            PickupItem item{};
            item.kind = what.kind;
            item.weapon = what.weapon;
            item.amount = what.amount;
            item.origin_goldsrc = npc.origin_goldsrc;
            item.respawn_timer = kPickupTaken;
            item.crate_id = npc_solid_id(npc);
            item.in_crate = true;
            pickups_.push_back(std::move(item));
        }
    }
}

void WorldSimulation::drop_weapons(NpcEntity& npc) {
    constexpr i32 kEmptyHands = 2 * kHeads;
    if (npc.is_soldier) npc.body = npc.body % kHeads + kEmptyHands;
    f32 side = 0.0f;
    for (auto& item : pickups_) {
        if (item.crate_id != npc_solid_id(npc)) continue;
        // In front of him, or next to him when there is a wall
        move_pickup(item, {npc.origin_goldsrc.x + std::cos(npc.yaw_radians + side) * 8.0f, npc.origin_goldsrc.y + std::sin(npc.yaw_radians + side) * 8.0f,
                           npc.origin_goldsrc.z + 24.0f});
        item.in_crate = false;
        item.falling = true;
        item.respawn_timer = 0.0f;
        item.hold = 0.3f;
        emit_pickup_slice(item, true);
        side += 2.0f;
    }
}

void WorldSimulation::serialize_dropped_weapons(std::ostream& out) const {
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        const auto& item = pickups_[i];
        if (item.crate_id > npc_solid_id(10000) || item.in_crate) continue;
        out << "dropped " << i << ' ' << item.origin_goldsrc.x << ' ' << item.origin_goldsrc.y << ' ' << item.origin_goldsrc.z << ' ' << item.respawn_timer << '\n';
    }
}

void WorldSimulation::deserialize_dropped_weapon_line(std::istream& in) {
    std::size_t index = 0;
    Vec3 at{};
    f32 taken = 0.0f;
    if (!(in >> index >> at.x >> at.y >> at.z >> taken) || index >= pickups_.size()) return;
    auto& item = pickups_[index];
    if (item.crate_id > npc_solid_id(10000) || !std::isfinite(at.x + at.y + at.z + taken)) return;
    move_pickup(item, at);
    item.in_crate = false;
    item.respawn_timer = std::max(0.0f, taken);
    emit_pickup_slice(item, item.respawn_timer <= 0.0f);
}

} // namespace gsr::world

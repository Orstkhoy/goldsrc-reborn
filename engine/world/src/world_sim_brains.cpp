// How the characters of the campaign see, hear, aim, decide and fight. They use the AI of the deathmatch bots (gsr_ai) for it.
// The soldiers have their own tasks on top of this, see world_sim_soldiers.cpp.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/ai/dm_arena_adapter.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

namespace {

constexpr f32 kPlayerViewCone = 0.5f; // Cosine of half the field of view
constexpr f32 kAllAround = 720.0f;
constexpr f32 kDegrees = 180.0f / math::kPi;
constexpr u8 kOwnSide = 1u;
constexpr u8 kOtherSide = 2u;
constexpr f32 kTurnsToLook = 0.45f;   // So much awareness makes somebody turn around
constexpr f32 kRecentPain = 1.5f;
constexpr f32 kPlaceReached = 20.0f;

// What kind of a fighter somebody is. The skill decides how fast it notices, turns and aims.
struct Nature {
    const char* classname;
    ai::BotDifficulty skill;
    ai::WeaponClass weapon;
    f32 aggression;
    f32 teamwork;
    bool careful; // Changes its place between attacks, and hides once when it is badly hurt
};

using Skill = ai::BotDifficulty;
using Weapon = ai::WeaponClass;
constexpr Nature kNatures[] = {
    {"monster_human_grunt",      Skill::Normal, Weapon::SmgRifle,  0.60f, 0.85f, true},
    {"monster_grunt_repel",      Skill::Normal, Weapon::SmgRifle,  0.60f, 0.85f, true},
    {"monster_human_assassin",   Skill::Expert, Weapon::Pistol,    0.75f, 0.60f, true},
    {"monster_barney",           Skill::Normal, Weapon::Pistol,    0.50f, 0.50f, false},
    {"monster_alien_slave",      Skill::Normal, Weapon::Pistol,    0.45f, 0.60f, true},
    {"monster_alien_grunt",      Skill::Normal, Weapon::SmgRifle,  0.80f, 0.50f, true},
    {"monster_alien_controller", Skill::Hard,   Weapon::Explosive, 0.60f, 0.40f, false},
    {"monster_nihilanth",        Skill::Hard,   Weapon::Explosive, 1.00f, 0.00f, false},
    {"monster_turret",           Skill::Hard,   Weapon::SmgRifle,  1.00f, 0.00f, false},
    {"monster_miniturret",       Skill::Hard,   Weapon::SmgRifle,  1.00f, 0.00f, false},
    {"monster_sentry",           Skill::Hard,   Weapon::SmgRifle,  1.00f, 0.00f, false},
    {"monster_zombie",           Skill::Normal,  Weapon::Melee,     1.00f, 0.00f, false},
    {"monster_gargantua",        Skill::Normal,  Weapon::Melee,     1.00f, 0.00f, false},
};
constexpr Nature kAnimal{"", Skill::Normal, Weapon::Melee, 0.80f, 0.30f, false};

const Nature& nature_of(const NpcEntity& npc) noexcept {
    const auto found = std::find_if(std::begin(kNatures), std::end(kNatures), [&](const Nature& n) { return npc.classname == n.classname; });
    return found != std::end(kNatures) ? *found : kAnimal;
}

// An attack of everybody but the soldiers
struct Strike {
    f32 windup = 0.35f;   // From the first move until it lands. Who gets away in that time is lucky
    f32 pause = 1.15f;
    f32 spread = -1.0f;   // 0 and more: a bullet
    f32 share = 1.0f;     // Of the damage
};

Strike strike_of(const NpcEntity& npc) noexcept {
    if (npc.kind == NpcKind::Turret) return {0.0f, 0.2f, 0.04f, 0.5f}; // A machine gun
    if (npc.classname == "monster_human_assassin") return {0.0f, 1.15f, 0.02f};
    if (npc.classname == "monster_alien_slave" || npc.classname == "monster_vortigaunt") return {0.8f, 1.15f};
    if (npc.classname == "monster_zombie" || npc.classname == "monster_gargantua" || npc.classname == "monster_houndeye") return {0.5f, 1.15f};
    return {};
}

// The map as the bot AI wants to see it. Characters do not block the view, but they stand in the way.
class NpcWorldView final : public ai::IAIWorldView {
public:
    NpcWorldView(const physics::BspCollisionWorld* collision, f32 now, i32 own_box) noexcept : collision_(collision), now_(now), own_box_(own_box) {}

    f32 time_seconds() const noexcept override { return now_; }

    ai::RayTraceResult trace_line(Vec3 start, Vec3 end, i32) const noexcept override {
        ai::RayTraceResult out{};
        out.end_pos_g = end;
        if (collision_ == nullptr) return out;
        Vec3 from = start;
        i32 ignored = own_box_;
        for (int i = 0; i < 4; ++i) {
            const auto tr = collision_->trace_hull_ignoring(from, end, 0u, ignored);
            const bool inside = tr.start_solid || tr.all_solid;
            if (!inside && tr.fraction >= 0.999f) return out;
            if (!inside && tr.hit_entity_id <= npc_solid_id(0)) { // Somebody, and not a wall
                ignored = tr.hit_entity_id;
                from = tr.end_pos;
                continue;
            }
            out.hit = true;
            out.start_solid = inside;
            out.end_pos_g = inside ? from : tr.end_pos;
            out.plane_normal_g = tr.plane_normal;
            out.hit_entity_id = tr.hit_entity_id;
            out.fraction = math::length(math::sub(out.end_pos_g, start)) / std::max(1.0f, math::length(math::sub(end, start)));
            return out;
        }
        out.hit = true;
        out.fraction = 0.0f;
        return out;
    }

    ai::RayTraceResult trace_hull(Vec3 start, Vec3 end, bool crouched) const noexcept override {
        ai::RayTraceResult out{};
        out.end_pos_g = end;
        if (collision_ == nullptr) return out;
        const auto tr = collision_->trace_hull_ignoring(start, end, crouched ? 3u : 1u, own_box_);
        out.hit = tr.all_solid || tr.start_solid || tr.fraction < 0.99f;
        out.start_solid = tr.start_solid;
        out.fraction = tr.fraction;
        out.end_pos_g = tr.end_pos;
        out.plane_normal_g = tr.plane_normal;
        out.hit_entity_id = tr.hit_entity_id;
        return out;
    }

    i32 count_walls_between(Vec3 a, Vec3 b) const noexcept override {
        const f32 length = math::length(math::sub(b, a));
        if (collision_ == nullptr || length < 8.0f) return 0;
        const Vec3 dir = scaled(math::sub(b, a), 1.0f / length);
        i32 walls = 0;
        f32 at = 0.0f;
        while (walls < 4 && at + 8.0f < length) {
            const auto tr = trace_line(math::add(a, scaled(dir, at)), b, -1);
            if (!tr.hit) break;
            ++walls;
            at = math::length(math::sub(tr.end_pos_g, a)) + 24.0f;
            for (int i = 0; i < 16 && at < length && trace_line(math::add(a, scaled(dir, at)), math::add(a, scaled(dir, at + 1.0f)), -1).start_solid; ++i) at += 16.0f;
        }
        return walls;
    }

    f32 sample_light_level(Vec3) const noexcept override { return 0.78f; }
    std::span<const ai::SmokeVolume> smoke_volumes() const noexcept override { return {}; }
    std::span<const ai::HazardVolume> hazard_volumes() const noexcept override { return {}; }

private:
    const physics::BspCollisionWorld* collision_;
    f32 now_;
    i32 own_box_;
};

// The decisions of the bots, with the choices that somebody with a gun and friends has
f32 always(const ai::UtilityContext&) noexcept { return 1.0f; }
f32 pain(const ai::UtilityContext& c) noexcept { return 1.0f - c.health_norm; }
f32 doubt(const ai::UtilityContext& c) noexcept { return 1.0f - c.confidence; }
f32 courage(const ai::UtilityContext& c) noexcept { return c.confidence; }
f32 temper(const ai::UtilityContext& c) noexcept { return c.aggression; }
f32 distance(const ai::UtilityContext& c) noexcept { return 1.0f - c.threat_proximity; }
f32 needs_cover(const ai::UtilityContext& c) noexcept { return c.weapon_need; }
f32 can_flank(const ai::UtilityContext& c) noexcept { return c.objective_urgency; }

std::span<const ai::UtilityActionDef> stances() noexcept {
    using Curve = ai::ResponseCurveType;
    const auto id = [](NpcStance s) { return static_cast<u16>(s); };
    static const std::array<ai::UtilityActionDef, 5> kStances = {{
        {id(NpcStance::Fight), "Fight", 0.55f, 0.6f, ai::InterruptBits::kLethalDamage, {{{&always, {}}}}, 1},
        {id(NpcStance::Press), "Press", 0.95f, 1.2f, ai::InterruptBits::kLethalDamage,
         {{{&courage, {Curve::Polynomial, 1.1f, 1.4f}}, {&temper, {Curve::Linear, 0.8f, 1.0f, 0.1f}}, {&distance, {Curve::Linear, 1.0f}}}}, 3},
        {id(NpcStance::TakeCover), "TakeCover", 1.25f, 0.8f, ai::InterruptBits::kNone, {{{&needs_cover, {Curve::Polynomial, 1.0f, 1.5f}}}}, 1},
        {id(NpcStance::Flank), "Flank", 1.0f, 2.0f, ai::InterruptBits::kLethalDamage,
         {{{&can_flank, {Curve::Step, 1.0f, 1.0f, 0.0f, 0.5f}}, {&temper, {Curve::Linear, 0.6f, 1.0f, 0.3f}}, {&courage, {Curve::Linear, 1.0f, 1.0f, 0.2f}}}}, 3},
        {id(NpcStance::Retreat), "Retreat", 1.35f, 2.0f, ai::InterruptBits::kNone,
         {{{&pain, {Curve::Polynomial, 2.2f, 1.5f, 0.0f, 0.4f}}, {&doubt, {Curve::Linear, 1.3f}}}}, 2},
    }};
    return kStances;
}

} // namespace

// ----------------------------------------------------------------------------------------------------------------
// Setting up
// ----------------------------------------------------------------------------------------------------------------

Vec3 sim_detail::npc_eye(const NpcEntity& npc) noexcept {
    return {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + (npc.is_soldier ? 60.0f : npc.height * 0.75f)};
}

NpcBrain& WorldSimulation::brain_of(const NpcEntity& npc) {
    const auto index = static_cast<std::size_t>(std::max(0, npc.id - 10000));
    if (brains_.size() <= index) brains_.resize(std::max(index + 1u, npcs_.size()));
    NpcBrain& brain = brains_[index];
    if (brain.ready) return brain;
    const Nature& nature = nature_of(npc);
    brain = {};
    brain.ready = true;
    brain.rng = static_cast<u32>(npc.id) * 2654435761u + 1u;
    brain.person = ai::generate_personality(nature.skill, brain.rng);
    brain.person.aggression = std::clamp(nature.aggression + (brain.person.aggression - 0.5f) * 0.3f, 0.0f, 1.0f); // Nobody is like the other
    brain.person.teamwork = nature.teamwork;
    brain.weapon = npc.is_soldier && npc.body / 4 == 1 ? ai::WeaponClass::Shotgun : nature.weapon;
    brain.person.preferred_weapon = brain.weapon;
    brain.half_view_deg = npc.view_cone <= -1.0f ? kAllAround : std::acos(std::clamp(npc.view_cone, -1.0f, 1.0f)) * kDegrees;
    brain.hands.reset(npc.yaw_radians * kDegrees, 0.0f);
    if (const std::string name = to_lower(get_kv_str(npc.spawn_keys, "netname")); !name.empty() && npc.faction == NpcFaction::Hostile) {
        const std::string key = (npc.is_soldier ? "soldiers " : "others ") + name;
        auto squad = std::find_if(squads_.begin(), squads_.end(), [&](const NpcSquad& s) { return s.name == key; });
        if (squad == squads_.end()) squad = squads_.insert(squads_.end(), {key, {}});
        brain.squad = static_cast<i32>(squad - squads_.begin());
    }
    return brain;
}

ai::SquadBlackboard* WorldSimulation::squad_of(const NpcEntity& npc) {
    const i32 squad = brain_of(npc).squad;
    return squad >= 0 ? &squads_[static_cast<std::size_t>(squad)].board : nullptr;
}

void WorldSimulation::forget_brains() {
    brains_.clear();
    squads_.clear();
}

void WorldSimulation::set_player_visibility(f32 light, bool flashes) noexcept {
    player_light_ = std::isfinite(light) ? std::clamp(light, 0.0f, 1.0f) : 0.78f;
    player_flashes_ = flashes;
}

// ----------------------------------------------------------------------------------------------------------------
// Senses
// ----------------------------------------------------------------------------------------------------------------

// Everybody whom the NPC would fight, if it saw them
std::vector<ai::BotTargetView> WorldSimulation::possible_enemies(const NpcEntity& npc, const NpcFrame& f) const {
    std::vector<ai::BotTargetView> out;
    const Vec3 middle = npc_middle(npc);
    if (npc.faction == NpcFaction::Hostile && (npc.ai_flags & kNpcWaitUntilProvoked) == 0 && player_health_ > 0.0f) {
        const bool player_looks = math::dot(math::normalize(math::sub(middle, f.player_eye)), f.player_look) >= kPlayerViewCone;
        if (((npc.ai_flags & kNpcWaitTillSeen) == 0 || player_looks) && math::length(math::sub(f.player, middle)) <= npc.aggro_range) {
            ai::BotTargetView player{};
            player.entity_id = kNpcEnemyPlayer;
            player.team = kOtherSide;
            player.alive = true;
            player.origin_g = f.player;
            player.height = std::max(1.0f, f.player_max.z - f.player_min.z);
            player.velocity_g = player_velocity_;
            player.health = player_health_;
            player.weapon_threat = 1.15f;
            player.light_level = player_light_;
            player.muzzle_flashing = player_flashes_;
            out.push_back(player);
        }
    }
    if ((npc.ai_flags & kNpcWaitTillSeen) != 0) return out;
    std::optional<bool> player_is_near; // Soldiers and aliens wait with their fight until the player can see it
    for (const auto& other : npcs_) {
        const bool fights = other.kind != NpcKind::Tripmine && other.classname != "monster_generic";
        if (!are_enemies(npc, other) || !fights || other.script_index >= 0 || (other.ai_flags & kNpcPrisoner) != 0) continue;
        NpcEnemy enemy{};
        if (!find_npc_enemy(other.id, f, enemy) || math::length(math::sub(enemy.pos, middle)) > npc.aggro_range) continue;
        if (other.faction == npc.faction && npc.enemy_id != other.id) {
            if (!player_is_near) player_is_near = is_near_player(npc, f);
            if (!*player_is_near) continue;
        }
        ai::BotTargetView view{};
        view.entity_id = other.id;
        view.team = kOtherSide;
        view.alive = true;
        view.origin_g = enemy.pos;
        view.height = npc_solid_height(other);
        view.health = 100.0f * other.health / std::max(1.0f, other.max_health); // A scientist is not half dead, just because he is no soldier
        out.push_back(view);
    }
    return out;
}

// Who hears something turns around and looks. Walls make it quieter.
void WorldSimulation::listen(NpcEntity& npc, NpcBrain& brain, const ai::IAIWorldView& world, f32 seconds) {
    if (npc.enemy_id >= 0 || npc.move_speed <= 0.0f || npc.airborne || !npc.active_sequence_name.empty() || npc.ai_flags != 0) return;
    for (const auto& noise : noises_) {
        if (noise.age > seconds || math::length(math::sub(noise.pos, npc_middle(npc))) < 48.0f) continue; // Old, or his own steps and shots
        ai::SoundEvent heard{};
        heard.origin_g = noise.pos;
        heard.source_team = kOtherSide;
        heard.kind = noise.steps ? ai::SoundKind::FootstepRun : ai::SoundKind::GunshotRifle;
        heard.base_radius = noise.radius;
        heard.timestamp_s = npc_clock_;
        brain.eyes.process_sound(world, brain.person, npc.id, kOwnSide, false, npc_middle(npc), heard, brain.rng);
    }
    if (const auto* sound = brain.eyes.strongest_recent_sound(npc_clock_, seconds); sound != nullptr) {
        npc.yaw_radians = std::atan2(sound->estimated_pos_g.y - npc.origin_goldsrc.y, sound->estimated_pos_g.x - npc.origin_goldsrc.x);
    }
}

// What the others of the squad have called out, a moment after they saw it
void WorldSimulation::learn_from_squad(NpcEntity& npc, const NpcFrame& f) {
    ai::SquadBlackboard* const board = squad_of(npc);
    if (board == nullptr) return;
    std::array<ai::SquadThreatRecord, ai::SquadBlackboard::kMaxThreats> news{};
    const std::size_t count = board->collect_deliverable_threats(npc_clock_, news);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& call = news[i];
        NpcEnemy enemy{};
        if (!find_npc_enemy(call.target_entity_id, f, enemy)) {
            board->forget_threat(call.target_entity_id);
            continue;
        }
        const bool is_news = npc.enemy_id < 0 || (npc.enemy_id == enemy.id && !npc.sees_enemy && npc_clock_ - call.report_time_s < 0.5f);
        if (call.reporter_id == npc.id || npc.sees_enemy || !is_news) continue;
        npc.enemy_id = enemy.id;
        npc.enemy_last_seen = call.pos_g;
        npc.enemy_memory = npc.is_soldier ? kSoldierMemorySeconds : kEnemyMemorySeconds;
    }
}

// About ten times a second. Noticing somebody takes longer in the dark, far away and at the edge of the view.
void WorldSimulation::look_for_enemy(NpcEntity& npc, const NpcFrame& f) {
    npc.look_timer -= f.dt;
    if (npc.look_timer > 0.0f) return;
    const f32 seconds = 0.1f + 0.01f * static_cast<f32>(npc.id % 5); // Not all NPCs in the same frame
    npc.look_timer = seconds;
    npc.sees_enemy = false;
    if ((npc.ai_flags & (kNpcPrisoner | kNpcWaitForScript)) != 0) return;

    NpcBrain& brain = brain_of(npc);
    const NpcWorldView world(f.collision, npc_clock_, npc_solid_id(npc));
    ai::PerceptionConfig how{};
    how.half_view_deg = npc.enemy_id >= 0 ? kAllAround : brain.half_view_deg; // Nobody loses an enemy by turning
    how.vertical_fov_scale = 10.0f; // Only the direction to the side counts, so somebody on a ledge sees who is below
    how.max_vis_dist = npc.aggro_range + 1.0f;
    how.min_vis_dist = std::min(how.min_vis_dist, npc.aggro_range * 0.6f);
    how.lkp_memory_s = npc.is_soldier ? kSoldierMemorySeconds : kEnemyMemorySeconds;
    const auto enemies = possible_enemies(npc, f);
    brain.eyes.update_vision(world, brain.person, npc.id, kOwnSide, false, npc_eye(npc), npc.yaw_radians * kDegrees, 0.0f, enemies, seconds, -1, 1.0f, how);
    if (npc.faction == NpcFaction::Hostile) listen(npc, brain, world, seconds);

    const ai::ThreatMemory* target = nullptr;
    const auto* best = brain.eyes.select_primary_target(npc_clock_, how);
    if (best != nullptr && best->visible_now && (best->reaction_ready || best->entity_id == npc.enemy_id)) target = best;
    for (const auto& seen : brain.eyes.threats()) {
        if (!seen.visible_now) continue;
        if (seen.entity_id == kNpcEnemyPlayer) npc.ai_flags &= ~kNpcWaitTillSeen;
        if (target == nullptr && seen.entity_id == npc.enemy_id) target = &seen;
        if (npc.enemy_id < 0 && !seen.reaction_ready && seen.awareness >= kTurnsToLook && npc.move_speed > 0.0f && npc.active_sequence_name.empty()) {
            npc.yaw_radians = std::atan2(seen.last_known_pos_g.y - npc.origin_goldsrc.y, seen.last_known_pos_g.x - npc.origin_goldsrc.x); // What was that?
        }
    }
    if (target != nullptr) {
        npc.enemy_id = target->entity_id;
        npc.sees_enemy = true;
        if (npc.enemy_id == kNpcEnemyPlayer) fire_npc_condition(npc, 1);
        if (auto* board = squad_of(npc); board != nullptr) board->report_threat(npc.id, npc.enemy_id, target->last_known_pos_g, target->last_known_vel_g, npc_clock_);
    }
    learn_from_squad(npc, f);
}

// ----------------------------------------------------------------------------------------------------------------
// Hands
// ----------------------------------------------------------------------------------------------------------------

// Turns towards the target like a person: not at once, a bit behind, and never quite still.
void WorldSimulation::aim_npc(NpcEntity& npc, Vec3 target, const NpcFrame& f) {
    NpcBrain& brain = brain_of(npc);
    if (npc_clock_ - brain.aimed_at > 0.25f) brain.hands.reset(npc.yaw_radians * kDegrees, 0.0f); // It did something else in between
    const Vec3 eye = npc_eye(npc);
    const f32 seconds = npc_clock_ - brain.aimed_at;
    const Vec3 moved = math::sub(eye, brain.aimed_from);
    // The target can surprise him, but he knows his own steps and turns against them
    Vec3 eye_then = eye;
    if (seconds > 0.0f && seconds < 0.1f && math::length(moved) < 400.0f * seconds) {
        eye_then = math::add(eye, scaled(moved, 2.0f * brain.person.spring_zeta / std::max(1.0f, brain.person.spring_omega) / seconds));
    }
    brain.aimed_at = npc_clock_;
    brain.aimed_from = eye;
    brain.hands.push_target_sample(target, npc_clock_, npc.enemy_id);
    const Vec3 lagged = brain.hands.sample_lagged_target(npc_clock_, brain.person.tracking_lag_s, target);
    brain.hands.step_aim(brain.person, eye_then, lagged, 0.0f, 0.0f, f.dt, brain.rng);
    npc.yaw_radians = brain.hands.yaw_deg() / kDegrees;
}

// The place at that distance at which its weapon points
Vec3 WorldSimulation::aim_point(const NpcEntity& npc, f32 far_away) {
    const NpcBrain& brain = brain_of(npc);
    const f32 yaw = brain.hands.yaw_deg() / kDegrees, pitch = -brain.hands.pitch_deg() / kDegrees;
    return math::add(npc_eye(npc), scaled({std::cos(yaw) * std::cos(pitch), std::sin(yaw) * std::cos(pitch), std::sin(pitch)}, far_away));
}

bool WorldSimulation::is_aimed_at(const NpcEntity& npc, Vec3 target, f32 radius) {
    const f32 far_away = math::length(math::sub(target, npc_eye(npc)));
    return math::length(math::sub(aim_point(npc, far_away), target)) <= radius;
}

// Steps aside while it aims, and keeps the distance that is good for its weapon.
void WorldSimulation::strafe_npc(NpcEntity& npc, const NpcFrame& f) {
    constexpr f32 kStrafePace = 172.0f; // Of the animations
    constexpr f32 kTurnsAfter = 0.8f;
    constexpr f32 kCalm = 0.4f;         // A bot turns around up to three times a second, and no animation can follow that
    NpcBrain& brain = brain_of(npc);
    const NpcWorldView world(f.collision, npc_clock_, npc_solid_id(npc));
    const Vec3 middle{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + 36.0f};
    const auto wish = ai::compute_dm_combat_move(world, middle, npc.yaw_radians * kDegrees, npc.enemy_last_seen, 100.0f, 0.0f, brain.weapon,
                                                 brain.strafe_side, brain.strafe_left, f.dt * kCalm, brain.rng);
    if (std::abs(wish.side_move) < 0.3f) return;
    const i32 way = wish.side_move > 0.0f ? 1 : -1;
    if (way != brain.strafed) { // In a narrow room, he rather stands still than go to and fro all the time
        if (npc_clock_ - brain.turned_at < kTurnsAfter) return;
        brain.strafed = way;
        brain.turned_at = npc_clock_;
    }
    const Vec3 ahead{std::cos(npc.yaw_radians), std::sin(npc.yaw_radians), 0.0f};
    const f32 forward = std::clamp(wish.forward_move, -0.25f, 0.5f), side = wish.side_move;
    const f32 step = kStrafePace * f.dt;
    const Vec3 before = npc.origin_goldsrc;
    move_npc(npc, (ahead.x * forward + ahead.y * side) * step, (ahead.y * forward - ahead.x * side) * step, f);
    if (length_xy(math::sub(npc.origin_goldsrc, before)) < step * 0.3f) {
        brain.strafe_left = 0.0f; // Something is in the way
        return;
    }
    npc.moving = true;
    npc.strafes = way;
}

// ----------------------------------------------------------------------------------------------------------------
// Decisions
// ----------------------------------------------------------------------------------------------------------------

// Somebody of the squad is dead. The others lose heart, and remember the place.
void WorldSimulation::squad_loses(const NpcEntity& npc, i32 attacker) {
    ai::SquadBlackboard* const board = squad_of(npc);
    if (board == nullptr) return;
    board->report_bot_death(npc.id, attacker, npc.origin_goldsrc, npc.enemy_last_seen, -1, npc_clock_);
    const i32 squad = brain_of(npc).squad;
    for (const auto& mate : npcs_) {
        if (mate.id == npc.id || !mate.alive || mate.faction != NpcFaction::Hostile) continue;
        if (NpcBrain& brain = brain_of(mate); brain.squad == squad) ai::adjust_morale(brain.person, -1);
    }
}

NpcStance WorldSimulation::decide_stance(NpcEntity& npc, f32 rounds_left) {
    NpcBrain& brain = brain_of(npc);
    const f32 health = std::clamp(npc.health / std::max(1.0f, npc.max_health), 0.0f, 1.0f);
    i32 mates = 0, fighting = 0;
    for (const auto& mate : npcs_) {
        if (!is_squad_mate(npc, mate)) continue;
        ++mates;
        fighting += mate.soldier.task == SoldierMind::Task::Shoot ? 1 : 0;
    }
    const bool in_pain = npc_clock_ - brain.hurt_at < kRecentPain;
    ai::BotConfidenceBreakdown why{};
    why.vitals = 0.5f * (health - 0.5f);
    why.weapon = 0.2f * (rounds_left - 0.5f);
    why.allies = std::min(0.2f, 0.06f * static_cast<f32>(mates));
    why.momentum = 0.04f * static_cast<f32>(brain.person.morale) - (in_pain ? 0.1f : 0.0f);
    brain.confidence = std::clamp(0.5f + why.vitals + why.weapon + why.allies + why.momentum, 0.05f, 0.98f);

    ai::UtilityContext now{};
    now.now_s = npc_clock_;
    now.health_norm = health;
    now.ammo_norm = rounds_left;
    now.threat_proximity = 1.0f - std::clamp(math::length(math::sub(npc.enemy_last_seen, npc_middle(npc))) / 1024.0f, 0.0f, 1.0f);
    now.aggression = ai::effective_aggression(brain.person);
    now.confidence = brain.confidence;
    now.weapon_need = rounds_left <= 0.0f ? 1.0f : std::clamp((in_pain ? 0.35f : 0.0f) + 0.6f * (1.0f - health), 0.0f, 0.9f);
    now.objective_urgency = mates > 0 && fighting > 0 && brain.person.teamwork > 0.5f ? 1.0f : 0.0f;
    now.interrupts = in_pain && health < 0.5f ? ai::InterruptBits::kLethalDamage : ai::InterruptBits::kNone;
    return static_cast<NpcStance>(brain.choice.evaluate(now, stances()).action_id);
}

// ----------------------------------------------------------------------------------------------------------------
// The fight of everybody but the soldiers
// ----------------------------------------------------------------------------------------------------------------

// On its way to another place. False when it has arrived, or does not get on.
bool WorldSimulation::go_to_place(NpcEntity& npc, const NpcFrame& f) {
    NpcBrain& brain = brain_of(npc);
    if (!brain.goes) return false;
    const f32 left = length_xy(math::sub(brain.place, npc.origin_goldsrc));
    if (math::length(math::sub(npc.origin_goldsrc, brain.was_at)) >= 8.0f) {
        brain.was_at = npc.origin_goldsrc;
        brain.moved_at = npc_clock_;
    }
    if (left <= kPlaceReached || npc_clock_ - brain.moved_at > 0.8f) {
        brain.goes = false;
        return false;
    }
    npc.state = NpcState::Chase;
    npc.running = true;
    walk_npc(npc, brain.place, std::min(npc_speed(npc, true) * f.dt, left), f);
    return true;
}

void WorldSimulation::land_strike(NpcEntity& npc, const NpcEnemy& enemy, const NpcFrame& f) {
    NpcBrain& brain = brain_of(npc);
    const Strike strike = strike_of(npc);
    const f32 far_away = math::length(math::sub(enemy.pos, npc_middle(npc)));
    npc.attack_cooldown = strike.pause;
    play_npc_sound(npc, npc.sound_attack.empty() ? "player/pl_pain2.wav" : npc.sound_attack, 0.85f);
    if (strike.spread >= 0.0f) {
        shoot_bullets(npc, aim_point(npc, std::max(64.0f, far_away)), 1, strike.spread, npc.attack_damage * strike.share, f);
    } else if (npc.sees_enemy && far_away <= npc.attack_range * 1.25f && is_aimed_at(npc, {enemy.pos.x, enemy.pos.y, aim_point(npc, far_away).z}, enemy.radius + 24.0f)) {
        hurt_npc_enemy(npc, npc.attack_damage);
    }
    if (!nature_of(npc).careful) return;
    const Vec3 enemy_eye{enemy.pos.x, enemy.pos.y, enemy.pos.z + 24.0f};
    const bool hides = !brain.has_hidden && npc.health < npc.max_health * 0.4f;
    if (!hides && npc_random() > brain.person.aggression * 0.5f) return;
    brain.goes = find_fight_place(npc, enemy_eye, hides ? FightPlace::Cover : FightPlace::View, f, brain.place);
    brain.was_at = npc.origin_goldsrc;
    brain.moved_at = npc_clock_;
    if (!hides || !brain.goes) return;
    brain.has_hidden = true;
    brain.stays = 2.0f + 2.0f * npc_random();
}

// Monsters that walk or stand, and turrets.
void WorldSimulation::step_npc_combat(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    if (!npc.active) return;
    look_for_enemy(npc, f);
    NpcBrain& brain = brain_of(npc);
    NpcEnemy enemy{};
    if (npc.enemy_id >= 0 && !find_npc_enemy(npc.enemy_id, f, enemy)) npc.enemy_id = -1;
    if (npc.enemy_id >= 0 && npc.sees_enemy) {
        npc.enemy_last_seen = enemy.pos;
        npc.enemy_memory = kEnemyMemorySeconds;
    } else if (npc.enemy_id >= 0 && (npc.enemy_memory -= f.dt) <= 0.0f) {
        npc.enemy_id = -1;
    }
    if (npc.enemy_id < 0) {
        npc.sees_enemy = false;
        brain.goes = false;
        brain.strike_left = brain.stays = 0.0f;
        return;
    }
    if (go_to_place(npc, f)) return;

    const Vec3 d = math::sub(npc.enemy_last_seen, npc_middle(npc));
    const f32 dist_xy = length_xy(d);
    if (dist_xy > 1.0f) aim_npc(npc, npc.enemy_last_seen, f);
    if (brain.strike_left > 0.0f) { // It has begun, and goes on also when the enemy is gone
        npc.state = NpcState::Attack;
        brain.strike_left -= f.dt;
        if (brain.strike_left <= 0.0f) land_strike(npc, enemy, f);
        return;
    }
    if (npc.sees_enemy && math::length(d) <= npc.attack_range) {
        npc.state = NpcState::Attack;
        brain.stays = 0.0f;
        if (npc.attack_cooldown > 0.0f || !npc_sees(npc, enemy, f) || !is_aimed_at(npc, {enemy.pos.x, enemy.pos.y, aim_point(npc, math::length(d)).z}, enemy.radius + 16.0f)) return;
        brain.strike_left = strike_of(npc).windup;
        if (brain.strike_left <= 0.0f) land_strike(npc, enemy, f);
        return;
    }
    if (!npc.sees_enemy && brain.stays > 0.0f) { // Hidden
        brain.stays -= f.dt;
        npc.enemy_memory = std::max(npc.enemy_memory, 1.0f);
        return;
    }
    const f32 stop = npc.sees_enemy ? npc.radius + enemy.radius + 4.0f : 8.0f;
    if (npc.move_speed > 0.0f && dist_xy > stop + 2.0f) {
        npc.state = NpcState::Chase;
        npc.moving = true;
        npc.running = true;
        walk_npc(npc, feet_below(npc.enemy_last_seen), std::min(npc_speed(npc, true) * f.dt, dist_xy - stop), f);
    } else if (!npc.sees_enemy) {
        npc.enemy_id = -1; // Nobody is where the enemy was
    }
}

} // namespace gsr::world

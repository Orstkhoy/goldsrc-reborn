// Map scripting: scripted_sequence, aiscripted_sequence, monstermaker, trigger_camera and player_loadsaved.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <istream>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

namespace {

// Spawnflags of scripted_sequence and aiscripted_sequence
constexpr i32 kScriptRepeatable = 4;
// Spawnflags of monstermaker
constexpr i32 kMakerStartOn = 1;
constexpr i32 kMakerCyclic = 4;
constexpr i32 kMakerMonsterClip = 8;
// Spawnflag of a monster that func_monsterclip stops
constexpr int kMonsterHitsClip = 4;

constexpr f32 kScriptRetrySeconds = 1.0f; // How often a sequence looks for its actor again
constexpr f32 kCorpseSeconds = 6.0f;      // How long the body of a made monster stays
constexpr const char* kSnark = "monster_snark";
constexpr i32 kMaxMakerPool = 12;         // Bodies that one monstermaker can have in the map at the same time
constexpr f32 kMakerHalfWidth = 34.0f;    // A maker waits while somebody stands in this column below it

} // namespace

// ----------------------------------------------------------------------------------------------------------------
// scripted_sequence / aiscripted_sequence
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::load_scripted_sequence(const formats::BspEntityData& ent) {
    const auto text = [&](const char* key, const char* lower_key) {
        std::string s = get_kv_str(ent.kv, key);
        return s.empty() ? get_kv_str(ent.kv, lower_key) : s;
    };
    const auto number = [&](const char* key, const char* lower_key) {
        return get_kv_float(ent.kv, key, get_kv_float(ent.kv, lower_key, 0.0f));
    };
    ScriptedSequence sq{};
    sq.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    sq.entity_name = to_lower(text("m_iszEntity", "m_iszentity"));
    sq.idle_sequence = text("m_iszIdle", "m_iszidle");
    sq.play_sequence = text("m_iszPlay", "m_iszplay");
    sq.has_origin = parse_vec3(get_kv_str(ent.kv, "origin"), sq.origin_goldsrc);
    Vec3 angles{};
    if (parse_vec3(get_kv_str(ent.kv, "angles"), angles)) {
        sq.yaw_radians = angles.y * math::kPi / 180.0f;
        sq.has_angles = true;
    } else if (ent.kv.find("angle") != ent.kv.end()) {
        sq.yaw_radians = get_kv_float(ent.kv, "angle", 0.0f) * math::kPi / 180.0f;
        sq.has_angles = true;
    }
    sq.move_to = static_cast<i32>(number("m_fMoveTo", "m_fmoveto"));
    sq.radius = std::max(0.0f, number("m_flRadius", "m_flradius"));
    sq.repeat_seconds = std::max(0.0f, number("m_flRepeat", "m_flrepeat")) / 1000.0f; // The map gives milliseconds
    sq.delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
    sq.target = to_lower(get_kv_str(ent.kv, "target"));
    sq.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
    sq.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
    if (!sq.entity_name.empty()) scripted_sequences_.push_back(std::move(sq));
}

// The living monster that plays `sq`: by name first, else the closest one of that class. Inside `m_flRadius` wins.
// A monster that is busy with another sequence cannot be taken, so `sq` has to wait for it.
NpcEntity* WorldSimulation::find_script_actor(const ScriptedSequence& sq) {
    const auto is_free = [](const NpcEntity& npc) {
        return npc.alive && !npc.dormant && !npc.held && npc.script_index < 0 && !npc.playing_script && !npc.has_script_move_target;
    };
    bool name_exists = false;
    for (auto& npc : npcs_) {
        if (npc.targetname != sq.entity_name || npc.dormant) continue;
        if (is_free(npc)) return &npc;
        name_exists = true;
    }
    if (name_exists) return nullptr;

    NpcEntity* best = nullptr;
    f32 best_score = 0.0f;
    for (auto& npc : npcs_) {
        if (!is_free(npc) || to_lower(npc.classname) != sq.entity_name) continue;
        const f32 dist = sq.has_origin ? math::length(math::sub(npc.origin_goldsrc, sq.origin_goldsrc)) : 0.0f;
        const f32 score = dist + ((sq.radius > 0.0f && dist > sq.radius) ? 1e6f : 0.0f);
        if (best == nullptr || score < best_score) {
            best = &npc;
            best_score = score;
        }
    }
    return best;
}

void WorldSimulation::trigger_scripted_sequence(ScriptedSequence& sq, int depth) {
    if (sq.killed || sq.running) return;
    if (sq.completed && (sq.spawnflags & kScriptRepeatable) == 0 && sq.repeat_seconds <= 0.0f) return;
    sq.fired = true;
    NpcEntity* npc = find_script_actor(sq);
    sq.waiting = (npc == nullptr);
    if (npc == nullptr) {
        sq.timer = kScriptRetrySeconds;
        return;
    }

    sq.running = true;
    npc->script_index = static_cast<i32>(&sq - scripted_sequences_.data());
    npc->script_finish_target.clear();
    npc->visible = true;
    npc->state = NpcState::Idle;
    npc->sequence_time = 0.0f;
    npc->script_stuck_timer = 0.0f;
    npc->has_script_target_yaw = sq.has_angles;
    npc->script_target_yaw = sq.yaw_radians;
    if ((sq.move_to == 1 || sq.move_to == 2) && sq.has_origin) {
        npc->has_script_move_target = true;
        npc->script_move_target = sq.origin_goldsrc;
        const bool runs = sq.move_to == 2;
        npc->script_move_speed = npc->walk_pace > 0.0f ? npc_speed(*npc, runs)
                               : runs ? std::max(npc->move_speed * 1.6f, 150.0f) : std::max(npc->move_speed, 80.0f);
        npc->pending_play_sequence = sq.play_sequence;
        npc->active_sequence_name.clear();
        return;
    }
    if (sq.move_to == 4 && sq.has_origin) npc->origin_goldsrc = sq.origin_goldsrc; // 4 = jump there, 5 = only turn
    if (sq.move_to != 0 && sq.has_angles) npc->yaw_radians = sq.yaw_radians;
    play_npc_script(*npc, sq.play_sequence, depth);
}

// The monster is on its mark. Without an animation the sequence is already over.
void WorldSimulation::play_npc_script(NpcEntity& npc, std::string animation, int depth) {
    npc.has_script_move_target = false;
    npc.pending_play_sequence.clear();
    npc.script_stuck_timer = 0.0f;
    npc.sequence_time = 0.0f;
    npc.state = NpcState::Idle;
    if (animation.empty()) {
        finish_npc_script(npc, depth);
        return;
    }
    npc.active_sequence_name = std::move(animation);
    npc.playing_script = true;
}

// Frees the monster without firing anything. The sequence can be triggered again.
void WorldSimulation::release_npc_script(NpcEntity& npc) {
    if (npc.script_index >= 0 && static_cast<std::size_t>(npc.script_index) < scripted_sequences_.size()) {
        scripted_sequences_[static_cast<std::size_t>(npc.script_index)].running = false;
    }
    npc.script_index = -1;
    npc.script_finish_target.clear();
    npc.pending_play_sequence.clear();
    npc.active_sequence_name.clear();
    npc.playing_script = false;
    npc.has_script_move_target = false;
    npc.sequence_time = 0.0f;
    npc.script_stuck_timer = 0.0f;
}

// Frees the monster before the targets fire, because the next sequence of a chain often wants the same monster.
void WorldSimulation::finish_npc_script(NpcEntity& npc, int depth) {
    const i32 index = npc.script_index;
    const std::string old_save_target = npc.script_finish_target;
    release_npc_script(npc);
    npc.ai_flags &= ~kNpcWaitForScript;
    if (index < 0 || static_cast<std::size_t>(index) >= scripted_sequences_.size()) {
        if (!old_save_target.empty()) fire_target_impl(old_save_target, depth + 1);
        return;
    }
    auto& sq = scripted_sequences_[static_cast<std::size_t>(index)];
    // Only a pose: the monster keeps it until another sequence wants it, like the guard at the desk of c1a0
    if (sq.targetname.empty() && sq.play_sequence.empty()) npc.active_sequence_name = sq.idle_sequence;
    sq.completed = true;
    sq.timer = sq.repeat_seconds;
    if (sq.target.empty() && sq.killtarget.empty()) return;
    if (sq.delay > 0.0f) {
        pending_fires_.push_back({sq.target, sq.delay, 2, {}, sq.killtarget});
        return;
    }
    if (!sq.target.empty()) fire_target_impl(sq.target, depth + 1);
    if (!sq.killtarget.empty()) kill_target(sq.killtarget);
}

void WorldSimulation::notify_npc_script_finished(i32 npc_id) {
    for (auto& npc : npcs_) {
        if (npc.id != npc_id) continue;
        if (npc.playing_script) finish_npc_script(npc, 0);
        return;
    }
}

void WorldSimulation::step_scripted_sequences(Vec3 player_origin_goldsrc, f32 dt) {
    for (auto& sq : scripted_sequences_) {
        if (sq.killed || sq.running) continue;
        if (sq.waiting || (sq.completed && sq.repeat_seconds > 0.0f)) {
            sq.timer -= dt;
            if (sq.timer <= 0.0f) trigger_scripted_sequence(sq, 0);
            continue;
        }
        // Nothing can trigger a sequence without a name. It starts by itself, or when the player comes near.
        if (sq.fired || !sq.targetname.empty()) continue;
        const Vec3 d = math::sub(player_origin_goldsrc, sq.origin_goldsrc);
        if (sq.radius <= 0.0f || (sq.has_origin && math::dot(d, d) <= sq.radius * sq.radius)) {
            trigger_scripted_sequence(sq, 0);
        }
    }
}

// ----------------------------------------------------------------------------------------------------------------
// monstermaker
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::load_monster_maker(const formats::BspEntityData& ent) {
    MonsterMaker mk{};
    mk.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    mk.target = to_lower(get_kv_str(ent.kv, "target"));
    mk.monster_class = to_lower(get_kv_str(ent.kv, "monstertype"));
    mk.child_name = to_lower(get_kv_str(ent.kv, "netname"));
    if (!parse_vec3(get_kv_str(ent.kv, "origin"), mk.origin_goldsrc)) return;
    f32 yaw_degrees = get_kv_float(ent.kv, "angle", 0.0f);
    Vec3 angles{};
    if (parse_vec3(get_kv_str(ent.kv, "angles"), angles)) yaw_degrees = angles.y;
    mk.yaw_degrees = yaw_degrees;
    mk.remaining = static_cast<i32>(get_kv_float(ent.kv, "monstercount", 0.0f));
    mk.max_live = static_cast<i32>(get_kv_float(ent.kv, "m_imaxlivechildren", get_kv_float(ent.kv, "m_iMaxLiveChildren", 0.0f)));
    mk.delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
    mk.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
    mk.corpses_fade = (mk.remaining != 1);
    // A maker without a name works from the start, because nothing could switch it on
    mk.active = mk.targetname.empty() || (mk.spawnflags & kMakerStartOn) != 0;
    mk.timer = mk.delay;
    monster_makers_.push_back(std::move(mk));
}

// Every monster that a maker can have in the map gets its place now, hidden and dormant. That way each one has a
// mesh from the start, ids stay the same, and a saved game finds all of them again.
void WorldSimulation::create_monster_maker_pools() {
    for (std::size_t i = 0; i < monster_makers_.size(); ++i) {
        auto& mk = monster_makers_[i];
        if (mk.monster_class == kSnark) continue; // See `release_snark`
        formats::BspEntityData child{};
        child.classname = mk.monster_class;
        child.kv = {
            {"classname", mk.monster_class},
            {"targetname", mk.child_name},
            {"origin", std::to_string(mk.origin_goldsrc.x) + " " + std::to_string(mk.origin_goldsrc.y) + " " + std::to_string(mk.origin_goldsrc.z)},
            {"angles", "0 " + std::to_string(mk.yaw_degrees) + " 0"},
            {"spawnflags", std::to_string((mk.spawnflags & kMakerMonsterClip) != 0 ? kMonsterHitsClip : 0)},
        };
        // Two more than may live, so that new ones can come while the last bodies still lie there
        i32 pool = (mk.max_live > 0 && mk.max_live < kMaxMakerPool - 2) ? mk.max_live + 2 : kMaxMakerPool;
        if (mk.remaining >= 0) pool = std::min(pool, mk.remaining);
        for (i32 k = 0; k < pool; ++k) {
            const i32 id = 10000 + static_cast<i32>(npcs_.size());
            auto npc = make_npc(child, id);
            if (!npc) npc = make_scenery(child, id);
            if (!npc) {
                core::log_warn("World", "monstermaker cannot make '" + mk.monster_class + "'");
                mk.killed = true;
                break;
            }
            npc->maker_index = static_cast<i32>(i);
            npc->dormant = true;
            npc->alive = false;
            npc->visible = false;
            npc->state = NpcState::Dead;
            npcs_.push_back(std::move(*npc));
        }
    }
}

void WorldSimulation::trigger_monster_maker(MonsterMaker& mk, int trigger_state) {
    if (mk.killed || mk.remaining == 0) return;
    if ((mk.spawnflags & kMakerCyclic) != 0) {
        mk.make_one = true; // One monster for each time it is triggered
        return;
    }
    const bool on = (trigger_state == 2) ? !mk.active : (trigger_state == 1);
    if (on && !mk.active) mk.timer = 0.0f;
    mk.active = on;
}

void WorldSimulation::step_monster_makers(
    Vec3 player_min, Vec3 player_max, f32 dt, const physics::BspCollisionWorld* collision
) {
    for (auto& npc : npcs_) {
        if (npc.maker_index < 0 || npc.dormant || npc.alive || npc.anim_time < kCorpseSeconds) continue;
        if (!monster_makers_[static_cast<std::size_t>(npc.maker_index)].corpses_fade) continue;
        npc.dormant = true;
        npc.visible = false;
    }
    for (std::size_t i = 0; i < monster_makers_.size(); ++i) {
        auto& mk = monster_makers_[i];
        if (mk.killed || mk.remaining == 0) continue;
        bool make = std::exchange(mk.make_one, false);
        if (mk.active) {
            mk.timer -= dt;
            if (mk.timer <= 0.0f) {
                mk.timer = mk.delay;
                make = true;
            }
        }
        if (!make) continue;
        if (mk.monster_class == kSnark) release_snark(mk);
        else make_monster(i, player_min, player_max, collision);
    }
}

// A living snark is a thing in flight, and not an NPC: it jumps, bites and bursts in the hands of the runtime.
void WorldSimulation::release_snark(MonsterMaker& mk) {
    snark_events_.push_back({mk.origin_goldsrc, mk.yaw_degrees * math::kPi / 180.0f});
    if (mk.remaining > 0) --mk.remaining;
    if (!mk.target.empty()) fire_target(mk.target);
}

void WorldSimulation::make_monster(
    std::size_t maker_index, Vec3 player_min, Vec3 player_max, const physics::BspCollisionWorld* collision
) {
    auto& mk = monster_makers_[maker_index];
    const Vec3 at = mk.origin_goldsrc;
    f32 floor_z = at.z;
    if (collision != nullptr && collision->valid()) {
        const auto tr = collision->trace_hull(at, {at.x, at.y, at.z - 2048.0f}, 0u);
        if (!tr.start_solid && !tr.all_solid) floor_z = tr.end_pos.z;
    }
    const Vec3 column_min{at.x - kMakerHalfWidth, at.y - kMakerHalfWidth, floor_z};
    const Vec3 column_max{at.x + kMakerHalfWidth, at.y + kMakerHalfWidth, at.z};
    if (aabb_overlaps(player_min, player_max, column_min, column_max)) return;

    i32 living = 0;
    NpcEntity* body = nullptr; // A dormant one, else the oldest corpse
    for (auto& npc : npcs_) {
        if (npc.alive) {
            if (npc.maker_index == static_cast<i32>(maker_index)) ++living;
            const Vec3 lo{npc.origin_goldsrc.x - npc.radius, npc.origin_goldsrc.y - npc.radius, npc.origin_goldsrc.z};
            const Vec3 hi{npc.origin_goldsrc.x + npc.radius, npc.origin_goldsrc.y + npc.radius, npc.origin_goldsrc.z + npc.height};
            if (npc.visible && aabb_overlaps(lo, hi, column_min, column_max)) return;
        } else if (npc.maker_index == static_cast<i32>(maker_index)) {
            const bool better = body == nullptr || (npc.dormant && !body->dormant) ||
                                (npc.dormant == body->dormant && !npc.dormant && npc.anim_time > body->anim_time);
            if (better) body = &npc;
        }
    }
    if (body == nullptr || (mk.max_live > 0 && living >= mk.max_live)) return;

    // Walkers fall by themselves
    const Vec3 feet = body->airborne ? body->spawn_origin_goldsrc : (body->move_speed > 0.0f ? at : Vec3{at.x, at.y, floor_z});
    const f32 r = npc_solid_radius(*body);
    const Vec3 body_min{feet.x - r, feet.y - r, feet.z}, body_max{feet.x + r, feet.y + r, feet.z + npc_solid_height(*body)};
    if (aabb_overlaps(player_min, player_max, body_min, body_max)) return; // Somebody who jumps is above the column

    release_npc_script(*body);
    brain_of(*body) = {}; // Somebody new
    body->dormant = false;
    body->alive = true;
    body->visible = (body->rendermode == 0 || body->renderamt > 0);
    body->state = NpcState::Idle;
    body->health = body->max_health;
    body->origin_goldsrc = feet;
    body->yaw_radians = mk.yaw_degrees * math::kPi / 180.0f;
    body->anim_time = 0.0f;
    body->attack_cooldown = 0.0f;
    body->following = false;
    body->enemy_id = -1;
    body->sees_enemy = false;
    body->enemy_memory = 0.0f;
    body->ai_timer = 0.0f;
    body->ai_phase = 0;
    body->prey_id = -1;
    body->ai_flags = 0;
    if (mk.remaining > 0) --mk.remaining;
    if (!mk.target.empty()) fire_target(mk.target);
}

// ----------------------------------------------------------------------------------------------------------------
// Shared hooks
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::fire_script_entities(const std::string& name, int depth, int trigger_state) {
    for (auto& sq : scripted_sequences_) {
        if (sq.targetname == name) trigger_scripted_sequence(sq, depth);
    }
    for (auto& mk : monster_makers_) {
        if (mk.targetname == name) trigger_monster_maker(mk, trigger_state);
    }
    trigger_npcs(name, trigger_state);
    for (auto& cam : cameras_) {
        if (cam.targetname == name) trigger_camera(cam, trigger_state);
    }
    for (std::size_t i = 0; i < load_saved_.size(); ++i) {
        if (load_saved_[i].targetname == name) trigger_player_loadsaved(i);
    }
}

void WorldSimulation::kill_script_entities(const std::string& name) {
    for (std::size_t i = 0; i < scripted_sequences_.size(); ++i) {
        auto& sq = scripted_sequences_[i];
        if (sq.targetname != name) continue;
        sq.killed = true;
        sq.fired = true;
        sq.waiting = false;
        for (auto& npc : npcs_) {
            if (npc.script_index == static_cast<i32>(i)) release_npc_script(npc);
        }
    }
    for (auto& mk : monster_makers_) {
        if (mk.targetname == name) mk.killed = true;
    }
}

void WorldSimulation::serialize_scripts(std::ostream& out) const {
    for (std::size_t i = 0; i < scripted_sequences_.size(); ++i) {
        const auto& sq = scripted_sequences_[i];
        out << "seq " << i << ' ' << sq.fired << ' ' << sq.killed << ' ' << sq.completed << ' '
            << sq.waiting << ' ' << sq.timer << '\n';
    }
    for (std::size_t i = 0; i < monster_makers_.size(); ++i) {
        const auto& mk = monster_makers_[i];
        out << "maker " << i << ' ' << mk.killed << ' ' << mk.active << ' ' << mk.make_one << ' '
            << mk.remaining << ' ' << mk.timer << '\n';
    }
    for (std::size_t i = 0; i < npcs_.size(); ++i) {
        const auto& npc = npcs_[i];
        if (npc.script_index < 0 && npc.maker_index < 0) continue;
        out << "npcowner " << i << ' ' << npc.script_index << ' ' << npc.dormant << ' ' << npc.anim_time << '\n';
    }
}

bool WorldSimulation::deserialize_script_line(const std::string& tag, std::istream& in) {
    std::size_t idx = 0;
    if (tag == "seq") {
        bool fired = false, killed = false;
        if (!(in >> idx >> fired >> killed) || idx >= scripted_sequences_.size()) return true;
        auto& sq = scripted_sequences_[idx];
        sq.fired = fired;
        sq.killed = killed;
        sq.running = false; // An `npcowner` line sets it again
        bool completed = false, waiting = false;
        f32 timer = 0.0f;
        const bool complete_line = static_cast<bool>(in >> completed >> waiting >> timer) && std::isfinite(timer);
        sq.completed = complete_line && completed;
        sq.waiting = complete_line && waiting;
        sq.timer = complete_line ? std::max(0.0f, timer) : 0.0f;
        return true;
    }
    if (tag == "maker") {
        bool killed = false, active = false, make_one = false;
        i32 remaining = 0;
        f32 timer = 0.0f;
        if (!(in >> idx >> killed >> active >> make_one >> remaining >> timer) ||
            idx >= monster_makers_.size() || !std::isfinite(timer)) {
            return true;
        }
        auto& mk = monster_makers_[idx];
        mk.killed = killed;
        mk.active = active;
        mk.make_one = make_one;
        mk.remaining = std::max(-1, remaining);
        mk.timer = std::max(0.0f, timer);
        return true;
    }
    if (tag == "npcowner") {
        i32 script = -1;
        bool dormant = false;
        f32 anim_time = 0.0f;
        if (!(in >> idx >> script >> dormant >> anim_time) || idx >= npcs_.size() || !std::isfinite(anim_time)) return true;
        auto& npc = npcs_[idx];
        npc.dormant = dormant && npc.maker_index >= 0;
        npc.anim_time = std::max(0.0f, anim_time);
        if (script >= 0 && static_cast<std::size_t>(script) < scripted_sequences_.size()) {
            npc.script_index = script;
            scripted_sequences_[static_cast<std::size_t>(script)].running = true;
        }
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------------------------------------------
// trigger_camera
// ----------------------------------------------------------------------------------------------------------------

namespace {

constexpr i32 kCameraStartAtPlayer = 1;
constexpr i32 kCameraTargetPlayer = 2;
constexpr i32 kCameraFreezePlayer = 4;
constexpr f32 kCameraTurnRate = 4.0f; // Per second, as a share of the angle that is left

f32 approach(f32 value, f32 goal, f32 by) noexcept {
    return value < goal ? std::min(goal, value + by) : std::max(goal, value - by);
}

} // namespace

void WorldSimulation::load_camera(const formats::BspEntityData& ent) {
    CameraEntity cam{};
    cam.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    if (!parse_vec3(get_kv_str(ent.kv, "origin"), cam.origin)) return;
    cam.target = to_lower(get_kv_str(ent.kv, "target"));
    cam.moveto = to_lower(get_kv_str(ent.kv, "moveto"));
    Vec3 angles{0.0f, get_kv_float(ent.kv, "angle", 0.0f), 0.0f};
    (void)parse_vec3(get_kv_str(ent.kv, "angles"), angles);
    const f32 pitch = -angles.x * math::kPi / 180.0f, yaw = angles.y * math::kPi / 180.0f; // Down is positive in maps
    cam.look = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
    cam.wait = get_kv_float(ent.kv, "wait", 10.0f);
    cam.speed = std::max(0.0f, get_kv_float(ent.kv, "speed", 0.0f));
    cam.acceleration = get_kv_float(ent.kv, "acceleration", 0.0f);
    cam.deceleration = get_kv_float(ent.kv, "deceleration", 0.0f);
    if (cam.acceleration <= 0.0f) cam.acceleration = 500.0f;
    if (cam.deceleration <= 0.0f) cam.deceleration = 500.0f;
    cam.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
    cameras_.push_back(std::move(cam));
}

std::optional<Vec3> WorldSimulation::find_entity_position(const std::string& name) const {
    if (name.empty()) return std::nullopt;
    for (const auto& npc : npcs_) {
        if (npc.targetname == name && !npc.dormant) return npc_middle(npc);
    }
    for (const auto& ent : entities_) {
        if (ent.targetname != name || ent.killed) continue;
        Vec3 mins{}, maxs{};
        entity_world_aabb(ent, mins, maxs);
        return scaled(math::add(mins, maxs), 0.5f);
    }
    const auto it = named_origins_.find(name);
    return it != named_origins_.end() ? std::optional<Vec3>(it->second) : std::nullopt;
}

std::optional<WorldSimulation::CameraView> WorldSimulation::camera_view() const {
    if (view_camera_ < 0) return std::nullopt;
    const auto& cam = cameras_[static_cast<std::size_t>(view_camera_)];
    return CameraView{cam.pos, cam.dir, (cam.spawnflags & kCameraFreezePlayer) != 0};
}

void WorldSimulation::trigger_camera(CameraEntity& cam, int trigger_state) {
    const bool on = trigger_state == 2 ? !cam.active : trigger_state == 1;
    if (on == cam.active) return;
    if (!on) {
        cam.time_left = 0.0f; // The next step gives the view back
        return;
    }
    if (player_health_ <= 0.0f) return;
    cam.active = true;
    cam.time_left = cam.wait;
    cam.cur_speed = cam.speed;
    cam.goal_speed = cam.speed;
    cam.velocity = {};
    cam.pos = cam.origin;
    cam.dir = cam.look;
    if ((cam.spawnflags & kCameraStartAtPlayer) != 0) {
        cam.pos = camera_player_eye_;
        cam.dir = camera_player_look_;
    }
    // The first corner is where the camera starts, so it leaves for the second one at once
    const auto it = path_by_name_.find(cam.moveto);
    cam.node = !cam.moveto.empty() && it != path_by_name_.end() ? it->second : -1;
    cam.distance_left = 0.0f;
    cam.stop_left = 0.0f;
    if (cam.node >= 0) {
        const auto& first = path_nodes_[static_cast<std::size_t>(cam.node)];
        if (first.speed > 0.0f) cam.goal_speed = first.speed;
        cam.stop_left = std::max(0.0f, first.wait);
    }
    view_camera_ = static_cast<i32>(&cam - cameras_.data());
}

void WorldSimulation::step_cameras(const NpcFrame& f) {
    camera_player_eye_ = f.player_eye;
    camera_player_look_ = f.player_look;
    for (std::size_t i = 0; i < cameras_.size(); ++i) {
        auto& cam = cameras_[i];
        if (!cam.active) continue;
        const bool waits_for_trigger = cam.wait < 0.0f && cam.time_left != 0.0f;
        if (!waits_for_trigger) cam.time_left -= f.dt;
        if ((!waits_for_trigger && cam.time_left <= 0.0f) || player_health_ <= 0.0f) {
            cam.active = false;
            if (view_camera_ == static_cast<i32>(i)) view_camera_ = -1;
            if (!cam.target.empty()) fire_target(cam.target);
            continue;
        }

        if (cam.node >= 0) {
            cam.distance_left -= math::length(cam.velocity) * f.dt;
            if (cam.distance_left <= 0.0f) {
                const std::string message = path_nodes_[static_cast<std::size_t>(cam.node)].message;
                const auto it = path_by_name_.find(path_nodes_[static_cast<std::size_t>(cam.node)].target);
                cam.node = it != path_by_name_.end() ? it->second : -1;
                if (cam.node >= 0) {
                    const auto& next = path_nodes_[static_cast<std::size_t>(cam.node)];
                    const Vec3 way = math::sub(next.origin, cam.pos);
                    cam.distance_left = math::length(way);
                    cam.move_dir = cam.distance_left > 0.001f ? scaled(way, 1.0f / cam.distance_left) : Vec3{};
                    if (next.speed > 0.0f) cam.goal_speed = next.speed;
                    if (cam.stop_left <= 0.0f) cam.stop_left = std::max(0.0f, next.wait);
                }
                if (!message.empty()) fire_target(message);
            }
        }
        if (cam.node < 0) cam.velocity = {};
        else if (cam.stop_left > 0.0f) {
            cam.stop_left -= f.dt;
            cam.cur_speed = approach(cam.cur_speed, 0.0f, cam.deceleration * f.dt);
            cam.velocity = scaled(cam.move_dir, cam.cur_speed);
        } else {
            cam.cur_speed = approach(cam.cur_speed, cam.goal_speed, cam.acceleration * f.dt);
            cam.velocity = scaled(cam.move_dir, cam.cur_speed);
        }
        Vec3 step = scaled(cam.velocity, f.dt);
        if (const f32 far = math::length(step); far > cam.distance_left && far > 0.0f) step = scaled(step, std::max(0.0f, cam.distance_left) / far);
        cam.pos = math::add(cam.pos, step);

        const auto goal = (cam.spawnflags & kCameraTargetPlayer) != 0 ? std::optional<Vec3>(f.player_eye) : find_entity_position(cam.target);
        if (!goal) continue;
        const Vec3 want = math::sub(*goal, cam.pos);
        if (math::length(want) < 1.0f) continue;
        const f32 share = std::min(1.0f, kCameraTurnRate * f.dt);
        f32 yaw = std::atan2(cam.dir.y, cam.dir.x);
        yaw += std::remainder(std::atan2(want.y, want.x) - yaw, 2.0f * math::kPi) * share;
        const f32 want_pitch = std::atan2(want.z, std::sqrt(want.x * want.x + want.y * want.y));
        f32 pitch = std::asin(std::clamp(cam.dir.z, -1.0f, 1.0f));
        pitch += (want_pitch - pitch) * share;
        cam.dir = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
    }
}

void WorldSimulation::serialize_cameras(std::ostream& out) const {
    for (std::size_t i = 0; i < cameras_.size(); ++i) {
        const auto& c = cameras_[i];
        if (!c.active) continue;
        out << "camera " << i << ' ' << (view_camera_ == static_cast<i32>(i)) << ' ' << c.time_left << ' ' << c.cur_speed << ' '
            << c.goal_speed << ' ' << c.distance_left << ' ' << c.stop_left << ' ' << c.node;
        for (const Vec3& v : {c.pos, c.dir, c.move_dir, c.velocity}) out << ' ' << v.x << ' ' << v.y << ' ' << v.z;
        out << '\n';
    }
}

void WorldSimulation::deserialize_camera_line(std::istream& in) {
    std::size_t idx = 0;
    bool views = false;
    CameraEntity c{};
    if (!(in >> idx >> views >> c.time_left >> c.cur_speed >> c.goal_speed >> c.distance_left >> c.stop_left >> c.node)) return;
    for (Vec3* v : {&c.pos, &c.dir, &c.move_dir, &c.velocity}) {
        if (!(in >> v->x >> v->y >> v->z) || !std::isfinite(v->x + v->y + v->z)) return;
    }
    if (idx >= cameras_.size() || c.node >= static_cast<i32>(path_nodes_.size()) ||
        !std::isfinite(c.time_left + c.cur_speed + c.goal_speed + c.distance_left + c.stop_left)) {
        return;
    }
    auto& cam = cameras_[idx];
    cam.active = true;
    cam.time_left = c.time_left;
    cam.cur_speed = c.cur_speed;
    cam.goal_speed = c.goal_speed;
    cam.distance_left = c.distance_left;
    cam.stop_left = c.stop_left;
    cam.node = c.node;
    cam.pos = c.pos;
    cam.dir = c.dir;
    cam.move_dir = c.move_dir;
    cam.velocity = c.velocity;
    if (views) view_camera_ = static_cast<i32>(idx);
}

// ----------------------------------------------------------------------------------------------------------------
// player_loadsaved
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::load_player_loadsaved(const formats::BspEntityData& ent) {
    LoadSaved ls{};
    ls.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    ls.fade.kind = WorldFxKind::Fade;
    ls.fade.duration = std::max(0.0f, get_kv_float(ent.kv, "duration", 0.0f));
    ls.fade.color_r = ls.fade.color_g = ls.fade.color_b = 0;
    Vec3 color{};
    if (parse_vec3(get_kv_str(ent.kv, "rendercolor"), color)) {
        ls.fade.color_r = static_cast<u8>(std::clamp(color.x, 0.0f, 255.0f));
        ls.fade.color_g = static_cast<u8>(std::clamp(color.y, 0.0f, 255.0f));
        ls.fade.color_b = static_cast<u8>(std::clamp(color.z, 0.0f, 255.0f));
    }
    ls.fade.color_a = static_cast<u8>(std::clamp(get_kv_float(ent.kv, "renderamt", 255.0f), 0.0f, 255.0f));
    ls.message = get_kv_str(ent.kv, "message");
    ls.message_time = std::max(0.0f, get_kv_float(ent.kv, "messagetime", 0.0f));
    ls.load_time = std::max(0.0f, get_kv_float(ent.kv, "loadtime", 0.0f));
    load_saved_.push_back(std::move(ls));
}

void WorldSimulation::trigger_player_loadsaved(std::size_t index) {
    if (failure_ >= 0) return; // The game is lost only once
    failure_ = static_cast<i32>(index);
    failure_time_ = 0.0f;
    failure_message_sent_ = false;
    WorldFxEvent fade = load_saved_[index].fade;
    fade.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(last_player_origin_goldsrc_);
    fx_events_.push_back(fade);
}

void WorldSimulation::step_player_loadsaved(f32 dt) {
    if (failure_ < 0) return;
    const auto& ls = load_saved_[static_cast<std::size_t>(failure_)];
    failure_time_ += dt;
    if (!failure_message_sent_ && failure_time_ >= ls.message_time) {
        failure_message_sent_ = true;
        if (!ls.message.empty()) message_events_.push_back(ls.message);
    }
    if (failure_time_ >= std::max(ls.load_time, ls.message_time)) reload_requested_ = true;
}

std::optional<WorldFxEvent> WorldSimulation::failure_fade() const {
    if (failure_ < 0) return std::nullopt;
    WorldFxEvent fade = load_saved_[static_cast<std::size_t>(failure_)].fade;
    const f32 share = fade.duration > 0.0f ? std::min(1.0f, failure_time_ / fade.duration) : 1.0f;
    fade.color_a = static_cast<u8>(static_cast<f32>(fade.color_a) * share);
    return fade;
}

bool WorldSimulation::take_reload_request() noexcept {
    if (!reload_requested_) return false;
    reload_requested_ = false;
    failure_ = -1;
    return true;
}

std::vector<std::string> WorldSimulation::take_message_events() { return std::exchange(message_events_, {}); }

} // namespace gsr::world

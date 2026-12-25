// Map scripting: scripted_sequence, aiscripted_sequence and monstermaker.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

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
        npc->script_move_speed = (sq.move_to == 2) ? std::max(npc->move_speed * 1.6f, 150.0f) : std::max(npc->move_speed, 80.0f);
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
            auto npc = make_npc(child, 10000 + static_cast<i32>(npcs_.size()));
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
        if (make) make_monster(i, player_min, player_max, collision);
    }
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

    release_npc_script(*body);
    body->dormant = false;
    body->alive = true;
    body->visible = (body->rendermode == 0 || body->renderamt > 0);
    body->state = NpcState::Idle;
    body->health = body->max_health;
    if (body->airborne) body->origin_goldsrc = body->spawn_origin_goldsrc;
    else body->origin_goldsrc = body->move_speed > 0.0f ? at : Vec3{at.x, at.y, floor_z}; // Walkers fall by themselves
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

} // namespace gsr::world

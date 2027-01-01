#include "gsr/runtime/npc_animation.hpp"

#include "gsr/formats/wad3.hpp" // to_lower_ascii

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::runtime {

namespace {

// The marks of the models for what an animation shows
constexpr i32 kIdle = 1;
constexpr i32 kWalk = 3;
constexpr i32 kRun = 4;
constexpr i32 kShoot = 28;
constexpr i32 kShootOther = 29;
constexpr i32 kHit = 30;
constexpr i32 kHitOther = 31;
constexpr i32 kReload = 32;
constexpr i32 kStrafeLeft = 11;
constexpr i32 kStrafeRight = 12;
constexpr i32 kDieSimple = 36;
constexpr i32 kDieBackward = 37;
constexpr i32 kDieForward = 38;
constexpr i32 kReady = 47; // Stands with an enemy around

using formats::Mdl10Model;
using formats::MdlSequence;

[[nodiscard]] f32 length_of(const MdlSequence& seq) noexcept {
    return (seq.fps > 1e-3f && seq.num_frames > 1) ? static_cast<f32>(seq.num_frames - 1) / seq.fps : 0.0f;
}

// One of the animations with this mark. Those with a higher weight come more often.
[[nodiscard]] std::optional<u32> with_mark(const Mdl10Model& model, i32 mark, u32 pick) {
    const auto weight = [&](const MdlSequence& seq) -> u32 {
        return seq.activity == mark && seq.has_anim_data ? static_cast<u32>(std::max(1, seq.act_weight)) : 0u;
    };
    u32 total = 0;
    for (const auto& seq : model.sequences) total += weight(seq);
    if (total == 0) return std::nullopt;
    u32 left = (pick * 2654435761u >> 8) % total; // Spreads numbers that follow each other
    for (u32 i = 0; i < model.sequences.size(); ++i) {
        const u32 w = weight(model.sequences[i]);
        if (left < w) return i;
        left -= w;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<u32> with_mark(const Mdl10Model& model, std::initializer_list<i32> marks, u32 pick) {
    for (const i32 mark : marks) {
        if (const auto found = with_mark(model, mark, pick)) return found;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<u32> with_name(const Mdl10Model& model, std::string_view name) {
    for (u32 i = 0; i < model.sequences.size(); ++i) {
        if (model.sequences[i].has_anim_data && formats::to_lower_ascii(model.sequences[i].name) == name) return i;
    }
    return std::nullopt;
}

// The first animation whose name contains one of these words, or the first one at all
[[nodiscard]] u32 with_word(const Mdl10Model& model, std::initializer_list<std::string_view> words) {
    std::optional<u32> any;
    for (u32 i = 0; i < model.sequences.size(); ++i) {
        if (!model.sequences[i].has_anim_data) continue;
        if (!any) any = i;
        const std::string name = formats::to_lower_ascii(model.sequences[i].name);
        for (const auto word : words) {
            if (name.find(word) != std::string::npos) return i;
        }
    }
    return any.value_or(0u);
}

[[nodiscard]] std::string key_of(const world::NpcEntity& npc, const std::string& key) {
    const auto it = npc.spawn_keys.find(key);
    return it != npc.spawn_keys.end() ? it->second : std::string{};
}

// A body that lies on the map from the start. Its key `pose` is a number from the list of its kind.
[[nodiscard]] std::optional<u32> lying_pose(const Mdl10Model& model, const world::NpcEntity& npc) {
    std::vector<std::string_view> poses;
    if (npc.classname == "monster_scientist_dead") {
        poses = {"lying_on_back", "lying_on_stomach", "dead_sitting", "dead_hang", "dead_table1", "dead_table2", "dead_table3"};
    } else if (npc.classname == "monster_barney_dead") {
        poses = {"lying_on_back", "lying_on_side", "lying_on_stomach"};
    } else if (npc.classname == "monster_hgrunt_dead") {
        poses = {"deadstomach", "deadside", "deadsitting"};
    } else if (npc.classname == "monster_hevsuit_dead") {
        poses = {"deadback", "deadsitting", "deadstomach", "deadtable"};
    } else {
        return std::nullopt;
    }
    const std::size_t pose = static_cast<std::size_t>(std::max(0, std::atoi(key_of(npc, "pose").c_str())));
    return with_name(model, poses[pose < poses.size() ? pose : 0u]);
}

// A turret comes out when it has an enemy, and folds up again without one.
[[nodiscard]] std::optional<u32> turret_animation(const NpcAnimation& now, const Mdl10Model& model, const world::NpcEntity& npc) {
    const auto folded = with_name(model, "idle_off");
    const auto comes_out = with_name(model, "deploy");
    const auto goes_in = with_name(model, "retire");
    const auto fires = with_name(model, "fire");
    const auto waits = with_name(model, "spin");
    if (!folded || !comes_out || !goes_in || !fires || !waits) return std::nullopt;
    const auto plays = [&](u32 seq) { return now.sequence == static_cast<i32>(seq); };
    const auto is_over = [&](u32 seq) { return now.time >= length_of(model.sequences[seq]); };
    const bool is_out = plays(*fires) || plays(*waits) || (plays(*comes_out) && is_over(*comes_out));
    if (npc.active && npc.enemy_id >= 0) {
        if (!is_out) return comes_out;
        return npc.state == world::NpcState::Attack ? fires : waits;
    }
    if (is_out || plays(*comes_out) || (plays(*goes_in) && !is_over(*goes_in))) return goes_in;
    return folded;
}

// What a soldier does, apart from walking and dying
[[nodiscard]] std::optional<u32> soldier_animation(const Mdl10Model& model, const world::NpcEntity& npc) {
    using Task = world::SoldierMind::Task;
    const auto& mind = npc.soldier;
    const bool shotgun = (std::atoi(key_of(npc, "weapons").c_str()) & 8) != 0;
    switch (mind.task) {
        case Task::Shoot:
            if (npc.strafes != 0) return with_mark(model, npc.strafes < 0 ? kStrafeLeft : kStrafeRight, 0u);
            if (mind.crouches) return with_name(model, shotgun ? "crouching_shotgun" : "crouching_mp5");
            return with_name(model, shotgun ? "standing_shotgun" : "standing_mp5");
        case Task::Reload: return shotgun ? with_name(model, "reload_shotgun") : with_mark(model, kReload, 0u);
        case Task::Throw: return with_name(model, "throwgrenade");
        case Task::Launch: return with_name(model, "launchgrenade");
        case Task::Kick: return with_name(model, "frontkick");
        case Task::Signal: return with_name(model, "advance_signal");
        default: break;
    }
    if (npc.strafes != 0) return with_mark(model, npc.strafes < 0 ? kStrafeLeft : kStrafeRight, 0u);
    if (npc.moving || npc.enemy_id < 0) return std::nullopt;
    return mind.crouches ? with_name(model, "crouching_wait") : with_mark(model, kReady, 0u);
}

[[nodiscard]] u32 attack_animation(const Mdl10Model& model, const world::NpcEntity& npc, u32 pick) {
    const bool shoots = npc.attack_range > 150.0f;
    const auto marked = shoots ? with_mark(model, {kShoot, kShootOther, kHit, kHitOther}, pick)
                               : with_mark(model, {kHit, kHitOther, kShoot, kShootOther}, pick);
    return marked ? *marked : with_word(model, {"attack", "shoot", "bite", "jump", "claw", "zap"});
}

[[nodiscard]] u32 idle_animation(const Mdl10Model& model, const world::NpcEntity& npc, u32 pick) {
    if (npc.classname == "monster_sitting_scientist") {
        constexpr std::string_view kSitting[] = {"sitlookleft", "sitlookright", "sitting2", "sitting3", "sitscared"};
        if (const auto sits = with_name(model, kSitting[(pick * 2654435761u >> 8) % std::size(kSitting)])) return *sits;
    }
    const auto marked = with_mark(model, kIdle, pick);
    return marked ? *marked : with_word(model, {"idle", "stand"});
}

[[nodiscard]] u32 next_animation(const NpcAnimation& now, const Mdl10Model& model, const world::NpcEntity& npc) {
    const u32 self = static_cast<u32>(npc.id);
    const u32 varied = self + now.repeats; // Something else every time
    if (!npc.alive || npc.state == world::NpcState::Dead) {
        if (const auto lies = lying_pose(model, npc)) return *lies;
        if (npc.kind == world::NpcKind::Turret) {
            if (const auto falls = with_name(model, "die")) return *falls;
        }
        constexpr i32 kDeaths[] = {kDieSimple, kDieBackward, kDieForward};
        const auto marked = with_mark(model, {kDeaths[self % 3u], kDieSimple, kDieBackward, kDieForward}, self);
        return marked ? *marked : with_word(model, {"die", "death", "dead"});
    }
    if (npc.classname == "cycler") return 0u;
    if (npc.kind == world::NpcKind::Turret) {
        if (const auto turret = turret_animation(now, model, npc)) return *turret;
    }
    if (npc.is_soldier) {
        if (const auto soldier = soldier_animation(model, npc)) return *soldier;
    }
    if (npc.state == world::NpcState::Attack) return attack_animation(model, npc, varied);
    if (npc.moving || npc.state == world::NpcState::Chase) {
        const bool runs = npc.running || (npc.kind != world::NpcKind::Walker && npc.state == world::NpcState::Chase);
        const auto marked = runs ? with_mark(model, {kRun, kWalk}, self) : with_mark(model, {kWalk, kRun}, self);
        if (marked) return *marked;
        return runs ? with_word(model, {"run", "walk", "scurry"}) : with_word(model, {"walk", "run", "scurry", "limp"});
    }
    return idle_animation(model, npc, varied);
}

} // namespace

NpcPace npc_pace_of(const Mdl10Model& model) {
    const auto pace = [&](i32 mark) {
        f32 fastest = 0.0f;
        for (const auto& seq : model.sequences) {
            if (seq.activity != mark || !seq.has_anim_data || length_of(seq) <= 0.0f) continue;
            const Vec3 way = seq.linear_movement_goldsrc;
            fastest = std::max(fastest, std::hypot(way.x, way.y) / length_of(seq));
        }
        return fastest < 1000.0f ? fastest : 0.0f;
    };
    return {pace(kWalk), pace(kRun)};
}

void step_npc_animation(NpcAnimation& now, const Mdl10Model& model, const world::NpcEntity& npc, f32 dt) {
    if (model.sequences.empty()) return;
    now.time += std::clamp(dt, 0.0f, 0.25f);
    const u32 next = next_animation(now, model, npc);
    if (now.sequence != static_cast<i32>(next)) {
        now.sequence = static_cast<i32>(next);
        now.time = 0.0f;
    }
    const auto& seq = model.sequences[next];
    const f32 length = length_of(seq);
    const bool is_dead = !npc.alive || npc.state == world::NpcState::Dead;
    now.holds_end = is_dead || (npc.kind == world::NpcKind::Turret && !seq.looping);
    if (is_dead) now.time = npc.anim_time; // Counts from the death, also in a saved game
    if (now.time < length || now.holds_end) return;
    now.repeats += 1;
    now.time = length > 0.0f ? std::fmod(now.time, length) : 0.0f;
    const u32 again = next_animation(now, model, npc);
    if (again != next) {
        now.sequence = static_cast<i32>(again);
        now.time = 0.0f;
    }
}

} // namespace gsr::runtime

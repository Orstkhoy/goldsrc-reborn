#include "gsr/world/weapon_anim.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <initializer_list>

namespace gsr::world {

namespace {

using formats::Mdl10Model;
using NameList = std::initializer_list<std::string_view>;

[[nodiscard]] bool iequals(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
    });
}

// First exact name match, in the order the names are listed.
[[nodiscard]] i32 find_exact(const Mdl10Model& model, NameList names) noexcept {
    for (const std::string_view name : names) {
        for (std::size_t i = 0; i < model.sequences.size(); ++i) {
            if (iequals(model.sequences[i].name, name)) return static_cast<i32>(i);
        }
    }
    return -1;
}

// Cycles through every sequence with one of these names. Some models repeat a name (v_tmp has three "shoot").
[[nodiscard]] i32 find_variant(const Mdl10Model& model, u32 n, NameList names) noexcept {
    std::array<i32, 8> hits{};
    u32 count = 0;
    for (std::size_t i = 0; i < model.sequences.size() && count < hits.size(); ++i) {
        for (const std::string_view name : names) {
            if (iequals(model.sequences[i].name, name)) {
                hits[count++] = static_cast<i32>(i);
                break;
            }
        }
    }
    return (count > 0u) ? hits[n % count] : -1;
}

[[nodiscard]] i32 first_of(std::initializer_list<i32> candidates) noexcept {
    for (const i32 c : candidates) {
        if (c >= 0) return c;
    }
    return -1;
}

[[nodiscard]] f32 sequence_duration(const formats::MdlSequence& sq) noexcept {
    return (sq.fps > 1e-3f && sq.num_frames > 1u) ? static_cast<f32>(sq.num_frames - 1u) / sq.fps : 0.0f;
}

[[nodiscard]] i32 select_attack(const Mdl10Model& model, const ViewmodelAnimInput& in, bool unsilenced) noexcept {
    const bool empty = in.uses_clip && in.clip <= 0;
    const u32 n = in.attack_serial;

    // Dual Elites: the two guns take turns, so the rounds left tell which one just fired
    if (find_exact(model, {"shoot_left1"}) >= 0) {
        if (in.clip == 1) return find_exact(model, {"shoot_leftlast", "shoot_left1"});
        if (in.clip <= 0) return find_exact(model, {"shoot_rightlast", "shoot_right1"});
        return (in.clip % 2 != 0)
            ? find_variant(model, n / 2u, {"shoot_left1", "shoot_left2", "shoot_left3", "shoot_left4", "shoot_left5"})
            : find_variant(model, n / 2u, {"shoot_right1", "shoot_right2", "shoot_right3", "shoot_right4", "shoot_right5"});
    }
    if (empty) {
        // v_crossbow "fire3" is the shot that leaves the bow unloaded
        const i32 last = unsilenced
            ? find_exact(model, {"shootlast_unsil"})
            : find_exact(model, {"shootlast", "shoot_empty"});
        if (last >= 0) return last;
        if (in.classname == "weapon_crossbow") {
            if (const i32 dry = find_exact(model, {"fire3"}); dry >= 0) return dry;
        }
    }
    if (unsilenced) {
        if (const i32 v = find_variant(model, n, {"shoot1_unsil", "shoot2_unsil", "shoot3_unsil"}); v >= 0) return v;
    }
    if (in.classname == "weapon_egon") {
        if (const i32 v = find_variant(model, n, {"fire3", "fire4"}); v >= 0) return v;
    }
    if (in.classname == "weapon_gauss") {
        if (const i32 v = find_exact(model, {"fire2"}); v >= 0) return v;
    }
    if (find_exact(model, {"attack1miss"}) >= 0) {
        return in.melee_hit
            ? find_variant(model, n, {"attack1", "attack2hit", "attack3hit"})
            : find_variant(model, n, {"attack1miss", "attack2", "attack3"});
    }
    return first_of({
        find_variant(model, n, {"midslash1", "midslash2"}),
        find_variant(model, n, {"shoot", "shoot1", "shoot2", "shoot3"}),
        find_variant(model, n, {"slash", "slash1", "slash2"}),
        find_exact(model, {"fire1", "fire", "attack1", "attack", "throw"}),
        formats::find_mdl_sequence(model, {"shoot", "fire", "slash", "attack", "swing"})
    });
}

} // namespace

i32 select_viewmodel_sequence(const Mdl10Model& model, const ViewmodelAnimInput& in) noexcept {
    // Models with a silencer keep a second "_unsil" set for when it is off
    const bool unsilenced = !in.silenced && find_exact(model, {"idle_unsil"}) >= 0;
    const bool empty = in.uses_clip && in.clip <= 0;
    // These two show whether a bolt or rocket is loaded
    const bool shows_loaded = in.classname == "weapon_crossbow" || in.classname == "weapon_rpg";

    switch (in.state) {
        case ModAnimState::Attack:
            return select_attack(model, in, unsilenced);
        case ModAnimState::AttackAlt: {
            const i32 alt = in.melee_hit
                ? find_exact(model, {"stab", "grenade", "shoot_big"})
                : find_exact(model, {"stab_miss", "stab", "grenade", "shoot_big"});
            return (alt >= 0) ? alt : select_attack(model, in, unsilenced);
        }
        case ModAnimState::Reload:
            if (unsilenced) {
                if (const i32 r = find_exact(model, {"reload_unsil"}); r >= 0) return r;
            }
            if (!empty) {
                if (const i32 r = find_exact(model, {"reload_noshot"}); r >= 0) return r;
            }
            return formats::find_mdl_sequence(model, {"reload", "insert"});
        case ModAnimState::ReloadStart:
            return find_exact(model, {"start_reload", "insert", "reload"});
        case ModAnimState::ReloadInsert:
            return find_exact(model, {"insert", "reload"});
        case ModAnimState::ReloadFinish:
            return find_exact(model, {"after_reload", "pump"});
        case ModAnimState::Draw:
            if (unsilenced) {
                if (const i32 d = find_exact(model, {"draw_unsil"}); d >= 0) return d;
            }
            if (shows_loaded && empty) {
                if (const i32 d = find_exact(model, {"draw2"}); d >= 0) return d;
            }
            // Snarks and the Hivehand come "up"
            return first_of({
                find_exact(model, {"draw", "draw1", "deploy", "up"}),
                formats::find_mdl_sequence(model, {"draw", "deploy"})
            });
        case ModAnimState::AddSilencer:
            return find_exact(model, {"add_silencer"});
        case ModAnimState::DetachSilencer:
            return find_exact(model, {"detach_silencer"});
        case ModAnimState::PinPull:
            return find_exact(model, {"pullpin", "pinpull"});
        case ModAnimState::Throw:
            return find_exact(model, {"throw", "throw2", "throw1"});
        case ModAnimState::Charge: {
            const i32 spin_up = find_exact(model, {"spinup"});
            const i32 spin = find_exact(model, {"spin"});
            if (spin_up >= 0 && spin >= 0 &&
                in.time_s >= sequence_duration(model.sequences[static_cast<std::size_t>(spin_up)])) {
                return spin;
            }
            return first_of({spin_up, spin});
        }
        case ModAnimState::Plant:
            return find_exact(model, {"pressbutton"});
        case ModAnimState::Idle:
        default:
            if (unsilenced) return find_exact(model, {"idle_unsil"});
            if (in.uses_clip && in.clip == 1) {
                if (const i32 i = find_exact(model, {"idle_leftempty"}); i >= 0) return i;
            }
            if (shows_loaded && empty) {
                if (const i32 i = find_exact(model, {"idle2"}); i >= 0) return i;
            }
            return formats::find_mdl_sequence(model, {"idle", "idle1"});
    }
}

bool viewmodel_action_has_sound(const Mdl10Model& model, const ViewmodelAnimInput& in) noexcept {
    const i32 seq = select_viewmodel_sequence(model, in);
    if (seq < 0 || static_cast<std::size_t>(seq) >= model.sequences.size()) return false;
    const auto& events = model.sequences[static_cast<std::size_t>(seq)].events;
    return std::any_of(events.begin(), events.end(), [](const formats::MdlAnimEvent& ev) {
        return ev.event == 5004 && !ev.options.empty();
    });
}

ViewmodelAnimFrame ViewmodelAnimator::update(const Mdl10Model& model, const ViewmodelAnimInput& in) noexcept {
    ViewmodelAnimFrame out{};
    if (model.sequences.empty()) return out;
    auto valid = [&](i32 seq) { return seq >= 0 && static_cast<std::size_t>(seq) < model.sequences.size(); };
    const f32 time_s = std::isfinite(in.time_s) ? std::max(0.0f, in.time_s) : 0.0f;

    if (!started_ || in.serial != serial_) {
        const ModAnimState previous = state_;
        const bool had_previous = started_;
        started_ = true;
        serial_ = in.serial;
        state_ = in.state;
        finishing_ = false;
        idle_start_s_ = 0.0f;
        if (in.state == ModAnimState::Idle) {
            // Shoot, draw and reload animations outlast the action itself; the original games let them finish.
            // Charging and planting stop at once when the button is released.
            const bool one_shot = previous != ModAnimState::Idle && previous != ModAnimState::Charge &&
                                  previous != ModAnimState::Plant;
            if (had_previous && one_shot && sequence_ < model.sequences.size()) {
                const auto& sq = model.sequences[sequence_];
                finishing_ = !sq.looping && last_time_s_ < sequence_duration(sq);
                finish_offset_s_ = last_time_s_;
            }
        } else {
            out.restarted = true;
            const i32 seq = select_viewmodel_sequence(model, in);
            sequence_ = valid(seq) ? static_cast<u32>(seq) : 0u;
        }
    }

    if (state_ == ModAnimState::Idle) {
        if (finishing_ && sequence_ < model.sequences.size()) {
            const f32 t = finish_offset_s_ + time_s;
            if (t < sequence_duration(model.sequences[sequence_])) {
                out.sequence = sequence_;
                out.time_s = last_time_s_ = t;
                return out;
            }
            finishing_ = false;
            idle_start_s_ = time_s;
        }
        const i32 idle = select_viewmodel_sequence(model, in);
        out.sequence = valid(idle) ? static_cast<u32>(idle) : 0u;
        const f32 duration = sequence_duration(model.sequences[out.sequence]);
        const f32 t = std::max(0.0f, time_s - idle_start_s_);
        out.time_s = (duration > 1e-3f) ? std::fmod(t, duration) : 0.0f;
        return out;
    }

    out.time_s = time_s;
    if (state_ == ModAnimState::Charge) {
        const i32 seq = select_viewmodel_sequence(model, in);
        const u32 next = valid(seq) ? static_cast<u32>(seq) : sequence_;
        if (next != sequence_ && sequence_ < model.sequences.size()) {
            finish_offset_s_ = time_s; // Spin-up is over: the spin loop starts from its first frame
            sequence_ = next;
        }
        out.time_s = std::max(0.0f, time_s - finish_offset_s_);
        if (out.restarted) {
            finish_offset_s_ = 0.0f;
            out.time_s = time_s;
        }
    }
    if (sequence_ < model.sequences.size() && model.sequences[sequence_].looping) {
        const f32 duration = sequence_duration(model.sequences[sequence_]);
        if (duration > 1e-3f) out.time_s = std::fmod(out.time_s, duration);
    }
    out.sequence = sequence_;
    last_time_s_ = out.time_s;
    return out;
}

i32 player_pose_index(std::string_view classname) noexcept {
    struct Entry {
        std::string_view classname;
        std::string_view pose;
    };
    static constexpr std::array<Entry, 44> kEntries = {{
        // Half-Life 1
        {"weapon_crowbar", "crowbar"}, {"weapon_9mmhandgun", "onehanded"}, {"weapon_glock", "onehanded"},
        {"weapon_357", "python"}, {"weapon_python", "python"}, {"weapon_shotgun", "shotgun"},
        {"weapon_9mmar", "mp5"}, {"weapon_mp5", "mp5"}, {"weapon_handgrenade", "crowbar"},
        {"weapon_crossbow", "bow"}, {"weapon_rpg", "rpg"}, {"weapon_gauss", "gauss"},
        {"weapon_egon", "egon"}, {"weapon_hornetgun", "hive"}, {"weapon_snark", "squeak"},
        {"weapon_tripmine", "trip"}, {"weapon_satchel", "trip"},
        // Counter-Strike 1.6
        {"weapon_knife", "knife"}, {"weapon_glock18", "onehanded"}, {"weapon_usp", "onehanded"},
        {"weapon_p228", "onehanded"}, {"weapon_deagle", "onehanded"}, {"weapon_fiveseven", "onehanded"},
        {"weapon_elite", "dualpistols"}, {"weapon_m3", "shotgun"}, {"weapon_xm1014", "m249"},
        {"weapon_mac10", "onehanded"}, {"weapon_tmp", "onehanded"}, {"weapon_mp5navy", "mp5"},
        {"weapon_ump45", "carbine"}, {"weapon_p90", "carbine"}, {"weapon_famas", "carbine"},
        {"weapon_aug", "carbine"}, {"weapon_ak47", "ak47"}, {"weapon_galil", "ak47"},
        {"weapon_m4a1", "rifle"}, {"weapon_awp", "rifle"}, {"weapon_scout", "rifle"},
        {"weapon_sg550", "rifle"}, {"weapon_sg552", "mp5"}, {"weapon_g3sg1", "mp5"},
        {"weapon_m249", "m249"}, {"weapon_hegrenade", "grenade"}, {"weapon_c4", "c4"},
    }};
    if (iequals(classname, "weapon_flashbang") || iequals(classname, "weapon_smokegrenade")) {
        classname = "weapon_hegrenade";
    }
    for (const Entry& e : kEntries) {
        if (!iequals(classname, e.classname)) continue;
        for (std::size_t i = 0; i < kPlayerPoses.size(); ++i) {
            if (kPlayerPoses[i] == e.pose) return static_cast<i32>(i);
        }
    }
    return -1;
}

bool make_tripmine_world_model(Mdl10Model& model, std::string_view sequence) {
    const i32 seq = find_exact(model, {sequence});
    if (seq < 0 || model.bodyparts.size() < 2u) return false;
    constexpr i32 kMineWithoutHands = 3; // Second submodel of both body parts
    std::vector<formats::MdlMeshBatch> batches;
    formats::select_mdl10_body_batches(model, kMineWithoutHands, 0, batches);
    std::vector<formats::MdlVertex> posed;
    formats::evaluate_mdl10_pose(model, static_cast<u32>(seq), 0.0f, posed);
    if (batches.empty() || posed.size() != model.vertices.size()) return false;
    model.vertices = std::move(posed);
    model.batches = std::move(batches);
    return true;
}

std::string pick_weapon_sound_variant(std::string_view path, u32 roll) {
    struct Variants {
        std::string_view stem;     // Everything before the number
        std::string_view numbers;  // One digit per recording
    };
    static constexpr std::array<Variants, 23> kVariants = {{
        // Counter-Strike 1.6
        {"weapons/ak47-", "12"}, {"weapons/deagle-", "12"}, {"weapons/famas-", "12"},
        {"weapons/galil-", "12"}, {"weapons/m249-", "12"}, {"weapons/m4a1_unsil-", "12"},
        {"weapons/mp5-", "12"}, {"weapons/sg552-", "12"}, {"weapons/tmp-", "12"},
        {"weapons/usp", "12"}, {"weapons/knife_slash", "12"}, {"weapons/knife_hit", "1234"},
        {"weapons/hegrenade-", "12"}, {"weapons/flashbang-", "12"},
        // Half-Life 1
        {"weapons/357_shot", "12"}, {"weapons/hks", "12"},
        {"weapons/cbar_hit", "12"}, {"weapons/cbar_hitbod", "123"}, {"agrunt/ag_fire", "123"},
        {"squeek/sqk_hunt", "23"}, {"weapons/reload", "13"}, {"weapons/xbow_hitbod", "12"},
        {"weapons/g_bounce", "123"},
    }};
    std::string_view rel = path;
    constexpr std::string_view kSoundDir = "sound/";
    if (rel.substr(0, kSoundDir.size()) == kSoundDir) rel.remove_prefix(kSoundDir.size());
    for (const Variants& v : kVariants) {
        if (rel.size() != v.stem.size() + 5u) continue;
        if (rel.substr(0, v.stem.size()) != v.stem || rel.substr(v.stem.size() + 1u) != ".wav") continue;
        if (v.numbers.find(rel[v.stem.size()]) == std::string_view::npos) continue;
        std::string out(path);
        out[out.size() - 5u] = v.numbers[roll % v.numbers.size()];
        return out;
    }
    return std::string(path);
}

} // namespace gsr::world

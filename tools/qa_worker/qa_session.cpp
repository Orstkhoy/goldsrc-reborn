#include "qa_session.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>

namespace gsr::qa {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kRadToDeg = 180.0f / kPi;
constexpr f32 kRayRange = 4096.0f;
constexpr f32 kFovX = 90.0f / kRadToDeg;
constexpr f32 kFovY = 60.0f / kRadToDeg;
constexpr f32 kCellSize = 128.0f;
constexpr u32 kMaxTicksPerStep = 100u;
constexpr f32 kInteractionRange = 128.0f;
constexpr f32 kHeldRange = 2.0f;
constexpr f32 kBrushRange = 256.0f;
constexpr f32 kCrowbarReach = 28.0f;
constexpr f32 kCrowbarHitsPerSecond = 2.0f; // slower than the real weapon, to be on the safe side
constexpr u32 kFirstPickupKey = 0x10000u; // see `WorldSimulation::append_interaction_keys`

static_assert(runtime::ScriptedInput::kAttack1 == GSR_QA_BTN_ATTACK1 && runtime::ScriptedInput::kJump == GSR_QA_BTN_JUMP &&
              runtime::ScriptedInput::kDuck == GSR_QA_BTN_DUCK && runtime::ScriptedInput::kUse == GSR_QA_BTN_USE &&
              runtime::ScriptedInput::kAttack2 == GSR_QA_BTN_ATTACK2 && runtime::ScriptedInput::kReload == GSR_QA_BTN_RELOAD &&
              runtime::ScriptedInput::kSprint == GSR_QA_BTN_SPRINT);

// Low nibble of `ray_mat_entity`. The high nibble (surface class) is not provided yet.
constexpr u8 kHitWorld = 1u;
constexpr u8 kHitBrushEntity = 2u;
constexpr u8 kHitNpc = 3u;

// Living characters are solid in the collision world, with ids of -10000 and below
// (see `WorldSimulation::collect_solid_boxes`), so one ray finds walls, doors and people.
constexpr i32 kFirstNpcHitId = -10000;

[[nodiscard]] bool finite(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] f32 finite_or_zero(f32 v) noexcept {
    return std::isfinite(v) ? v : 0.0f;
}

[[nodiscard]] u32 crc32(std::span<const u8> bytes) noexcept {
    static const std::array<u32, 256> table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256u; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1u) : c >> 1u;
            t[i] = c;
        }
        return t;
    }();
    u32 crc = 0xFFFFFFFFu;
    for (const u8 b : bytes) crc = table[(crc ^ b) & 0xFFu] ^ (crc >> 8u);
    return ~crc;
}

[[nodiscard]] u64 cell_hash(u32 map_crc, Vec3 origin) noexcept {
    u64 h = 14695981039346656037ull;
    const auto mix = [&h](u32 v) { h = (h ^ v) * 1099511628211ull; };
    mix(map_crc);
    for (const f32 v : {origin.x, origin.y, origin.z}) {
        mix(static_cast<u32>(static_cast<i32>(std::floor(finite_or_zero(v) / kCellSize))));
    }
    return h;
}

} // namespace

QaSession::~QaSession() {
    if (engine_) engine_->shutdown();
}

Result<bool> QaSession::reset(GsrQaShmSlot& slot) {
    if (engine_) engine_->shutdown();
    engine_ = std::make_unique<runtime::Engine>();
    if (auto res = engine_->initialize(config_.engine); !res) return res.error();
    if (!engine_->has_loaded_world()) return Error{"No map was loaded"};

    map_name_ = engine_->loaded_world_info().map_name;
    map_crc32_ = crc32(engine_->loaded_map_bsp_bytes());
    input_.start(*engine_);
    total_ticks_ = 0;
    level_transitions_ = 0;
    all_solid_ticks_ = 0;
    nan_events_ = 0;
    placed_ = false;
    last_health_ = engine_->player_health();
    done_.clear();
    interactions_ = 0;
    items_taken_ = 0;
    ride_ = {};
    riding_ = false;
    brushes_.reset();
    movers_.reset();
    ignore_initial_state();
    observe(slot);
    return true;
}

bool QaSession::place(GsrQaShmSlot& slot) {
    const Vec3 origin{slot.origin_g[0], slot.origin_g[1], slot.origin_g[2]};
    const Vec3 velocity{slot.velocity_g[0], slot.velocity_g[1], slot.velocity_g[2]};
    const f32 yaw = slot.view_angles_deg[0];
    const f32 pitch = slot.view_angles_deg[1];
    const bool usable = finite(origin) && finite(velocity) && std::isfinite(yaw) && std::isfinite(pitch);
    if (usable) {
        engine_->place_player_goldsrc(origin, velocity, (slot.button_mask & GSR_QA_BTN_DUCK) != 0u);
        input_.look((90.0f - yaw) / kRadToDeg, -pitch / kRadToDeg);
        last_health_ = engine_->player_health();
        placed_ = true;
        // What the player did before has nothing to do with the new place.
        all_solid_ticks_ = 0;
        ride_ = {};
        riding_ = false;
        brushes_.reset();
    }
    observe(slot);
    return usable;
}

void QaSession::ignore_initial_state() {
    // Doors that start open and similar are not the player's work. A map is reloaded on every visit.
    keys_.clear();
    engine_->world_sim().append_interaction_keys({}, 1e9f, keys_);
    for (const u32 key : keys_) done_.insert((static_cast<u64>(map_crc32_) << 32u) | key);
}

void QaSession::track_interactions() {
    keys_.clear();
    engine_->world_sim().append_interaction_keys(engine_->player().origin_goldsrc(), kInteractionRange, keys_);
    for (const u32 key : keys_) {
        if (!done_.insert((static_cast<u64>(map_crc32_) << 32u) | key).second) continue;
        (key >= kFirstPickupKey ? items_taken_ : interactions_) += 1u;
    }
}

void QaSession::track_map_change() {
    const auto& info = engine_->loaded_world_info();
    if (info.map_name == map_name_) return;
    map_name_ = info.map_name;
    map_crc32_ = crc32(engine_->loaded_map_bsp_bytes());
    level_transitions_ += 1u;
    ignore_initial_state();
}

i32 QaSession::platform_under_player() const {
    const auto& player = engine_->player();
    if (!player.is_on_ground() || player.is_noclip()) return 0;
    const Vec3 at = player.origin_goldsrc();
    const auto below = engine_->collision().trace_hull(at, {at.x, at.y, at.z - 2.0f}, player.is_crouching() ? 3u : 1u);
    return below.fraction < 1.0f ? std::max(0, below.hit_entity_id) : 0;
}

Vec3 QaSession::platform_carry(i32 platform, Vec3 at) const {
    const auto& sim = engine_->world_sim();
    const Vec3 shift = sim.entity_frame_delta(platform);
    Vec3 turn = sim.entity_angle_delta_deg(platform);
    if (std::abs(turn.y) < 1e-5f) turn.y = sim.entity_yaw_delta(platform) * kRadToDeg;
    const Vec3 pivot = sim.entity_world_pivot(platform);
    return physics::compute_3axis_rider_carry_goldsrc(
        at, {{pivot.x - shift.x, pivot.y - shift.y, pivot.z - shift.z}, shift, turn});
}

// The direction the player presses, with a length of up to one.
static Vec3 pressed_direction(const physics::MoveCommand& cmd) {
    Vec3 wish{cmd.forward * std::sin(cmd.yaw) + cmd.right * std::cos(cmd.yaw),
              cmd.forward * std::cos(cmd.yaw) - cmd.right * std::sin(cmd.yaw), 0.0f};
    if (const f32 len = std::sqrt(wish.x * wish.x + wish.y * wish.y); len > 1.0f) wish = {wish.x / len, wish.y / len, 0.0f};
    return wish;
}

void QaSession::track_ride(const physics::MoveCommand& cmd, i32 platform, Vec3 from, Vec3 velocity_before, f32 dt) {
    const auto& player = engine_->player();
    const Vec3 to = player.origin_goldsrc();
    const Vec3 wish = pressed_direction(cmd);
    if (ride_.flying()) {
        if (player.is_on_ground()) {
            ride_.land();
        } else {
            ride_.fly(from, to, platform_carry(jumped_off_, from), wish, dt);
        }
    }

    riding_ = false;
    if (platform <= 0) return ride_.off();
    const Vec3 carry = platform_carry(platform, from);
    riding_ = std::abs(carry.x) + std::abs(carry.y) + std::abs(carry.z) > 1e-5f;
    const f32 ahead = std::sqrt(carry.x * carry.x + carry.y * carry.y);
    if (ahead < 1e-5f) return ride_.off();
    if (player.last_events().jumped) {
        // A long jump has its own speed in the direction of view, so it says nothing about the platform.
        jumped_off_ = platform;
        if (player.last_events().long_jumped) return ride_.off();
        // Nothing may stop the player in the first moments, neither the map nor a wall of the platform.
        constexpr f32 kAhead = 5.0f; // ticks
        const auto way = engine_->collision().trace_hull(
            to, {to.x + (carry.x + velocity_before.x * dt) * kAhead, to.y + (carry.y + velocity_before.y * dt) * kAhead, to.z},
            player.is_crouching() ? 3u : 1u);
        return way.fraction < 1.0f ? ride_.off() : ride_.jump(velocity_before, carry, wish, dt);
    }

    // A player may be held back by the map itself or by a character (ids of 0 and below), never by a door or barrier.
    const f32 look = kHeldRange / ahead;
    const auto hit = engine_->collision().trace_hull(
        to, {to.x + carry.x * look, to.y + carry.y * look, to.z}, player.is_crouching() ? 3u : 1u);
    RideWatch::Tick tick{};
    tick.from = from;
    tick.to = to;
    tick.velocity = player.velocity_goldsrc();
    tick.carry = carry;
    tick.dt = dt;
    tick.on_ground = player.is_on_ground();
    tick.held = (hit.fraction < 1.0f || hit.start_solid) && hit.hit_entity_id <= 0;
    ride_.ride(tick);
}

bool QaSession::has_room(const world::BrushProbe& b, int axis, f32 sign) const {
    constexpr f32 kStart = 0.6f; // the engine keeps crates half a unit away from walls
    const Vec3 mid{(b.mins.x + b.maxs.x) * 0.5f, (b.mins.y + b.maxs.y) * 0.5f, (b.mins.z + b.maxs.z) * 0.5f};
    const f32 half_side = (axis == 0 ? b.maxs.y - b.mins.y : b.maxs.x - b.mins.x) * 0.5f - 1.0f;
    const f32 face = (axis == 0 ? (sign > 0.0f ? b.maxs.x : b.mins.x) : (sign > 0.0f ? b.maxs.y : b.mins.y)) + sign * kStart;
    for (const f32 side : {-1.0f, 0.0f, 1.0f}) {
        for (const f32 z : {b.mins.z + 1.0f, mid.z, b.maxs.z - 1.0f}) {
            const Vec3 start = axis == 0 ? Vec3{face, mid.y + side * half_side, z} : Vec3{mid.x + side * half_side, face, z};
            const Vec3 end = axis == 0 ? Vec3{start.x + sign * BrushWatch::kRoom, start.y, z}
                                       : Vec3{start.x, start.y + sign * BrushWatch::kRoom, z};
            const auto hit = engine_->collision().trace_hull(start, end, 0u);
            if (hit.start_solid || hit.all_solid || hit.fraction < 1.0f) return false;
        }
    }
    // Crates move as boxes. So a round barrel, or the handle of a door between those points, is in the way as well.
    Vec3 lo{b.mins.x + 1.0f, b.mins.y + 1.0f, b.mins.z + 1.0f};
    Vec3 hi{b.maxs.x - 1.0f, b.maxs.y - 1.0f, b.maxs.z - 1.0f};
    const f32 far_side = face + sign * BrushWatch::kRoom;
    (axis == 0 ? lo.x : lo.y) = std::min(face, far_side);
    (axis == 0 ? hi.x : hi.y) = std::max(face, far_side);
    const auto& solids = engine_->collision().dynamic_solids();
    return std::none_of(solids.begin(), solids.end(), [&](const auto& s) {
        return s.entity_id != b.id && std::abs(s.hull_turn_radians) < 1e-4f && s.mins_goldsrc.x < hi.x && s.maxs_goldsrc.x > lo.x &&
               s.mins_goldsrc.y < hi.y && s.maxs_goldsrc.y > lo.y && s.mins_goldsrc.z < hi.z && s.maxs_goldsrc.z > lo.z;
    });
}

void QaSession::track_brushes(const physics::MoveCommand& cmd, Vec3 from, int clip_before, f32 dt) {
    const auto& player = engine_->player();
    probes_.clear();
    engine_->world_sim().probe_brushes(player.origin_goldsrc(), kBrushRange, probes_);
    if (probes_.empty()) return;
    for (auto& b : probes_) {
        if (!b.broken) continue;
        const auto& solids = engine_->collision().dynamic_solids();
        b.blocks = std::any_of(solids.begin(), solids.end(), [&](const auto& box) { return box.entity_id == b.id; });
    }

    BrushWatch::Player p{};
    p.from = from;
    p.to = player.origin_goldsrc();
    p.eye = physics::BspCollisionWorld::yup_to_goldsrc(player.eye_position_yup());
    p.look = {std::cos(cmd.pitch) * std::sin(cmd.yaw), std::cos(cmd.pitch) * std::cos(cmd.yaw), std::sin(cmd.pitch)};
    p.wish = pressed_direction(cmd);
    p.half_height = player.is_crouching() ? 18.0f : 36.0f;
    p.dt = dt;
    p.on_ground = player.is_on_ground() && player.water_level() == 0;
    p.use = cmd.use;

    const auto& weapons = engine_->weapons();
    if (cmd.fire && weapons.has_active_weapon()) {
        const auto weapon = weapons.active_weapon();
        const int shots = clip_before - weapons.slot(weapon).clip;
        const bool bullets = weapon == world::WeaponId::Handgun9mm || weapon == world::WeaponId::Magnum357 ||
                             weapon == world::WeaponId::Shotgun || weapon == world::WeaponId::Mp5;
        const bool crowbar = weapon == world::WeaponId::Crowbar;
        if (crowbar || (bullets && shots > 0)) {
            const f32 reach = crowbar ? kCrowbarReach : kBrushRange;
            const Vec3 end{p.eye.x + p.look.x * reach, p.eye.y + p.look.y * reach, p.eye.z + p.look.z * reach};
            const auto hit = engine_->collision().trace_hull(p.eye, end, 0u);
            if (hit.fraction < 1.0f && hit.hit_entity_id > 0) {
                p.hit_id = hit.hit_entity_id;
                p.hits = crowbar ? dt * kCrowbarHitsPerSecond : static_cast<f32>(shots);
            }
        }
    }
    brushes_.tick(p, probes_, [this](const world::BrushProbe& b, int axis, f32 sign) { return has_room(b, axis, sign); });
}

void QaSession::track_movers(f32 dt) {
    mover_probes_.clear();
    engine_->world_sim().probe_movers(mover_probes_);
    movers_.tick(engine_->player().origin_goldsrc(), dt, mover_probes_, [this](i32 id) -> const std::vector<world::MoverLink>& {
        links_.clear();
        engine_->world_sim().movers_behind(id, links_);
        return links_;
    });
}

void QaSession::step(GsrQaShmSlot& slot) {
    runtime::ScriptedInput input{};
    input.forward = slot.forward_move;
    input.side = slot.side_move;
    input.up = slot.up_move;
    input.delta_yaw_deg = slot.delta_yaw_deg;
    input.delta_pitch_deg = slot.delta_pitch_deg;
    input.buttons = slot.button_mask;
    input.weapon_slot = slot.weapon_select;
    const physics::MoveCommand cmd = input_.begin(*engine_, input);

    const f32 dt = std::isfinite(slot.fixed_dt) && slot.fixed_dt > 0.0f ? std::min(slot.fixed_dt, 0.05f) : 0.01f;
    const u32 ticks = std::clamp(slot.step_ticks, 1u, kMaxTicksPerStep);
    f32 played = 0.0f;
    for (u32 i = 0; i < ticks && !engine_->is_player_dead(); ++i) {
        const i32 platform = platform_under_player();
        const Vec3 from = engine_->player().origin_goldsrc();
        const Vec3 velocity_before = engine_->player().velocity_goldsrc();
        const u32 maps_before = level_transitions_;
        const auto& weapons = engine_->weapons();
        const int clip_before = weapons.has_active_weapon() ? weapons.slot(weapons.active_weapon()).clip : 0;
        engine_->step_player(cmd, dt);
        total_ticks_ += 1u;
        track_map_change();

        const auto& player = engine_->player();
        const Vec3 origin = player.origin_goldsrc();
        if (!finite(origin) || !finite(player.velocity_goldsrc())) {
            nan_events_ += 1u;
            break;
        }
        const bool wedged = engine_->collision().trace_hull(origin, origin, player.is_crouching() ? 3u : 1u).all_solid;
        all_solid_ticks_ = wedged ? all_solid_ticks_ + 1u : 0u;
        if (level_transitions_ != maps_before) {
            ride_.off();
            ride_.land();
            riding_ = false;
            brushes_.reset();
            movers_.reset();
            played = 0.0f;
            continue;
        }
        track_ride(cmd, platform, from, velocity_before, dt);
        track_brushes(cmd, from, clip_before, dt);
        played += dt;
    }
    track_movers(played);
    track_interactions();
    observe(slot);
}

void QaSession::observe(GsrQaShmSlot& slot) {
    const auto& player = engine_->player();
    const auto& weapons = engine_->weapons();
    const Vec3 origin = player.origin_goldsrc();
    const Vec3 velocity = player.velocity_goldsrc();
    const int health = engine_->player_health();

    slot.total_sim_ticks = total_ticks_;
    const f32 origin_g[3] = {origin.x, origin.y, origin.z};
    const f32 velocity_g[3] = {velocity.x, velocity.y, velocity.z};
    std::memcpy(slot.origin_g, origin_g, sizeof(origin_g));
    std::memcpy(slot.velocity_g, velocity_g, sizeof(velocity_g));
    slot.view_angles_deg[0] = std::remainder(90.0f - input_.yaw() * kRadToDeg, 360.0f);
    slot.view_angles_deg[1] = -input_.pitch() * kRadToDeg;
    slot.health = health;
    slot.armor = engine_->player_armor();
    slot.active_weapon_id = 0u; // 0 = none, otherwise WeaponId + 1
    slot.active_clip = 0;
    slot.active_reserve = 0;
    if (weapons.has_active_weapon()) {
        const auto& active = weapons.slot(weapons.active_weapon());
        slot.active_weapon_id = static_cast<u32>(weapons.active_weapon()) + 1u;
        slot.active_clip = active.clip;
        slot.active_reserve = active.reserve;
    }
    slot.owned_weapons_mask = 0u;
    for (u32 i = 0; i < static_cast<u32>(world::WeaponId::Count) && i < 32u; ++i) {
        if (weapons.slot(static_cast<world::WeaponId>(i)).owned) slot.owned_weapons_mask |= 1u << i;
    }

    u32 loco = 0u;
    if (player.is_on_ground()) loco |= GSR_QA_LOCO_ON_GROUND;
    if (player.is_crouching()) loco |= GSR_QA_LOCO_DUCKING;
    if (player.is_on_ladder()) loco |= GSR_QA_LOCO_ON_LADDER;
    if (player.water_level() > 0) loco |= GSR_QA_LOCO_IN_WATER;
    if (engine_->world_sim().player_has_suit()) loco |= GSR_QA_LOCO_HAS_SUIT;
    if (riding_) loco |= GSR_QA_LOCO_ON_MOVING_PLATFORM;
    slot.locomotion_flags = loco;

    slot.step_extrinsic_reward = 0.0f; // rewards are defined by the trainer
    slot.damage_dir_rad = 0.0f;
    slot.damage_amount = static_cast<f32>(std::max(0, last_health_ - health));
    last_health_ = health;

    std::string stem = map_name_;
    if (const auto dot = stem.rfind('.'); dot != std::string::npos) stem.resize(dot);
    std::memset(slot.map_stem, 0, sizeof(slot.map_stem));
    std::memcpy(slot.map_stem, stem.data(), std::min(stem.size(), sizeof(slot.map_stem) - 1u));
    slot.spatial_cell_hash = cell_hash(map_crc32_, origin);
    slot.map_crc32 = map_crc32_;

    slot.taint_flags = nan_events_ > 0u ? GSR_QA_TAINT_NAN_OR_INF_STATE : GSR_QA_TAINT_NONE;
    if (placed_) slot.taint_flags |= GSR_QA_TAINT_FORCED_NOCLIP_OR_CHEAT;
    slot.level_transition_count = level_transitions_;
    slot.all_solid_ticks = all_solid_ticks_;
    slot.nan_or_inf_events = nan_events_;
    slot.platform_drift_speed_ups = ride_.take_slide();
    slot.platform_jump_loss_ups = ride_.take_jump_loss();
    slot.stuck_crate_count = brushes_.counts().stuck_crates;
    slot.broken_but_there_count = brushes_.counts().broken_but_there;
    slot.broke_wrongly_count = brushes_.counts().broke_wrongly;
    slot.did_not_break_count = brushes_.counts().did_not_break;
    slot.dead_button_count = movers_.counts().dead_buttons;
    slot.stopped_mover_count = movers_.counts().stopped_movers;
    slot.left_button_count = movers_.counts().left_buttons;
    slot.interaction_count = interactions_;
    slot.items_taken_count = items_taken_;
    slot.hud_scope_quads_drawn = 1u; // nothing is rendered, so render checks must stay quiet

    slot.slot_flags = GSR_QA_SLOT_HAS_RAYGRID | GSR_QA_SLOT_WORKER_READY | GSR_QA_SLOT_CAN_PLACE;
    if (engine_->is_player_dead() || nan_events_ > 0u) slot.slot_flags |= GSR_QA_SLOT_EPISODE_DONE;
    if (nan_events_ == 0u && slot.skip_view == 0u) cast_rays(slot);
}

void QaSession::cast_rays(GsrQaShmSlot& slot) const {
    const auto& collision = engine_->collision();
    const Vec3 eye = physics::BspCollisionWorld::yup_to_goldsrc(engine_->player().eye_position_yup());

    const u32 stride = std::clamp(config_.ray_stride, 1u, 4u);

    for (u32 y = 0; y < GSR_QA_RAY_H; y += stride) {
        const u32 y_end = std::min(y + stride, GSR_QA_RAY_H);
        const f32 v = (static_cast<f32>(y + y_end) * 0.5f) / static_cast<f32>(GSR_QA_RAY_H) - 0.5f;
        const f32 pitch = input_.pitch() - v * kFovY; // row 0 is the top
        for (u32 x = 0; x < GSR_QA_RAY_W; x += stride) {
            const u32 x_end = std::min(x + stride, GSR_QA_RAY_W);
            const f32 u = (static_cast<f32>(x + x_end) * 0.5f) / static_cast<f32>(GSR_QA_RAY_W) - 0.5f;
            const f32 yaw = input_.yaw() + u * kFovX; // column 0 is the left
            const Vec3 dir{std::cos(pitch) * std::sin(yaw), std::cos(pitch) * std::cos(yaw), std::sin(pitch)};
            const Vec3 end{eye.x + dir.x * kRayRange, eye.y + dir.y * kRayRange, eye.z + dir.z * kRayRange};

            const auto hit = collision.trace_hull(eye, end, 0u);
            const f32 fraction = std::clamp(finite_or_zero(hit.fraction), 0.0f, 1.0f);
            u8 kind = 0u;
            if (fraction < 1.0f) {
                kind = hit.hit_entity_id >= 0 ? kHitBrushEntity : (hit.hit_entity_id <= kFirstNpcHitId ? kHitNpc : kHitWorld);
            }
            const auto depth = static_cast<u16>(std::lround(fraction * 65535.0f));
            for (u32 yy = y; yy < y_end; ++yy) {
                for (u32 xx = x; xx < x_end; ++xx) {
                    slot.ray_depth_q16[yy][xx] = depth;
                    slot.ray_mat_entity[yy][xx] = kind;
                }
            }
        }
    }
}

} // namespace gsr::qa

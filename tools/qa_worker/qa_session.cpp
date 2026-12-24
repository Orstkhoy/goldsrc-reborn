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
    yaw_rad_ = engine_->loaded_world_info().spawn_yaw_radians;
    pitch_rad_ = 0.0f;
    total_ticks_ = 0;
    level_transitions_ = 0;
    all_solid_ticks_ = 0;
    nan_events_ = 0;
    last_health_ = engine_->player_health();
    observe(slot);
    return true;
}

void QaSession::track_map_change() {
    const auto& info = engine_->loaded_world_info();
    if (info.map_name == map_name_) return;
    map_name_ = info.map_name;
    map_crc32_ = crc32(engine_->loaded_map_bsp_bytes());
    level_transitions_ += 1u;
}

void QaSession::step(GsrQaShmSlot& slot) {
    const u32 buttons = slot.button_mask;
    const auto held = [buttons](u32 bit) { return (buttons & bit) != 0u; };

    // The slot uses GoldSrc angles: counter-clockwise yaw, and positive pitch looks down.
    yaw_rad_ = std::remainder(yaw_rad_ - finite_or_zero(slot.delta_yaw_deg) / kRadToDeg, 2.0f * kPi);
    pitch_rad_ = std::clamp(pitch_rad_ - finite_or_zero(slot.delta_pitch_deg) / kRadToDeg, -1.5f, 1.5f);

    physics::MoveCommand cmd{};
    cmd.forward = std::clamp(finite_or_zero(slot.forward_move), -1.0f, 1.0f);
    cmd.right = std::clamp(finite_or_zero(slot.side_move), -1.0f, 1.0f);
    cmd.up = std::clamp(finite_or_zero(slot.up_move), -1.0f, 1.0f);
    cmd.yaw = yaw_rad_;
    cmd.pitch = pitch_rad_;
    cmd.jump = held(GSR_QA_BTN_JUMP);
    cmd.crouch = held(GSR_QA_BTN_DUCK);
    cmd.sprint = held(GSR_QA_BTN_SPRINT);
    cmd.use = held(GSR_QA_BTN_USE);
    cmd.fire = held(GSR_QA_BTN_ATTACK1);
    cmd.alt_fire = held(GSR_QA_BTN_ATTACK2);
    cmd.reload = held(GSR_QA_BTN_RELOAD);
    if (slot.weapon_select != 0u) engine_->select_weapon_slot(slot.weapon_select);

    const f32 dt = std::isfinite(slot.fixed_dt) && slot.fixed_dt > 0.0f ? std::min(slot.fixed_dt, 0.05f) : 0.01f;
    const u32 ticks = std::clamp(slot.step_ticks, 1u, kMaxTicksPerStep);
    for (u32 i = 0; i < ticks && !engine_->is_player_dead(); ++i) {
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
    }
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
    slot.view_angles_deg[0] = std::remainder(90.0f - yaw_rad_ * kRadToDeg, 360.0f);
    slot.view_angles_deg[1] = -pitch_rad_ * kRadToDeg;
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
    slot.level_transition_count = level_transitions_;
    slot.all_solid_ticks = all_solid_ticks_;
    slot.nan_or_inf_events = nan_events_;
    slot.hud_scope_quads_drawn = 1u; // nothing is rendered, so render checks must stay quiet

    slot.slot_flags = GSR_QA_SLOT_HAS_RAYGRID | GSR_QA_SLOT_WORKER_READY;
    if (engine_->is_player_dead() || nan_events_ > 0u) slot.slot_flags |= GSR_QA_SLOT_EPISODE_DONE;
    if (nan_events_ == 0u) cast_rays(slot);
}

void QaSession::cast_rays(GsrQaShmSlot& slot) const {
    const auto& collision = engine_->collision();
    const Vec3 eye = physics::BspCollisionWorld::yup_to_goldsrc(engine_->player().eye_position_yup());

    const u32 stride = std::clamp(config_.ray_stride, 1u, 4u);

    for (u32 y = 0; y < GSR_QA_RAY_H; y += stride) {
        const u32 y_end = std::min(y + stride, GSR_QA_RAY_H);
        const f32 v = (static_cast<f32>(y + y_end) * 0.5f) / static_cast<f32>(GSR_QA_RAY_H) - 0.5f;
        const f32 pitch = pitch_rad_ - v * kFovY; // row 0 is the top
        for (u32 x = 0; x < GSR_QA_RAY_W; x += stride) {
            const u32 x_end = std::min(x + stride, GSR_QA_RAY_W);
            const f32 u = (static_cast<f32>(x + x_end) * 0.5f) / static_cast<f32>(GSR_QA_RAY_W) - 0.5f;
            const f32 yaw = yaw_rad_ + u * kFovX; // column 0 is the left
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

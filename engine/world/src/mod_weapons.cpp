#include "gsr/world/mod_weapons.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace gsr::world {

namespace {

constexpr f32 kGrenadeThrowS = 0.75f; // Length of the "throw" sequence in v_hegrenade / v_flashbang / v_smokegrenade

[[nodiscard]] bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::string to_lower_ascii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        out.push_back(static_cast<char>(std::tolower(uch)));
    }
    return out;
}

} // namespace

void ModArsenal::set_anim(ModAnimState state) noexcept {
    anim_state_ = state;
    anim_time_ = 0.0f;
    ++anim_serial_;
    if (state == ModAnimState::Attack || state == ModAnimState::AttackAlt) {
        ++attack_serial_;
    }
}

void ModArsenal::set_planting(bool planting) noexcept {
    if (planting != (anim_state_ == ModAnimState::Plant)) {
        set_anim(planting ? ModAnimState::Plant : ModAnimState::Idle);
    }
}

bool ModArsenal::select_best_owned() {
    active_index_ = kInvalidIndex;
    for (const u8 slot_num : {u8{1}, u8{2}, u8{3}, u8{4}, u8{5}}) {
        for (std::size_t i = 0; i < catalog_.size(); ++i) {
            if (slots_[i].owned && catalog_[i].hud_slot == slot_num) {
                return select_by_index(static_cast<u32>(i));
            }
        }
    }
    return false;
}

void ModArsenal::finish_grenade_throw() {
    grenade_throw_timer_ = 0.0f;
    if (active_index_ >= slots_.size() || !slots_[active_index_].owned) {
        return;
    }
    if (slots_[active_index_].reserve > 0) {
        set_anim(ModAnimState::Draw); // Take out the next one
        return;
    }
    slots_[active_index_].owned = false;
    (void)select_best_owned();
}

void ModArsenal::advance_shell_reload(
    const DynamicWeaponDef& def, ModWeaponSlotState& slot, std::string& out_aux_sound
) {
    if (shell_phase_ == 2u && slot.reserve > 0 && slot.clip < def.clip_size) {
        ++slot.clip;
        --slot.reserve;
    }
    if (slot.clip >= def.clip_size || slot.reserve <= 0) {
        reload_timer_ = 0.0f;
        shell_phase_ = 0u;
        set_anim(ModAnimState::ReloadFinish);
        return;
    }
    shell_phase_ = 2u;
    reload_timer_ = def.shell_insert_time;
    set_anim(ModAnimState::ReloadInsert);
    out_aux_sound = def.reload_sound;
}

void ModArsenal::sync_loadout(const std::vector<SyncedWeapon>& weapons, std::string_view active_classname) {
    const u32 server_active = find_by_classname(active_classname);
    const bool is_new_gun = server_active != kInvalidIndex && !slots_[server_active].owned;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const auto it = std::find_if(weapons.begin(), weapons.end(), [&](const SyncedWeapon& w) {
            return iequals_ascii(w.classname, catalog_[i].classname);
        });
        if (it != weapons.end()) {
            (void)give_weapon_with_ammo(it->classname, it->clip, it->reserve, false);
            slots_[i].silenced = it->silenced;
            slots_[i].burst_mode = it->burst_mode;
        } else if (slots_[i].owned && !(i == active_index_ && grenade_throw_timer_ > 0.0f)) {
            (void)remove_weapon(catalog_[i].classname);
        }
    }
    // Follow the server to a gun it just handed out (a purchase), but never undo the player's own switch
    if (is_new_gun || active_index_ == kInvalidIndex) {
        (void)select_by_index(server_active);
    }
}

void ModArsenal::configure(ModProfile profile, std::vector<DynamicWeaponDef> catalog) {
    profile_ = profile;
    catalog_ = std::move(catalog);
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        catalog_[i].id = static_cast<u32>(i);
    }
    slots_.assign(catalog_.size(), ModWeaponSlotState{});
    active_index_ = kInvalidIndex;
    last_active_index_ = kInvalidIndex;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    silencer_target_state_ = false;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    punch_angle_deg_ = {0.0f, 0.0f};
    shots_fired_ = 0;
    kick_dir_ = 1;
    grenade_pin_pulled_ = false;
    grenade_throw_timer_ = 0.0f;
    shell_phase_ = 0u;
    pending_aux_sound_.clear();
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    set_anim(ModAnimState::Idle);
    zoom_stage_ = 0u;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    crosshair_gap_ = 6.0f;
    money_ = kStartMoney;
    prev_fire_ = false;
    prev_alt_fire_ = false;
}

void ModArsenal::cancel_active_actions() {
    if (!is_active() || active_index_ >= slots_.size()) return;
    if (grenade_throw_timer_ > 0.0f && slots_[active_index_].reserve <= 0) { // The last one is already in the air
        slots_[active_index_].owned = false;
        (void)select_best_owned();
    }
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    shell_phase_ = 0u;
    grenade_pin_pulled_ = false;
    grenade_throw_timer_ = 0.0f;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    fire_cooldown_ = 0.0f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    punch_angle_deg_ = {0.0f, 0.0f};
    shots_fired_ = 0;
    zoom_stage_ = 0u;
    pending_aux_sound_.clear();
    if (active_index_ < catalog_.size()) accuracy_.reset(catalog_[active_index_].spread_rule);
    set_anim(ModAnimState::Draw);
}

void ModArsenal::reset_loadout(u8 team) {
    slots_.assign(catalog_.size(), ModWeaponSlotState{});
    active_index_ = kInvalidIndex;
    last_active_index_ = kInvalidIndex;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    silencer_target_state_ = false;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    punch_angle_deg_ = {0.0f, 0.0f};
    shots_fired_ = 0;
    kick_dir_ = 1;
    grenade_pin_pulled_ = false;
    grenade_throw_timer_ = 0.0f;
    shell_phase_ = 0u;
    pending_aux_sound_.clear();
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    set_anim(ModAnimState::Draw);
    zoom_stage_ = 0u;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    crosshair_gap_ = 6.0f;
    prev_fire_ = false;
    prev_alt_fire_ = false;

    if (catalog_.empty()) {
        return;
    }

    if (profile_ == ModProfile::CounterStrike) {
        money_ = kStartMoney;
        (void)give_weapon("weapon_knife", false);
        const std::string_view pistol = (team == 1u) ? "weapon_glock18" : "weapon_usp";
        if (!give_weapon(pistol, true)) {
            if (!give_weapon("weapon_knife", true)) {
                slots_[0].owned = true;
                slots_[0].clip = catalog_[0].clip_size;
                slots_[0].reserve = catalog_[0].max_reserve;
                active_index_ = 0u;
            }
        }
        return;
    }

    u32 preferred = kInvalidIndex;
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        const DynamicWeaponDef& def = catalog_[i];
        slots_[i].owned = true;
        slots_[i].clip = def.clip_size;
        slots_[i].reserve = def.max_reserve;
        if (preferred == kInvalidIndex && !def.melee && !def.is_c4) {
            preferred = static_cast<u32>(i);
        }
    }
    active_index_ = (preferred != kInvalidIndex) ? preferred : 0u;
}

u32 ModArsenal::find_by_classname(std::string_view classname) const noexcept {
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        if (iequals_ascii(catalog_[i].classname, classname)) {
            return static_cast<u32>(i);
        }
    }
    return kInvalidIndex;
}

bool ModArsenal::give_weapon(std::string_view classname, bool select_now) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || idx >= slots_.size()) {
        return false;
    }

    const DynamicWeaponDef& def = catalog_[idx];
    ModWeaponSlotState& slot = slots_[idx];
    slot.owned = true;

    if (def.is_grenade || def.is_c4) {
        slot.clip = 0;
        slot.reserve = std::min(def.max_reserve, std::max(1, slot.reserve + 1));
    } else if (def.melee) {
        slot.clip = 0;
        slot.reserve = 0;
    } else {
        slot.clip = def.clip_size;
        slot.reserve = def.max_reserve;
    }

    if (select_now || active_index_ == kInvalidIndex) {
        (void)select_by_index(idx);
    }
    return true;
}

void ModArsenal::set_weapon_alt_flags(std::string_view classname, bool silenced, bool burst_mode) noexcept {
    const u32 idx = find_by_classname(classname);
    if (idx != kInvalidIndex && idx < slots_.size()) {
        slots_[idx].silenced = silenced;
        slots_[idx].burst_mode = burst_mode;
    }
}

bool ModArsenal::give_weapon_with_ammo(
    std::string_view classname,
    i32 clip,
    i32 reserve,
    bool auto_select
) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || idx >= slots_.size()) {
        return false;
    }

    const DynamicWeaponDef& def = catalog_[idx];
    ModWeaponSlotState& slot = slots_[idx];
    slot.owned = true;

    if (def.is_grenade || def.is_c4) {
        slot.clip = 0;
        const int max_r = std::max(1, def.max_reserve);
        slot.reserve = std::clamp(static_cast<int>(reserve), def.is_c4 ? 1 : 0, max_r);
    } else if (def.melee) {
        slot.clip = 0;
        slot.reserve = 0;
    } else {
        slot.clip = std::clamp(static_cast<int>(clip), 0, std::max(0, def.clip_size));
        slot.reserve = std::clamp(static_cast<int>(reserve), 0, std::max(0, def.max_reserve));
    }

    if (auto_select || active_index_ == kInvalidIndex) {
        (void)select_by_index(idx);
    }
    return true;
}

bool ModArsenal::select_by_index(u32 idx) {
    if (idx >= slots_.size() || !slots_[idx].owned) {
        return false;
    }
    if (active_index_ == idx) {
        return true;
    }
    if (grenade_throw_timer_ > 0.0f && active_index_ < slots_.size() && slots_[active_index_].reserve <= 0) {
        slots_[active_index_].owned = false; // Switched away before the last throw finished
    }
    grenade_throw_timer_ = 0.0f;
    if (active_index_ < slots_.size() && slots_[active_index_].owned) {
        last_active_index_ = active_index_;
    }
    active_index_ = idx;
    pending_aux_sound_ = catalog_[idx].melee ? catalog_[idx].draw_sound : std::string{};
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    fire_cooldown_ = 0.25f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    shots_fired_ = 0;
    accuracy_.reset(catalog_[idx].spread_rule);
    grenade_pin_pulled_ = false;
    set_anim(ModAnimState::Draw);
    zoom_stage_ = 0u;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    return true;
}

bool ModArsenal::select_slot(u8 hud_slot) {
    if (hud_slot < 1u || hud_slot > 5u || catalog_.empty()) {
        return false;
    }
    std::vector<u32> candidates;
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        if (slots_[i].owned && catalog_[i].hud_slot == hud_slot) {
            candidates.push_back(static_cast<u32>(i));
        }
    }
    if (candidates.empty()) {
        return false;
    }

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (candidates[i] == active_index_) {
            const u32 next = candidates[(i + 1u) % candidates.size()];
            return select_by_index(next);
        }
    }
    return select_by_index(candidates[0]);
}

void ModArsenal::cycle_weapon(int dir) {
    if (catalog_.empty()) {
        return;
    }
    const int count = static_cast<int>(catalog_.size());
    int cur = (active_index_ < catalog_.size()) ? static_cast<int>(active_index_) : 0;
    const int step_dir = (dir >= 0) ? 1 : -1;
    for (int i = 0; i < count; ++i) {
        cur = (cur + step_dir + count) % count;
        if (slots_[static_cast<std::size_t>(cur)].owned) {
            (void)select_by_index(static_cast<u32>(cur));
            return;
        }
    }
}

bool ModArsenal::select_last_weapon() {
    if (last_active_index_ < slots_.size() &&
        slots_[last_active_index_].owned &&
        last_active_index_ != active_index_) {
        return select_by_index(last_active_index_);
    }
    return false;
}

bool ModArsenal::remove_weapon(std::string_view classname) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || !slots_[idx].owned) {
        return false;
    }
    slots_[idx].owned = false;
    slots_[idx].clip = 0;
    slots_[idx].reserve = 0;
    if (active_index_ == idx) {
        reload_timer_ = 0.0f;
        silencer_timer_ = 0.0f;
        burst_remaining_ = 0;
        burst_timer_ = 0.0f;
        fire_cooldown_ = 0.0f;
        shots_fired_ = 0;
        grenade_pin_pulled_ = false;
        zoom_stage_ = 0u;
        grenade_throw_timer_ = 0.0f;
        (void)select_best_owned();
    }
    return true;
}

bool ModArsenal::drop_active() {
    if (active_index_ >= catalog_.size() || active_index_ >= slots_.size() || !slots_[active_index_].owned) {
        return false;
    }
    const DynamicWeaponDef& def = catalog_[active_index_];
    if (def.melee || def.is_grenade) {
        return false;
    }

    const u32 dropped_idx = active_index_;
    slots_[dropped_idx].owned = false;
    slots_[dropped_idx].clip = 0;
    slots_[dropped_idx].reserve = 0;
    slots_[dropped_idx].silenced = false;
    slots_[dropped_idx].burst_mode = false;
    if (last_active_index_ == dropped_idx) {
        last_active_index_ = kInvalidIndex;
    }

    (void)select_best_owned();
    return true;
}

f32 ModArsenal::compute_spread(
    const DynamicWeaponDef& def,
    const ModWeaponSlotState& slot,
    f32 move_speed_ups,
    bool on_ground,
    bool crouching
) const noexcept {
    if (def.spread_rule != nullptr) {
        const CsStance stance{move_speed_ups, on_ground, crouching, slot.silenced || slot.burst_mode, zoom_stage_ > 0u};
        return cs_spread(*def.spread_rule, stance, accuracy_.inaccuracy(*def.spread_rule));
    }
    const f32 speed_factor = std::clamp(move_speed_ups / 250.0f, 0.0f, 1.25f);
    f32 spread = def.base_spread
                 + speed_factor * def.move_spread
                 + (on_ground ? 0.0f : def.air_spread)
                 + recoil_kick_ * 0.45f
                 + static_cast<f32>(std::min(shots_fired_, 12)) * (def.base_spread * 0.16f);
    if (crouching && on_ground) {
        spread *= std::clamp(def.crouch_spread_scale, 0.25f, 1.0f);
    }
    if (zoom_stage_ > 0u) {
        spread *= (zoom_stage_ == 2u) ? 0.15f : 0.30f;
    }
    if (slot.silenced) {
        spread *= 0.85f;
    }
    return std::max(0.0f, spread);
}

f32 ModArsenal::take_shot_spread(
    const DynamicWeaponDef& def,
    const ModWeaponSlotState& slot,
    f32 move_speed_ups,
    bool on_ground,
    bool crouching
) noexcept {
    const f32 spread = compute_spread(def, slot, move_speed_ups, on_ground, crouching);
    if (def.spread_rule != nullptr) accuracy_.shot(*def.spread_rule);
    return spread;
}

void ModArsenal::drop_punch_angle(f32 dt) noexcept {
    // Authentic GoldSrc PM_DropPunchAngle spring decay (pm_shared.c:1158):
    // len -= (10.0 + len * 0.5) * frametime
    const f32 len = std::sqrt(
        punch_angle_deg_.x * punch_angle_deg_.x +
        punch_angle_deg_.y * punch_angle_deg_.y
    );
    if (len <= 1e-4f) {
        punch_angle_deg_ = {0.0f, 0.0f};
        return;
    }
    const f32 next_len = std::max(0.0f, len - (10.0f + len * 0.5f) * dt);
    const f32 scale = next_len / len;
    punch_angle_deg_.x *= scale;
    punch_angle_deg_.y *= scale;
}

void ModArsenal::apply_kickback(
    const DynamicWeaponDef& def,
    bool silenced,
    f32 move_speed_ups,
    bool on_ground,
    bool crouching
) noexcept {
    if (def.melee || def.is_grenade || def.is_c4) {
        return;
    }
    const KickBackParams& kb = def.kickback;
    f32 stance_mult = 1.0f;
    if (!on_ground) {
        stance_mult = 1.65f;
    } else if (crouching) {
        stance_mult = 0.72f;
    } else if (move_speed_ups > 90.0f) {
        stance_mult = 1.22f;
    }
    if (silenced) {
        stance_mult *= 0.88f;
    }

    const int n = shots_fired_;
    f32 up_kick = kb.up_base;
    f32 lat_kick = kb.lateral_base;
    if (n > 1) {
        up_kick += static_cast<f32>(n - 1) * kb.up_modifier;
        lat_kick += static_cast<f32>(n - 1) * kb.lateral_modifier;
    }
    up_kick *= stance_mult;
    lat_kick *= stance_mult;

    punch_angle_deg_.x = std::min(kb.up_max * stance_mult, punch_angle_deg_.x + up_kick);
    punch_angle_deg_.y = std::clamp(
        punch_angle_deg_.y + static_cast<f32>(kick_dir_) * lat_kick,
        -kb.lateral_max * stance_mult,
         kb.lateral_max * stance_mult
    );

    // CS 1.6 horizontal spray direction flip: 1 / (direction_change + 1) chance per shot
    kick_rng_ = kick_rng_ * 1664525u + 1013904223u;
    const u32 mod_div = static_cast<u32>(kb.direction_change) + 1u;
    if (((kick_rng_ >> 16u) % mod_div) == 0u) {
        kick_dir_ = -kick_dir_;
    }
}

bool ModArsenal::step(
    bool fire_pressed,
    bool reload_pressed,
    bool alt_fire_pressed,
    f32 move_speed_ups,
    bool on_ground,
    f32 dt,
    ModFireEvent& out_fire,
    std::string& out_aux_sound,
    bool crouching
) {
    if (!std::isfinite(dt) || dt < 0.0f) {
        dt = 0.0f;
    }
    dt = std::clamp(dt, 0.0f, 0.05f);
    if (!std::isfinite(move_speed_ups) || move_speed_ups < 0.0f) {
        move_speed_ups = 0.0f;
    }

    out_aux_sound.clear();
    out_aux_sound.swap(pending_aux_sound_);
    out_fire = ModFireEvent{};

    const bool fire_just_pressed = fire_pressed && !prev_fire_;
    const bool alt_just_pressed = alt_fire_pressed && !prev_alt_fire_;
    prev_fire_ = fire_pressed;
    prev_alt_fire_ = alt_fire_pressed;

    drop_punch_angle(dt);
    accuracy_.step(fire_pressed || burst_remaining_ > 0, dt);

    if (active_index_ >= catalog_.size() || !slots_[active_index_].owned) {
        shots_fired_ = 0;
        grenade_pin_pulled_ = false;
        return false;
    }

    const DynamicWeaponDef& def = catalog_[active_index_];
    ModWeaponSlotState& slot = slots_[active_index_];
    const bool uses_clip = (!def.melee && !def.is_grenade && !def.is_c4 && def.clip_size > 0);

    anim_time_ += dt;
    fire_cooldown_ = std::max(0.0f, fire_cooldown_ - dt);
    muzzle_flash_timer_ = std::max(0.0f, muzzle_flash_timer_ - dt);
    recoil_kick_ = std::max(0.0f, recoil_kick_ - dt * 0.30f);

    if (!fire_pressed && fire_cooldown_ <= 0.0f && burst_remaining_ == 0 && shots_fired_ > 0) {
        shots_fired_ = 0;
    }

    // Classic GoldSrc walk bobbing
    const f32 target_amp = (on_ground && move_speed_ups > 20.0f)
                               ? std::clamp(move_speed_ups / 260.0f, 0.0f, 1.0f)
                               : 0.0f;
    bob_amp_ += (target_amp - bob_amp_) * (1.0f - std::exp(-10.0f * dt));
    if (bob_amp_ > 0.01f) {
        bob_phase_ += dt * (7.5f + bob_amp_ * 3.5f);
    }

    if (def.is_c4) {
        if (anim_state_ == ModAnimState::Draw && fire_cooldown_ <= 0.0f && anim_time_ > 0.35f) {
            set_anim(ModAnimState::Idle);
        }
        return false;
    }

    // Update dynamic CS crosshair gap in pixels
    const f32 live_spread = compute_spread(def, slot, move_speed_ups, on_ground, crouching);
    const f32 punch_mag = std::sqrt(
        punch_angle_deg_.x * punch_angle_deg_.x +
        punch_angle_deg_.y * punch_angle_deg_.y
    );
    const f32 target_gap = std::clamp(
        4.0f + live_spread * 165.0f + recoil_kick_ * 55.0f + punch_mag * 2.2f,
        4.0f,
        36.0f
    );
    crosshair_gap_ += (target_gap - crosshair_gap_) * (1.0f - std::exp(-16.0f * dt));

    // 0. Let the throw animation play out before the next grenade or gun comes up
    if (grenade_throw_timer_ > 0.0f) {
        grenade_throw_timer_ -= dt;
        if (grenade_throw_timer_ <= 0.0f) {
            finish_grenade_throw();
        }
        return false;
    }

    // 1. Silencer attach/detach transition
    if (silencer_timer_ > 0.0f) {
        silencer_timer_ -= dt;
        if (silencer_timer_ <= 0.0f) {
            silencer_timer_ = 0.0f;
            slot.silenced = silencer_target_state_;
            set_anim(ModAnimState::Idle);
        }
        return false;
    }

    // 2. Reload completion (a loaded shotgun can fire in the middle of loading shells)
    if (reload_timer_ > 0.0f && shell_phase_ != 0u && fire_just_pressed && slot.clip > 0) {
        reload_timer_ = 0.0f;
        shell_phase_ = 0u;
    }
    if (reload_timer_ > 0.0f) {
        reload_timer_ -= dt;
        if (reload_timer_ <= 0.0f && shell_phase_ != 0u) {
            advance_shell_reload(def, slot, out_aux_sound);
        } else if (reload_timer_ <= 0.0f) {
            reload_timer_ = 0.0f;
            const int need = def.clip_size - slot.clip;
            const int take = std::min(need, slot.reserve);
            slot.clip += take;
            slot.reserve -= take;
            shots_fired_ = 0;
            set_anim(ModAnimState::Idle);
        }
        return false;
    }

    // 3. Pending 3-round burst follow-up shots (Glock-18 / FAMAS)
    if (burst_remaining_ > 0) {
        burst_timer_ -= dt;
        if (burst_timer_ <= 0.0f) {
            if (uses_clip && slot.clip > 0) {
                const f32 spread = take_shot_spread(def, slot, move_speed_ups, on_ground, crouching);
                --slot.clip;
                --burst_remaining_;
                ++shots_fired_;
                burst_timer_ = (burst_remaining_ > 0) ? 0.06f : 0.0f;
                if (burst_remaining_ == 0) {
                    fire_cooldown_ = 0.34f;
                }
                muzzle_flash_timer_ = 0.05f;
                recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick * 1.15f);
                set_anim(ModAnimState::Attack);

                out_fire.weapon_id = def.id;
                out_fire.classname = def.classname;
                out_fire.melee = false;
                out_fire.is_alt_fire = false;
                out_fire.silenced = slot.silenced;
                out_fire.is_grenade = false;
                out_fire.pellets = def.pellets;
                out_fire.damage = def.damage;
                out_fire.armor_penetration = def.armor_penetration;
                out_fire.spread = spread * (def.spread_rule != nullptr ? 1.0f : 1.25f);
                out_fire.range = def.range;
                out_fire.range_modifier = def.range_modifier;
                out_fire.recoil_kick = def.recoil_kick * 1.15f;
                out_fire.penetration_power = def.penetration_power;
                out_fire.penetration_distance = def.penetration_distance;
                out_fire.punch_angle_deg = punch_angle_deg_;
                out_fire.fire_sound = def.fire_sound;
                out_fire.hit_sound = def.hit_sound;
                apply_kickback(def, slot.silenced, move_speed_ups, on_ground, crouching);
                return true;
            }
            burst_remaining_ = 0;
            burst_timer_ = 0.0f;
        }
        return false;
    }

    // 3b. CS 1.6 Grenade Pin-Pull Hold-and-Release:
    // Holding fire pulls the pin and primes the grenade; releasing fire throws it!
    if (def.is_grenade && grenade_pin_pulled_) {
        if (fire_pressed) {
            return false;
        }
        grenade_pin_pulled_ = false;
        if (slot.reserve <= 0) {
            return false;
        }
        --slot.reserve;
        fire_cooldown_ = def.fire_interval;
        recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick);
        set_anim(ModAnimState::Throw);
        grenade_throw_timer_ = kGrenadeThrowS;

        out_fire.weapon_id = def.id;
        out_fire.classname = def.classname;
        out_fire.melee = false;
        out_fire.is_alt_fire = false;
        out_fire.silenced = false;
        out_fire.is_grenade = true;
        out_fire.pellets = 1;
        out_fire.damage = def.damage;
        out_fire.armor_penetration = def.armor_penetration;
        out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground, crouching);
        out_fire.range = def.range;
        out_fire.recoil_kick = def.recoil_kick;
        out_fire.fire_sound = def.fire_sound;
        out_fire.hit_sound = def.hit_sound;
        return true;
    }

    // 4. Start manual reload or auto-reload on empty clip
    const bool wants_reload =
        (reload_pressed && fire_cooldown_ <= 0.0f) ||
        (uses_clip && fire_pressed && slot.clip == 0 && slot.reserve > 0 && fire_cooldown_ <= 0.0f);
    if (wants_reload && uses_clip && slot.clip < def.clip_size && slot.reserve > 0) {
        zoom_stage_ = 0u;
        burst_remaining_ = 0;
        shots_fired_ = 0;
        accuracy_.reset(def.spread_rule);
        if (def.shell_reload) {
            shell_phase_ = 1u;
            reload_timer_ = def.shell_start_time;
            set_anim(ModAnimState::ReloadStart);
            return false;
        }
        shell_phase_ = 0u;
        reload_timer_ = def.reload_time;
        set_anim(ModAnimState::Reload);
        out_aux_sound = def.reload_sound.empty() ? "sound/weapons/reload1.wav" : def.reload_sound;
        return false;
    }

    // 5. Return transient animations to idle once cooldown finishes
    if ((anim_state_ == ModAnimState::Attack ||
         anim_state_ == ModAnimState::AttackAlt ||
         anim_state_ == ModAnimState::ReloadFinish ||
         anim_state_ == ModAnimState::Draw) &&
        !grenade_pin_pulled_ &&
        fire_cooldown_ <= 0.0f && anim_time_ > 0.35f) {
        set_anim(ModAnimState::Idle);
    }

    // 6. Alt-fire mode handling
    if (alt_just_pressed) {
        switch (def.alt_mode) {
            case WeaponAltMode::SilencerToggle: {
                if (fire_cooldown_ <= 0.0f) {
                    silencer_target_state_ = !slot.silenced;
                    zoom_stage_ = 0u;
                    set_anim(silencer_target_state_ ? ModAnimState::AddSilencer : ModAnimState::DetachSilencer);
                    const std::string cls_low = to_lower_ascii(def.classname);
                    silencer_timer_ = (cls_low == "weapon_m4a1") ? 2.0f : 3.0f; // Full v_m4a1 / v_usp animation
                    if (cls_low == "weapon_m4a1") {
                        out_aux_sound = silencer_target_state_ ? "sound/weapons/m4a1_silencer_on.wav"
                                                               : "sound/weapons/m4a1_silencer_off.wav";
                    } else {
                        out_aux_sound = silencer_target_state_ ? "sound/weapons/usp_silencer_on.wav"
                                                               : "sound/weapons/usp_silencer_off.wav";
                    }
                    return false;
                }
                break;
            }
            case WeaponAltMode::BurstToggle: {
                slot.burst_mode = !slot.burst_mode;
                out_aux_sound = "sound/weapons/dryfire_rifle.wav";
                return false;
            }
            case WeaponAltMode::SingleZoom: {
                if (fire_cooldown_ <= 0.0f) {
                    zoom_stage_ = (zoom_stage_ == 0u) ? 1u : 0u;
                    out_aux_sound = "sound/weapons/zoom.wav";
                    return false;
                }
                break;
            }
            case WeaponAltMode::DualZoom: {
                if (fire_cooldown_ <= 0.0f) {
                    zoom_stage_ = static_cast<u8>((zoom_stage_ + 1u) % 3u);
                    out_aux_sound = "sound/weapons/zoom.wav";
                    return false;
                }
                break;
            }
            case WeaponAltMode::KnifeStab: {
                if (fire_cooldown_ <= 0.0f) {
                    fire_cooldown_ = 1.10f;
                    recoil_kick_ = std::min(0.18f, recoil_kick_ + 0.045f);
                    set_anim(ModAnimState::AttackAlt);

                    out_fire.weapon_id = def.id;
                    out_fire.classname = def.classname;
                    out_fire.melee = true;
                    out_fire.is_alt_fire = true;
                    out_fire.silenced = false;
                    out_fire.is_grenade = false;
                    out_fire.pellets = 1;
                    out_fire.damage = 65.0f; // 195.0f on backstab (evaluated by ballistics against target forward!)
                    out_fire.armor_penetration = def.armor_penetration;
                    out_fire.spread = 0.0f;
                    out_fire.range = def.range;
                    out_fire.recoil_kick = 0.045f;
                    out_fire.fire_sound = def.fire_sound;
                    out_fire.hit_sound = "sound/weapons/knife_stab.wav";
                    return true;
                }
                break;
            }
            case WeaponAltMode::DoubleShot: {
                if (uses_clip && fire_cooldown_ <= 0.0f && slot.clip > 0) {
                    const f32 spread = take_shot_spread(def, slot, move_speed_ups, on_ground, crouching);
                    const int shells = std::min(2, slot.clip);
                    slot.clip -= shells;
                    ++shots_fired_;
                    fire_cooldown_ = def.fire_interval * (shells == 2 ? 1.65f : 1.0f);
                    muzzle_flash_timer_ = 0.08f;
                    recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick * 1.5f);
                    set_anim(ModAnimState::AttackAlt);

                    out_fire.weapon_id = def.id;
                    out_fire.classname = def.classname;
                    out_fire.melee = false;
                    out_fire.is_alt_fire = true;
                    out_fire.silenced = slot.silenced;
                    out_fire.is_grenade = false;
                    out_fire.pellets = def.pellets * shells;
                    out_fire.damage = def.damage;
                    out_fire.armor_penetration = def.armor_penetration;
                    out_fire.spread = spread * 1.35f;
                    out_fire.range = def.range;
                    out_fire.recoil_kick = def.recoil_kick * 1.5f;
                    out_fire.penetration_power = def.penetration_power;
                    out_fire.penetration_distance = def.penetration_distance;
                    out_fire.punch_angle_deg = punch_angle_deg_;
                    out_fire.fire_sound = def.fire_sound;
                    out_fire.hit_sound = def.hit_sound;
                    apply_kickback(def, slot.silenced, move_speed_ups, on_ground, crouching);
                    return true;
                }
                break;
            }
            case WeaponAltMode::None:
            default:
                break;
        }
    }

    if (fire_cooldown_ > 0.0f) {
        return false;
    }

    if (def.is_c4) {
        return false;
    }

    // 7. Grenade pin-pull initiation (holds primed while fire_pressed, throws on release above)
    if (def.is_grenade) {
        if (!fire_pressed || slot.reserve <= 0) {
            return false;
        }
        grenade_pin_pulled_ = true;
        set_anim(ModAnimState::PinPull);
        out_aux_sound = "sound/weapons/pinpull.wav";
        return false;
    }

    // 8. Primary fire (melee, semi-auto, full-auto, or burst-mode)
    const bool burst_active = (def.alt_mode == WeaponAltMode::BurstToggle && slot.burst_mode);
    const bool trigger = (!burst_active && def.automatic) ? fire_pressed : fire_just_pressed;
    if (!trigger) {
        return false;
    }

    if (uses_clip && slot.clip <= 0) {
        if (fire_just_pressed) {
            out_aux_sound = (def.hud_slot == 2u || def.classname == "weapon_shield")
                ? "sound/weapons/dryfire_pistol.wav"
                : "sound/weapons/dryfire_rifle.wav";
        }
        return false;
    }

    const f32 spread = take_shot_spread(def, slot, move_speed_ups, on_ground, crouching);
    if (uses_clip) {
        --slot.clip;
        ++shots_fired_;
        if (!slot.silenced) {
            muzzle_flash_timer_ = 0.055f;
        }
    }

    if (burst_active && uses_clip) {
        const int extra = std::min(2, slot.clip);
        burst_remaining_ = extra;
        burst_timer_ = (extra > 0) ? 0.06f : 0.0f;
        fire_cooldown_ = (extra > 0) ? 0.06f : 0.34f;
    } else {
        fire_cooldown_ = def.fire_interval;
    }

    const f32 effective_recoil = slot.silenced ? (def.recoil_kick * 0.85f) : def.recoil_kick;
    recoil_kick_ = std::min(0.18f, recoil_kick_ + effective_recoil);
    set_anim(ModAnimState::Attack);

    out_fire.weapon_id = def.id;
    out_fire.classname = def.classname;
    out_fire.melee = def.melee;
    out_fire.is_alt_fire = false;
    out_fire.silenced = slot.silenced;
    out_fire.is_grenade = false;
    out_fire.pellets = def.pellets;
    out_fire.damage = slot.silenced ? (def.damage * 0.92f) : def.damage;
    out_fire.armor_penetration = def.armor_penetration;
    out_fire.spread = spread;
    out_fire.range = def.range;
    out_fire.recoil_kick = effective_recoil;
    out_fire.penetration_power = def.melee ? 0u : def.penetration_power;
    out_fire.penetration_distance = def.melee ? 0.0f : def.penetration_distance;
    out_fire.punch_angle_deg = punch_angle_deg_;
    out_fire.fire_sound = (slot.silenced && !def.fire_silenced_sound.empty())
                              ? def.fire_silenced_sound
                              : def.fire_sound;
    out_fire.hit_sound = def.hit_sound;

    apply_kickback(def, slot.silenced, move_speed_ups, on_ground, crouching);

    // Bolt-action snipers (AWP / Scout) unscope after firing
    if (def.alt_mode == WeaponAltMode::DualZoom && !def.automatic) {
        zoom_stage_ = 0u;
    }
    return true;
}

void ModArsenal::set_money(int amount) noexcept {
    money_ = std::clamp(amount, 0, kMaxMoney);
}

void ModArsenal::add_money(int delta) noexcept {
    const i64 next = static_cast<i64>(money_) + static_cast<i64>(delta);
    money_ = static_cast<int>(std::clamp<i64>(next, 0, kMaxMoney));
}

bool ModArsenal::buy_weapon(std::string_view classname, u8 team) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || idx >= catalog_.size()) {
        return false;
    }
    const DynamicWeaponDef& def = catalog_[idx];
    if (def.price <= 0) {
        return false;
    }
    if ((def.team_mask & team) == 0u) {
        return false;
    }
    if (money_ < def.price) {
        return false;
    }
    if (!def.is_grenade && slots_[idx].owned) {
        return false;
    }
    if (def.is_grenade && slots_[idx].owned && slots_[idx].reserve >= def.max_reserve) {
        return false;
    }

    if (profile_ == ModProfile::CounterStrike && (def.hud_slot == 1u || def.hud_slot == 2u)) {
        for (std::size_t i = 0; i < catalog_.size(); ++i) {
            if (static_cast<u32>(i) != idx && catalog_[i].hud_slot == def.hud_slot) {
                slots_[i].owned = false;
                slots_[i].clip = 0;
                slots_[i].reserve = 0;
                slots_[i].silenced = false;
                slots_[i].burst_mode = false;
            }
        }
    }

    if (!slots_[idx].owned) {
        slots_[idx].silenced = false;
        slots_[idx].burst_mode = false;
    }

    money_ -= def.price;
    return give_weapon(def.classname, true);
}

bool ModArsenal::refill_all_ammo() noexcept {
    const std::size_t n = std::min(catalog_.size(), slots_.size());
    bool refilled = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (slots_[i].owned && !catalog_[i].melee && !catalog_[i].is_c4 && !catalog_[i].is_grenade) {
            if (slots_[i].reserve < catalog_[i].max_reserve) {
                slots_[i].reserve = catalog_[i].max_reserve;
                refilled = true;
            }
        }
    }
    return refilled;
}

bool ModArsenal::refill_slot_ammo(u8 hud_slot) noexcept {
    const std::size_t n = std::min(catalog_.size(), slots_.size());
    bool refilled = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (slots_[i].owned && catalog_[i].hud_slot == hud_slot &&
            !catalog_[i].melee && !catalog_[i].is_c4 && !catalog_[i].is_grenade) {
            if (slots_[i].reserve < catalog_[i].max_reserve) {
                slots_[i].reserve = catalog_[i].max_reserve;
                refilled = true;
            }
        }
    }
    return refilled;
}

std::vector<const DynamicWeaponDef*> ModArsenal::buy_catalog(u8 team) const {
    std::vector<const DynamicWeaponDef*> out;
    out.reserve(catalog_.size());
    for (const DynamicWeaponDef& def : catalog_) {
        if (def.price > 0 && (def.team_mask & team) != 0u) {
            out.push_back(&def);
        }
    }
    return out;
}

const DynamicWeaponDef* ModArsenal::active_def() const noexcept {
    if (active_index_ >= catalog_.size()) {
        return nullptr;
    }
    return &catalog_[active_index_];
}

const ModWeaponSlotState* ModArsenal::active_slot_state() const noexcept {
    if (active_index_ >= slots_.size()) {
        return nullptr;
    }
    return &slots_[active_index_];
}

f32 ModArsenal::active_max_speed() const noexcept {
    if (active_index_ >= catalog_.size()) {
        return 250.0f;
    }
    const DynamicWeaponDef& def = catalog_[active_index_];
    if (zoom_stage_ > 0u) {
        if (def.alt_mode == WeaponAltMode::DualZoom) {
            return 150.0f;
        }
        if (def.alt_mode == WeaponAltMode::SingleZoom) {
            return std::min(def.max_speed, 200.0f);
        }
    }
    return def.max_speed;
}

f32 ModArsenal::zoom_fov() const noexcept {
    if (active_index_ >= catalog_.size() || zoom_stage_ == 0u) {
        return 90.0f;
    }
    const DynamicWeaponDef& def = catalog_[active_index_];
    if (def.alt_mode == WeaponAltMode::SingleZoom) {
        return def.zoom_fov_1;
    }
    if (def.alt_mode == WeaponAltMode::DualZoom) {
        return (zoom_stage_ == 1u) ? def.zoom_fov_1 : def.zoom_fov_2;
    }
    return 90.0f;
}

bool ModArsenal::is_silenced() const noexcept {
    return (active_index_ < slots_.size()) ? slots_[active_index_].silenced : false;
}

bool ModArsenal::is_burst_mode() const noexcept {
    return (active_index_ < slots_.size()) ? slots_[active_index_].burst_mode : false;
}

std::vector<u32> ModArsenal::owned_weapons() const {
    std::vector<u32> owned;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].owned) {
            owned.push_back(static_cast<u32>(i));
        }
    }
    return owned;
}

// =============================================================================
// CsRoundManager Implementation
// =============================================================================

CsRoundManager::CsRoundManager() {
    reset();
}

void CsRoundManager::configure(const CsRoundConfig& cfg) noexcept {
    set_freeze_time(cfg.freeze_time_s);
    set_round_time(cfg.round_time_s);
    set_c4_timer(cfg.c4_timer_s);
    if (std::isfinite(cfg.round_end_s) && cfg.round_end_s >= 0.5f) {
        config_.round_end_s = std::clamp(cfg.round_end_s, 0.5f, 15.0f);
    }
}

void CsRoundManager::set_freeze_time(f32 seconds) noexcept {
    if (std::isfinite(seconds)) {
        config_.freeze_time_s = std::clamp(seconds, 0.0f, 60.0f);
    }
}

void CsRoundManager::set_round_time(f32 seconds) noexcept {
    if (std::isfinite(seconds)) {
        config_.round_time_s = std::clamp(seconds, 15.0f, 540.0f);
    }
}

void CsRoundManager::set_c4_timer(f32 seconds) noexcept {
    if (std::isfinite(seconds)) {
        config_.c4_timer_s = std::clamp(seconds, 10.0f, 90.0f);
    }
}

void CsRoundManager::reset() {
    state_.phase = (config_.freeze_time_s > 0.0f) ? CsRoundPhase::FreezeTime : CsRoundPhase::Live;
    state_.round_number = 1;
    state_.ct_score = 0;
    state_.t_score = 0;
    state_.phase_timer_s = (state_.phase == CsRoundPhase::FreezeTime) ? config_.freeze_time_s : config_.round_time_s;
    state_.bomb_planted = false;
    state_.winner_banner.clear();
    ct_loss_streak_ = 0;
    t_loss_streak_ = 0;
    last_winning_team_ = 0u;
    last_event_ = CsRoundStepEvent{};
}

void CsRoundManager::end_round(bool ct_won, std::string_view banner, CsRoundEndReason reason) {
    const bool was_bomb_planted = state_.bomb_planted;
    int ct_award = 0;
    int t_award = 0;
    if (ct_won) {
        ++state_.ct_score;
        if (reason == CsRoundEndReason::BombDefused) {
            ct_award = kBombWinMoneyAward;
        } else if (reason == CsRoundEndReason::AllHostagesRescued) {
            ct_award = kHostageWinMoneyAward;
        } else {
            ct_award = kWinMoneyAward;
        }
        t_award = kLossBaseAward + kLossStreakStep * std::min(t_loss_streak_, kMaxLossStreak);
        if (was_bomb_planted || reason == CsRoundEndReason::BombDefused) {
            t_award += kBombPlantedTeamBonus;
        }
        ct_loss_streak_ = 0;
        t_loss_streak_ = std::min(t_loss_streak_ + 1, kMaxLossStreak);
    } else {
        ++state_.t_score;
        t_award = (reason == CsRoundEndReason::TargetBombed) ? kBombWinMoneyAward : kWinMoneyAward;
        ct_award = kLossBaseAward + kLossStreakStep * std::min(ct_loss_streak_, kMaxLossStreak);
        t_loss_streak_ = 0;
        ct_loss_streak_ = std::min(ct_loss_streak_ + 1, kMaxLossStreak);
    }

    state_.phase = CsRoundPhase::RoundEnd;
    state_.phase_timer_s = config_.round_end_s;
    state_.bomb_planted = false;
    state_.winner_banner = std::string(banner);

    last_event_ = CsRoundStepEvent{};
    last_event_.phase_changed = true;
    last_event_.round_ended = true;
    last_winning_team_ = ct_won ? 2u : 1u;
    last_event_.ct_won = ct_won;
    last_event_.reason = reason;
    last_event_.ct_money_award = ct_award;
    last_event_.t_money_award = t_award;
    last_event_.banner = state_.winner_banner;
}

void CsRoundManager::start_next_round() {
    ++state_.round_number;
    state_.phase = (config_.freeze_time_s > 0.0f) ? CsRoundPhase::FreezeTime : CsRoundPhase::Live;
    state_.phase_timer_s = (state_.phase == CsRoundPhase::FreezeTime) ? config_.freeze_time_s : config_.round_time_s;
    state_.bomb_planted = false;
    state_.winner_banner.clear();

    last_event_ = CsRoundStepEvent{};
    last_event_.phase_changed = true;
    last_event_.new_round_started = true;
    if (last_winning_team_ != 0u) {
        last_event_.ct_won = (last_winning_team_ == 2u);
    }
}

bool CsRoundManager::follow(const CsRoundState& server, bool ct_won) {
    const CsRoundPhase before = state_.phase;
    last_event_ = CsRoundStepEvent{};
    const bool is_playing = server.phase == CsRoundPhase::Live || server.phase == CsRoundPhase::BombPlanted;
    if (server.phase == CsRoundPhase::RoundEnd && before != CsRoundPhase::RoundEnd) {
        end_round(ct_won, server.winner_banner);
    } else if (before != server.phase && (server.phase == CsRoundPhase::FreezeTime || (is_playing && before == CsRoundPhase::RoundEnd))) {
        start_next_round();
    } else if (is_playing && before == CsRoundPhase::FreezeTime) {
        last_event_.phase_changed = true;
        last_event_.freeze_ended = true;
    }
    state_.phase = server.phase;
    state_.phase_timer_s = server.phase_timer_s;
    state_.ct_score = server.ct_score;
    state_.t_score = server.t_score;
    state_.bomb_planted = server.bomb_planted;
    return last_event_.phase_changed;
}

bool CsRoundManager::step(f32 dt, bool ct_alive, bool t_alive, bool is_hostage_map) {
    last_event_ = CsRoundStepEvent{};
    if (!std::isfinite(dt) || dt < 0.0f) {
        dt = 0.0f;
    }

    state_.phase_timer_s = std::max(0.0f, state_.phase_timer_s - dt);

    switch (state_.phase) {
        case CsRoundPhase::FreezeTime: {
            if (state_.phase_timer_s <= 0.0f) {
                state_.phase = CsRoundPhase::Live;
                state_.phase_timer_s = config_.round_time_s;
                state_.winner_banner.clear();
                last_event_.phase_changed = true;
                last_event_.freeze_ended = true;
                return true;
            }
            return false;
        }
        case CsRoundPhase::Live: {
            if (!t_alive) {
                end_round(true, "Counter-Terrorists Win!", CsRoundEndReason::Elimination);
                return true;
            }
            if (!ct_alive) {
                end_round(false, "Terrorists Win!", CsRoundEndReason::Elimination);
                return true;
            }
            if (state_.phase_timer_s <= 0.0f) {
                if (is_hostage_map) {
                    end_round(false, "Hostages Have Not Been Rescued!", CsRoundEndReason::TimeExpiredHostageMap);
                } else {
                    end_round(true, "Counter-Terrorists Win! (Time Expired)", CsRoundEndReason::TimeExpiredBombMap);
                }
                return true;
            }
            return false;
        }
        case CsRoundPhase::BombPlanted: {
            if (!ct_alive) {
                end_round(false, "Terrorists Win!", CsRoundEndReason::Elimination);
                return true;
            }
            if (state_.phase_timer_s <= 0.0f) {
                end_round(false, "Terrorists Win! (Target Bombed)", CsRoundEndReason::TargetBombed);
                return true;
            }
            return false;
        }
        case CsRoundPhase::RoundEnd: {
            if (state_.phase_timer_s <= 0.0f) {
                start_next_round();
                return true;
            }
            return false;
        }
    }
    return false;
}

bool CsRoundManager::plant_bomb() {
    if (state_.phase != CsRoundPhase::Live || state_.bomb_planted) {
        return false;
    }
    state_.bomb_planted = true;
    state_.phase = CsRoundPhase::BombPlanted;
    state_.phase_timer_s = config_.c4_timer_s;
    state_.winner_banner = "The bomb has been planted!";
    return true;
}

bool CsRoundManager::defuse_bomb() {
    if (state_.phase != CsRoundPhase::BombPlanted || !state_.bomb_planted) {
        return false;
    }
    end_round(true, "Counter-Terrorists Win! (Bomb Defused)", CsRoundEndReason::BombDefused);
    return true;
}

bool CsRoundManager::force_round_end(bool ct_won, std::string_view banner, CsRoundEndReason reason) {
    if (state_.phase == CsRoundPhase::RoundEnd) {
        return false;
    }
    end_round(ct_won, banner, reason);
    return true;
}

} // namespace gsr::world

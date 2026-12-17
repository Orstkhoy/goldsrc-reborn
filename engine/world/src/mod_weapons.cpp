#include "gsr/world/mod_weapons.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace gsr::world {

namespace {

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
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    anim_time_ = 0.0f;
    anim_state_ = ModAnimState::Idle;
    zoom_stage_ = 0u;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    crosshair_gap_ = 6.0f;
    money_ = kStartMoney;
    prev_fire_ = false;
    prev_alt_fire_ = false;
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
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    anim_time_ = 0.0f;
    anim_state_ = ModAnimState::Draw;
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

    // GenericGoldSrc / HalfLife: grant all discovered weapons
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
    if (active_index_ < slots_.size() && slots_[active_index_].owned) {
        last_active_index_ = active_index_;
    }
    active_index_ = idx;
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    fire_cooldown_ = 0.25f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    anim_state_ = ModAnimState::Draw;
    anim_time_ = 0.0f;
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

    // If active weapon is already in this HUD slot, cycle to the next owned weapon in that slot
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
        zoom_stage_ = 0u;
        active_index_ = kInvalidIndex;
        // Prefer primary (slot 1), then pistol (slot 2), then knife (slot 3), then any owned
        for (u8 pref_slot : {u8{1}, u8{2}, u8{3}, u8{4}, u8{5}}) {
            for (u32 i = 0; i < catalog_.size(); ++i) {
                if (slots_[i].owned && catalog_[i].hud_slot == pref_slot) {
                    active_index_ = i;
                    anim_state_ = ModAnimState::Draw;
                    anim_time_ = 0.0f;
                    zoom_stage_ = 0u;
                    return true;
                }
            }
        }
    }
    return true;
}

bool ModArsenal::drop_active() {
    if (active_index_ >= catalog_.size() || active_index_ >= slots_.size() || !slots_[active_index_].owned) {
        return false;
    }
    const DynamicWeaponDef& def = catalog_[active_index_];
    // In CS 1.6 you cannot drop the Knife or Grenades (Primary, Pistol, and C4 can be dropped)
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

    // Auto-select best remaining weapon: Primary -> Pistol -> Knife -> any owned
    static constexpr std::array<u8, 5> kPrioritySlots = {1u, 2u, 3u, 4u, 5u};
    for (const u8 slot_num : kPrioritySlots) {
        for (std::size_t i = 0; i < catalog_.size(); ++i) {
            if (slots_[i].owned && catalog_[i].hud_slot == slot_num) {
                active_index_ = kInvalidIndex;
                return select_by_index(static_cast<u32>(i));
            }
        }
    }
    active_index_ = kInvalidIndex;
    return true;
}

f32 ModArsenal::compute_spread(
    const DynamicWeaponDef& def,
    const ModWeaponSlotState& slot,
    f32 move_speed_ups,
    bool on_ground
) const noexcept {
    const f32 speed_factor = std::clamp(move_speed_ups / 250.0f, 0.0f, 1.25f);
    f32 spread = def.base_spread
                 + speed_factor * def.move_spread
                 + (on_ground ? 0.0f : def.air_spread)
                 + recoil_kick_ * 0.45f;
    if (zoom_stage_ > 0u) {
        spread *= (zoom_stage_ == 2u) ? 0.15f : 0.30f;
    }
    if (slot.silenced) {
        spread *= 0.85f;
    }
    return std::max(0.0f, spread);
}

bool ModArsenal::step(
    bool fire_pressed,
    bool reload_pressed,
    bool alt_fire_pressed,
    f32 move_speed_ups,
    bool on_ground,
    f32 dt,
    ModFireEvent& out_fire,
    std::string& out_aux_sound
) {
    if (!std::isfinite(dt) || dt < 0.0f) {
        dt = 0.0f;
    }
    dt = std::clamp(dt, 0.0f, 0.05f);
    if (!std::isfinite(move_speed_ups) || move_speed_ups < 0.0f) {
        move_speed_ups = 0.0f;
    }

    out_aux_sound.clear();
    out_fire = ModFireEvent{};

    const bool fire_just_pressed = fire_pressed && !prev_fire_;
    const bool alt_just_pressed = alt_fire_pressed && !prev_alt_fire_;
    prev_fire_ = fire_pressed;
    prev_alt_fire_ = alt_fire_pressed;

    if (active_index_ >= catalog_.size() || !slots_[active_index_].owned) {
        return false;
    }

    const DynamicWeaponDef& def = catalog_[active_index_];
    ModWeaponSlotState& slot = slots_[active_index_];
    const bool uses_clip = (!def.melee && !def.is_grenade && !def.is_c4 && def.clip_size > 0);

    anim_time_ += dt;
    fire_cooldown_ = std::max(0.0f, fire_cooldown_ - dt);
    muzzle_flash_timer_ = std::max(0.0f, muzzle_flash_timer_ - dt);
    recoil_kick_ = std::max(0.0f, recoil_kick_ - dt * 0.30f);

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
            anim_state_ = ModAnimState::Idle;
            anim_time_ = 0.0f;
        }
        return false;
    }

    // Update dynamic CS crosshair gap in pixels
    const f32 live_spread = compute_spread(def, slot, move_speed_ups, on_ground);
    const f32 target_gap = std::clamp(4.0f + live_spread * 165.0f + recoil_kick_ * 65.0f, 4.0f, 36.0f);
    crosshair_gap_ += (target_gap - crosshair_gap_) * (1.0f - std::exp(-16.0f * dt));

    // 1. Silencer attach/detach transition
    if (silencer_timer_ > 0.0f) {
        silencer_timer_ -= dt;
        if (silencer_timer_ <= 0.0f) {
            silencer_timer_ = 0.0f;
            slot.silenced = silencer_target_state_;
            anim_state_ = ModAnimState::Idle;
            anim_time_ = 0.0f;
        }
        return false;
    }

    // 2. Reload completion
    if (reload_timer_ > 0.0f) {
        reload_timer_ -= dt;
        if (reload_timer_ <= 0.0f) {
            reload_timer_ = 0.0f;
            const int need = def.clip_size - slot.clip;
            const int take = std::min(need, slot.reserve);
            slot.clip += take;
            slot.reserve -= take;
            anim_state_ = ModAnimState::Idle;
            anim_time_ = 0.0f;
        }
        return false;
    }

    // 3. Pending 3-round burst follow-up shots (Glock-18 / FAMAS)
    if (burst_remaining_ > 0) {
        burst_timer_ -= dt;
        if (burst_timer_ <= 0.0f) {
            if (uses_clip && slot.clip > 0) {
                --slot.clip;
                --burst_remaining_;
                burst_timer_ = (burst_remaining_ > 0) ? 0.06f : 0.0f;
                if (burst_remaining_ == 0) {
                    fire_cooldown_ = 0.34f;
                }
                muzzle_flash_timer_ = 0.05f;
                recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick * 1.15f);
                anim_state_ = ModAnimState::Attack;
                anim_time_ = 0.0f;

                out_fire.weapon_id = def.id;
                out_fire.classname = def.classname;
                out_fire.melee = false;
                out_fire.is_alt_fire = false;
                out_fire.silenced = slot.silenced;
                out_fire.is_grenade = false;
                out_fire.pellets = def.pellets;
                out_fire.damage = def.damage;
                out_fire.armor_penetration = def.armor_penetration;
                out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground) * 1.25f;
                out_fire.range = def.range;
                out_fire.recoil_kick = def.recoil_kick * 1.15f;
                out_fire.fire_sound = def.fire_sound;
                out_fire.hit_sound = def.hit_sound;
                return true;
            }
            burst_remaining_ = 0;
            burst_timer_ = 0.0f;
        }
        return false;
    }

    // 4. Start manual reload or auto-reload on empty clip
    const bool wants_reload =
        (reload_pressed && fire_cooldown_ <= 0.0f) ||
        (uses_clip && fire_pressed && slot.clip == 0 && slot.reserve > 0 && fire_cooldown_ <= 0.0f);
    if (wants_reload && uses_clip && slot.clip < def.clip_size && slot.reserve > 0) {
        reload_timer_ = def.reload_time;
        zoom_stage_ = 0u;
        burst_remaining_ = 0;
        anim_state_ = ModAnimState::Reload;
        anim_time_ = 0.0f;
        out_aux_sound = def.reload_sound.empty() ? "sound/weapons/reload1.wav" : def.reload_sound;
        return false;
    }

    // 5. Return transient animations to idle once cooldown finishes
    if ((anim_state_ == ModAnimState::Attack ||
         anim_state_ == ModAnimState::AttackAlt ||
         anim_state_ == ModAnimState::Draw) &&
        fire_cooldown_ <= 0.0f && anim_time_ > 0.35f) {
        anim_state_ = ModAnimState::Idle;
        anim_time_ = 0.0f;
    }

    // 6. Alt-fire mode handling
    if (alt_just_pressed) {
        switch (def.alt_mode) {
            case WeaponAltMode::SilencerToggle: {
                if (fire_cooldown_ <= 0.0f) {
                    silencer_target_state_ = !slot.silenced;
                    silencer_timer_ = 1.4f;
                    zoom_stage_ = 0u;
                    anim_state_ = silencer_target_state_ ? ModAnimState::AddSilencer
                                                         : ModAnimState::DetachSilencer;
                    anim_time_ = 0.0f;
                    const std::string cls_low = to_lower_ascii(def.classname);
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
                    anim_state_ = ModAnimState::AttackAlt;
                    anim_time_ = 0.0f;

                    out_fire.weapon_id = def.id;
                    out_fire.classname = def.classname;
                    out_fire.melee = true;
                    out_fire.is_alt_fire = true;
                    out_fire.silenced = false;
                    out_fire.is_grenade = false;
                    out_fire.pellets = 1;
                    out_fire.damage = 65.0f;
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
                    const int shells = std::min(2, slot.clip);
                    slot.clip -= shells;
                    fire_cooldown_ = def.fire_interval * (shells == 2 ? 1.65f : 1.0f);
                    muzzle_flash_timer_ = 0.08f;
                    recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick * 1.5f);
                    anim_state_ = ModAnimState::AttackAlt;
                    anim_time_ = 0.0f;

                    out_fire.weapon_id = def.id;
                    out_fire.classname = def.classname;
                    out_fire.melee = false;
                    out_fire.is_alt_fire = true;
                    out_fire.silenced = slot.silenced;
                    out_fire.is_grenade = false;
                    out_fire.pellets = def.pellets * shells;
                    out_fire.damage = def.damage;
                    out_fire.armor_penetration = def.armor_penetration;
                    out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground) * 1.35f;
                    out_fire.range = def.range;
                    out_fire.recoil_kick = def.recoil_kick * 1.5f;
                    out_fire.fire_sound = def.fire_sound;
                    out_fire.hit_sound = def.hit_sound;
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

    // C4 does not fire hitscan shots
    if (def.is_c4) {
        return false;
    }

    // 7. Grenade throw
    if (def.is_grenade) {
        if (!fire_just_pressed || slot.reserve <= 0) {
            return false;
        }
        --slot.reserve;
        fire_cooldown_ = def.fire_interval;
        recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick);
        anim_state_ = ModAnimState::Attack;
        anim_time_ = 0.0f;

        out_fire.weapon_id = def.id;
        out_fire.classname = def.classname;
        out_fire.melee = false;
        out_fire.is_alt_fire = false;
        out_fire.silenced = false;
        out_fire.is_grenade = true;
        out_fire.pellets = 1;
        out_fire.damage = def.damage;
        out_fire.armor_penetration = def.armor_penetration;
        out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground);
        out_fire.range = def.range;
        out_fire.recoil_kick = def.recoil_kick;
        out_fire.fire_sound = def.fire_sound;
        out_fire.hit_sound = def.hit_sound;

        if (slot.reserve <= 0) {
            slot.owned = false;
            cycle_weapon(1);
        }
        return true;
    }

    // 8. Primary fire (melee, semi-auto, full-auto, or burst-mode)
    const bool burst_active = (def.alt_mode == WeaponAltMode::BurstToggle && slot.burst_mode);
    const bool trigger = (!burst_active && def.automatic) ? fire_pressed : fire_just_pressed;
    if (!trigger) {
        return false;
    }

    if (uses_clip && slot.clip <= 0) {
        if (fire_just_pressed) {
            out_aux_sound = "sound/weapons/dryfire_pistol.wav";
        }
        return false;
    }

    if (uses_clip) {
        --slot.clip;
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
    anim_state_ = ModAnimState::Attack;
    anim_time_ = 0.0f;

    out_fire.weapon_id = def.id;
    out_fire.classname = def.classname;
    out_fire.melee = def.melee;
    out_fire.is_alt_fire = false;
    out_fire.silenced = slot.silenced;
    out_fire.is_grenade = false;
    out_fire.pellets = def.pellets;
    out_fire.damage = slot.silenced ? (def.damage * 0.92f) : def.damage;
    out_fire.armor_penetration = def.armor_penetration;
    out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground);
    out_fire.range = def.range;
    out_fire.recoil_kick = effective_recoil;
    out_fire.fire_sound = (slot.silenced && !def.fire_silenced_sound.empty())
                              ? def.fire_silenced_sound
                              : def.fire_sound;
    out_fire.hit_sound = def.hit_sound;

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

    // In CS 1.6, buying a new Primary (slot 1) or Pistol (slot 2) replaces the previous weapon in that slot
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
    last_event_ = CsRoundStepEvent{};
}

void CsRoundManager::end_round(bool ct_won, std::string_view banner) {
    int ct_award = 0;
    int t_award = 0;
    if (ct_won) {
        ++state_.ct_score;
        ct_award = kWinMoneyAward;
        t_award = kLossBaseAward + kLossStreakStep * std::min(t_loss_streak_, kMaxLossStreak);
        ct_loss_streak_ = 0;
        t_loss_streak_ = std::min(t_loss_streak_ + 1, kMaxLossStreak);
    } else {
        ++state_.t_score;
        t_award = kWinMoneyAward;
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
    last_event_.ct_won = ct_won;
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
                end_round(true, "Counter-Terrorists Win!");
                return true;
            }
            if (!ct_alive) {
                end_round(false, "Terrorists Win!");
                return true;
            }
            if (state_.phase_timer_s <= 0.0f) {
                if (is_hostage_map) {
                    end_round(false, "Hostages Have Not Been Rescued!");
                } else {
                    end_round(true, "Counter-Terrorists Win! (Time Expired)");
                }
                return true;
            }
            return false;
        }
        case CsRoundPhase::BombPlanted: {
            if (!ct_alive) {
                end_round(false, "Terrorists Win!");
                return true;
            }
            if (state_.phase_timer_s <= 0.0f) {
                end_round(false, "Terrorists Win! (Target Bombed)");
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
    end_round(true, "Counter-Terrorists Win! (Bomb Defused)");
    return true;
}

bool CsRoundManager::force_round_end(bool ct_won, std::string_view banner) {
    if (state_.phase == CsRoundPhase::RoundEnd) {
        return false;
    }
    end_round(ct_won, banner);
    return true;
}

} // namespace gsr::world

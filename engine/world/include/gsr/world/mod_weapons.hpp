#pragma once

#include "gsr/core/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace gsr::world {

enum class ModProfile : u8 {
    HalfLife = 0,
    CounterStrike = 1,
    GenericGoldSrc = 2
};

enum class WeaponAltMode : u8 {
    None = 0,
    SilencerToggle = 1,
    BurstToggle = 2,
    SingleZoom = 3,
    DualZoom = 4,
    KnifeStab = 5,
    DoubleShot = 6
};

enum class ModAnimState : u8 {
    Idle = 0,
    Attack = 1,
    AttackAlt = 2,
    Reload = 3,
    Draw = 4,
    AddSilencer = 5,
    DetachSilencer = 6
};

struct DynamicWeaponDef {
    u32 id = 0;
    std::string classname;
    std::string display_name;
    std::string viewmodel_path;
    std::string worldmodel_path;
    std::string playermodel_path;
    std::string fire_sound;
    std::string fire_silenced_sound;
    std::string reload_sound;
    std::string draw_sound;
    std::string hit_sound;
    u8 hud_slot = 1;       // 1=Primary, 2=Pistol, 3=Melee/Knife, 4=Grenades, 5=C4/Special
    u8 bucket_pos = 0;
    int price = 0;         // CS $ buy price, 0 = not buyable
    int kill_reward = 300;
    u8 team_mask = 3;      // bit 0 = T/Red (1), bit 1 = CT/Blue (2), 3 = Both
    bool melee = false;
    bool automatic = false;
    bool is_grenade = false;
    bool is_c4 = false;
    int clip_size = 30;
    int max_reserve = 90;
    int pellets = 1;
    f32 damage = 30.0f;
    f32 armor_penetration = 0.75f;
    f32 fire_interval = 0.1f;
    f32 reload_time = 2.4f;
    f32 base_spread = 0.01f;
    f32 move_spread = 0.04f;
    f32 air_spread = 0.12f;
    f32 recoil_kick = 0.03f;
    f32 range = 4096.0f;
    f32 max_speed = 250.0f; // Authentic CS 1.6 per-weapon ground max speed (ups)
    WeaponAltMode alt_mode = WeaponAltMode::None;
    f32 zoom_fov_1 = 40.0f;
    f32 zoom_fov_2 = 15.0f;
};

struct ModWeaponSlotState {
    bool owned = false;
    int clip = 0;
    int reserve = 0;
    bool silenced = false;
    bool burst_mode = false;
};

struct ModFireEvent {
    u32 weapon_id = 0;
    std::string classname;
    bool melee = false;
    bool is_alt_fire = false;
    bool silenced = false;
    bool is_grenade = false;
    int pellets = 1;
    f32 damage = 0.0f;
    f32 armor_penetration = 0.75f;
    f32 spread = 0.0f;
    f32 range = 4096.0f;
    f32 recoil_kick = 0.0f;
    std::string fire_sound;
    std::string hit_sound;
};

// Builds the authentic Counter-Strike 1.6 weapon catalog with stats, buy prices,
// kill rewards, alt-fire modes, viewmodels, and sound paths.
[[nodiscard]] std::vector<DynamicWeaponDef> build_cstrike_weapon_catalog();

// Auto-discovers playable weapons for Counter-Strike or any generic GoldSrc mod
// from mounted viewmodel paths, weapon scripts, and weapon wav paths.
[[nodiscard]] std::vector<DynamicWeaponDef> discover_mod_weapons(
    ModProfile profile,
    const std::vector<std::string>& v_mdl_paths,
    const std::vector<std::string>& weapon_script_names,
    const std::vector<std::string>& wav_paths
);

// Data-driven weapon runtime supporting CS 1.6 mechanics (burst, silencer, dual zoom,
// knife slash/stab, dynamic spread/crosshair, buy economy) and generic GoldSrc mods.
class ModArsenal {
public:
    ModArsenal() = default;

    void configure(ModProfile profile, std::vector<DynamicWeaponDef> catalog);
    void reset_loadout(u8 team = 2);

    bool give_weapon(std::string_view classname, bool select_now = true);
    bool give_weapon_with_ammo(std::string_view classname, i32 clip, i32 reserve, bool auto_select = false);
    bool select_by_index(u32 idx);
    bool select_slot(u8 hud_slot);
    void cycle_weapon(int dir);
    bool select_last_weapon();
    bool drop_active();
    bool remove_weapon(std::string_view classname);

    bool step(
        bool fire_pressed,
        bool reload_pressed,
        bool alt_fire_pressed,
        f32 move_speed_ups,
        bool on_ground,
        f32 dt,
        ModFireEvent& out_fire,
        std::string& out_aux_sound
    );

    // Counter-Strike economy helpers
    [[nodiscard]] int money() const noexcept { return money_; }
    void set_money(int amount) noexcept;
    void add_money(int delta) noexcept;
    bool buy_weapon(std::string_view classname, u8 team);
    bool refill_all_ammo() noexcept;
    bool refill_slot_ammo(u8 hud_slot) noexcept;
    [[nodiscard]] std::vector<const DynamicWeaponDef*> buy_catalog(u8 team) const;

    // Runtime state getters
    [[nodiscard]] bool is_active() const noexcept { return !catalog_.empty(); }
    [[nodiscard]] ModProfile profile() const noexcept { return profile_; }
    [[nodiscard]] const std::vector<DynamicWeaponDef>& catalog() const noexcept { return catalog_; }
    [[nodiscard]] const DynamicWeaponDef* active_def() const noexcept;
    [[nodiscard]] const ModWeaponSlotState* active_slot_state() const noexcept;
    [[nodiscard]] const ModWeaponSlotState* slot_state(u32 idx) const noexcept {
        return idx < slots_.size() ? &slots_[idx] : nullptr;
    }
    [[nodiscard]] u32 active_index() const noexcept { return active_index_; }
    [[nodiscard]] f32 active_max_speed() const noexcept;
    [[nodiscard]] f32 zoom_fov() const noexcept;
    [[nodiscard]] bool is_silenced() const noexcept;
    [[nodiscard]] bool is_burst_mode() const noexcept;
    [[nodiscard]] bool is_reloading() const noexcept { return reload_timer_ > 0.0f; }
    [[nodiscard]] bool muzzle_flash_active() const noexcept { return muzzle_flash_timer_ > 0.0f; }
    [[nodiscard]] f32 recoil_offset() const noexcept { return recoil_kick_; }
    [[nodiscard]] f32 bob_phase() const noexcept { return bob_phase_; }
    [[nodiscard]] f32 bob_amplitude() const noexcept { return bob_amp_; }
    [[nodiscard]] ModAnimState anim_state() const noexcept { return anim_state_; }
    [[nodiscard]] f32 anim_time() const noexcept { return anim_time_; }
    [[nodiscard]] f32 crosshair_gap() const noexcept { return crosshair_gap_; }
    [[nodiscard]] std::vector<u32> owned_weapons() const;

private:
    static constexpr u32 kInvalidIndex = 0xFFFFFFFFu;
    static constexpr int kMaxMoney = 16000;
    static constexpr int kStartMoney = 800;

    [[nodiscard]] u32 find_by_classname(std::string_view classname) const noexcept;
    [[nodiscard]] f32 compute_spread(
        const DynamicWeaponDef& def,
        const ModWeaponSlotState& slot,
        f32 move_speed_ups,
        bool on_ground
    ) const noexcept;

    ModProfile profile_ = ModProfile::HalfLife;
    std::vector<DynamicWeaponDef> catalog_;
    std::vector<ModWeaponSlotState> slots_;
    u32 active_index_ = kInvalidIndex;
    u32 last_active_index_ = kInvalidIndex;

    f32 fire_cooldown_ = 0.0f;
    f32 reload_timer_ = 0.0f;
    f32 silencer_timer_ = 0.0f;
    bool silencer_target_state_ = false;
    f32 muzzle_flash_timer_ = 0.0f;
    f32 recoil_kick_ = 0.0f;
    f32 bob_phase_ = 0.0f;
    f32 bob_amp_ = 0.0f;
    f32 anim_time_ = 0.0f;
    ModAnimState anim_state_ = ModAnimState::Idle;
    u8 zoom_stage_ = 0; // 0=unzoomed (90), 1=zoom_fov_1, 2=zoom_fov_2

    int burst_remaining_ = 0;
    f32 burst_timer_ = 0.0f;

    f32 crosshair_gap_ = 6.0f;
    int money_ = kStartMoney;

    bool prev_fire_ = false;
    bool prev_alt_fire_ = false;
};

enum class CsRoundPhase : u8 {
    FreezeTime = 0,
    Live = 1,
    BombPlanted = 2,
    RoundEnd = 3
};

struct CsRoundConfig {
    f32 freeze_time_s = 3.0f;
    f32 round_time_s = 115.0f;
    f32 c4_timer_s = 45.0f;
    f32 round_end_s = 4.0f;
};

struct CsRoundStepEvent {
    bool phase_changed = false;
    bool freeze_ended = false;
    bool round_ended = false;
    bool new_round_started = false;
    bool ct_won = false;
    int ct_money_award = 0;
    int t_money_award = 0;
    std::string banner;
};

struct CsRoundState {
    CsRoundPhase phase = CsRoundPhase::FreezeTime;
    int round_number = 1;
    int ct_score = 0;
    int t_score = 0;
    f32 phase_timer_s = 3.0f;
    bool bomb_planted = false;
    std::string winner_banner;
};

class CsRoundManager {
public:
    static constexpr f32 kFreezeDurationS = 3.0f;
    static constexpr f32 kLiveDurationS = 115.0f;
    static constexpr f32 kBombDurationS = 45.0f;
    static constexpr f32 kRoundEndDurationS = 4.0f;
    static constexpr int kWinMoneyAward = 3250;
    static constexpr int kLossBaseAward = 1400;
    static constexpr int kLossStreakStep = 500;
    static constexpr int kMaxLossStreak = 4; // $1400 -> $1900 -> $2400 -> $2900 -> $3400

    CsRoundManager();

    void configure(const CsRoundConfig& cfg) noexcept;
    void set_freeze_time(f32 seconds) noexcept;
    void set_round_time(f32 seconds) noexcept;
    void set_c4_timer(f32 seconds) noexcept;
    [[nodiscard]] const CsRoundConfig& config() const noexcept { return config_; }

    void reset();
    // Advances round state machine; returns true if a phase transition occurred.
    bool step(f32 dt, bool ct_alive, bool t_alive, bool is_hostage_map = false);
    bool plant_bomb();
    bool defuse_bomb();
    bool force_round_end(bool ct_won, std::string_view banner);

    [[nodiscard]] const CsRoundState& state() const noexcept { return state_; }
    [[nodiscard]] const CsRoundStepEvent& last_event() const noexcept { return last_event_; }
    [[nodiscard]] bool is_freeze_time() const noexcept { return state_.phase == CsRoundPhase::FreezeTime; }
    [[nodiscard]] bool is_live() const noexcept { return state_.phase == CsRoundPhase::Live; }
    [[nodiscard]] bool is_bomb_planted() const noexcept { return state_.phase == CsRoundPhase::BombPlanted; }
    [[nodiscard]] bool is_round_end() const noexcept { return state_.phase == CsRoundPhase::RoundEnd; }

private:
    void end_round(bool ct_won, std::string_view banner);
    void start_next_round();

    CsRoundConfig config_{};
    CsRoundState state_{};
    CsRoundStepEvent last_event_{};
    int ct_loss_streak_ = 0;
    int t_loss_streak_ = 0;
};

} // namespace gsr::world

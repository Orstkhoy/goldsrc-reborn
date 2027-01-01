#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/world/weapon_anim.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::world {

enum class WeaponId : u32 {
    Crowbar = 0,
    Handgun9mm = 1,
    Magnum357 = 2,
    Shotgun = 3,
    Mp5 = 4,
    HandGrenade = 5,
    Crossbow = 6,
    Rpg = 7,
    Gauss = 8,
    Egon = 9,
    Satchel = 10,
    Hornetgun = 11,
    Tripmine = 12,
    Snark = 13,
    Count = 14
};

struct WeaponSpec {
    WeaponId id = WeaponId::Crowbar;
    const char* classname = "weapon_crowbar";
    const char* display_name = "CROWBAR";
    const char* viewmodel_path = "models/v_crowbar.mdl";
    const char* fire_sound = "weapons/cbar_miss1.wav";
    const char* hit_sound = "weapons/cbar_hit1.wav";
    const char* reload_sound = "weapons/reload1.wav";
    bool melee = false;
    bool automatic = false;
    int clip_size = 0;
    int max_reserve = 0;
    int pellets = 1;
    f32 damage = 25.0f;
    f32 fire_interval = 0.35f;
    f32 reload_time = 1.4f;
    f32 spread = 0.015f;
    f32 range = 64.0f;
    f32 recoil_kick = 0.03f;
    u8 hud_slot = 1;
    u8 hud_slot_pos = 0;
};

struct WeaponSlotState {
    bool owned = false;
    int clip = 0;
    int reserve = 0;
};

enum class ProjectileKind : u8 {
    Hitscan = 0,
    Mp5Grenade = 1,
    HandGrenade = 2,
    CrossbowBolt = 3,
    RpgRocket = 4,
    SatchelCharge = 5,
    Hornet = 6,
    Tripmine = 7,
    Snark = 8
};

struct WeaponFireEvent {
    WeaponId weapon = WeaponId::Crowbar;
    ProjectileKind projectile = ProjectileKind::Hitscan;
    bool melee = false;
    bool is_alt_fire = false;
    bool explosive = false;
    bool is_beam = false;
    bool self_zap = false;
    bool detonate_satchels = false;
    f32 splash_radius = 0.0f;
    f32 projectile_speed = 0.0f;
    f32 fuse_seconds = 0.0f;
    f32 pushback_speed = 0.0f;
    int pellets = 1;
    f32 damage_per_pellet = 25.0f;
    f32 spread = 0.01f;
    f32 range = 64.0f;
    f32 recoil_kick = 0.02f;
    std::string fire_sound;
    std::string hit_sound;
};

struct ProceduralViewmodelMesh {
    std::vector<formats::BspRenderVertex> vertices;
    std::vector<u32> indices;
    formats::DecodedTexture texture;
};

[[nodiscard]] const WeaponSpec& weapon_spec(WeaponId id) noexcept;

// How things fly. The shooter, the server and everybody who watches must agree about it.
[[nodiscard]] Vec3 launch_velocity(ProjectileKind kind, Vec3 dir_goldsrc, f32 speed) noexcept; // Grenades fly in a bow
[[nodiscard]] f32 projectile_gravity(ProjectileKind kind) noexcept;
// A rocket gets faster and turns to the red dot of the laser, if there is one.
[[nodiscard]] Vec3 steer_rocket(Vec3 velocity_goldsrc, Vec3 at_goldsrc, std::optional<Vec3> laser_dot_goldsrc, f32 dt) noexcept;

// Builds a clean-room procedural 3D weapon mesh oriented down Vulkan -Z for standalone maps
// when external /valve/models/v_*.mdl files are not mounted.
[[nodiscard]] ProceduralViewmodelMesh build_procedural_viewmodel(WeaponId id);

// Manages the player's 5-weapon GoldSrc arsenal, ammo clips/reserves, firing, reloading,
// recoil kick, walk bobbing, and viewmodel animation state.
class WeaponArsenal {
public:
    WeaponArsenal();

    void reset_default_loadout();
    void reset_deathmatch_loadout();
    void reset_empty_loadout();
    [[nodiscard]] bool has_any_weapon() const noexcept;
    [[nodiscard]] bool has_active_weapon() const noexcept {
        const std::size_t idx = static_cast<std::size_t>(active_);
        return idx < slots_.size() && slots_[idx].owned;
    }
    void select_weapon(WeaponId id);
    bool select_slot(u8 slot_num);
    void cycle_weapon(int direction = 1);
    bool give_weapon(WeaponId id, int bonus_ammo = 0);
    bool give_ammo(WeaponId id, int amount);
    void set_slot_state(WeaponId id, bool owned, int clip, int reserve) noexcept {
        const std::size_t idx = static_cast<std::size_t>(id);
        if (idx < slots_.size()) {
            const auto& sp = weapon_spec(id);
            slots_[idx].owned = owned;
            slots_[idx].clip = (clip < 0) ? 0 : (clip > sp.clip_size ? sp.clip_size : clip);
            slots_[idx].reserve = (reserve < 0) ? 0 : (reserve > sp.max_reserve ? sp.max_reserve : reserve);
        }
    }

    // Advances timers & handles fire/alt-fire/reload inputs. Emits a WeaponFireEvent if a shot/swing fired!
    bool step(
        bool fire_pressed,
        bool reload_pressed,
        f32 move_speed_ups,
        bool on_ground,
        f32 dt,
        WeaponFireEvent& out_fire,
        std::string& out_aux_sound,
        bool alt_fire_pressed = false
    );
    [[nodiscard]] int mp5_grenades() const noexcept { return mp5_grenades_; }
    void set_mp5_grenades(int n) noexcept { mp5_grenades_ = (n < 0) ? 0 : (n > 10 ? 10 : n); }
    bool give_mp5_grenades(int amount);
    [[nodiscard]] f32 zoom_fov() const noexcept { return zoom_fov_; }
    [[nodiscard]] bool is_zoomed() const noexcept { return zoom_fov_ > 1.0f; }
    [[nodiscard]] bool rpg_laser_on() const noexcept { return rpg_laser_on_; }
    [[nodiscard]] f32 gauss_charge() const noexcept { return gauss_charge_; }
    [[nodiscard]] bool is_gauss_charging() const noexcept { return gauss_charging_; }
    [[nodiscard]] bool is_grenade_primed() const noexcept { return grenade_primed_; }
    [[nodiscard]] f32 grenade_fuse_remaining() const noexcept { return grenade_fuse_; }
    [[nodiscard]] bool is_egon_firing() const noexcept { return egon_firing_; }
    [[nodiscard]] int active_satchels() const noexcept { return active_satchels_; }
    void clear_active_satchels() noexcept { active_satchels_ = 0; }
    void cancel_active_actions() noexcept;

    [[nodiscard]] WeaponId active_weapon() const noexcept { return active_; }
    [[nodiscard]] const WeaponSpec& active_spec() const noexcept { return weapon_spec(active_); }
    [[nodiscard]] const WeaponSlotState& slot(WeaponId id) const noexcept {
        const std::size_t idx = static_cast<std::size_t>(id);
        return slots_[idx < slots_.size() ? idx : 0u];
    }
    [[nodiscard]] bool is_reloading() const noexcept { return reload_timer_ > 0.0f; }
    [[nodiscard]] bool muzzle_flash_active() const noexcept { return muzzle_flash_timer_ > 0.0f; }
    [[nodiscard]] f32 recoil_offset() const noexcept { return recoil_kick_; }
    [[nodiscard]] f32 bob_phase() const noexcept { return bob_phase_; }
    [[nodiscard]] f32 bob_amplitude() const noexcept { return bob_amp_; }
    [[nodiscard]] f32 anim_time() const noexcept { return anim_time_; }
    [[nodiscard]] ModAnimState anim_state() const noexcept { return anim_state_; }
    [[nodiscard]] u32 anim_serial() const noexcept { return anim_serial_; }
    [[nodiscard]] u32 attack_serial() const noexcept { return attack_serial_; }
    // The detonator (v_satchel_radio) replaces the charge in hand while satchels are out
    [[nodiscard]] bool satchel_radio_out() const noexcept { return active_satchels_ > 0 || satchel_radio_timer_ > 0.0f; }

private:
    void set_anim(ModAnimState state) noexcept;
    void advance_shell_reload(WeaponSlotState& slot, std::string& out_aux_sound);
    void finish_throwable_use();
    void reset_action_timers() noexcept;

    std::array<WeaponSlotState, static_cast<std::size_t>(WeaponId::Count)> slots_{};
    WeaponId active_ = WeaponId::Handgun9mm;
    f32 fire_cooldown_ = 0.0f;
    f32 reload_timer_ = 0.0f;
    f32 muzzle_flash_timer_ = 0.0f;
    f32 recoil_kick_ = 0.0f;
    f32 bob_phase_ = 0.0f;
    f32 bob_amp_ = 0.0f;
    f32 anim_time_ = 0.0f;
    ModAnimState anim_state_ = ModAnimState::Idle;
    u32 anim_serial_ = 0;
    u32 attack_serial_ = 0;
    u8 shell_phase_ = 0;              // 0 = magazine reload, 1 = opening, 2 = inserting a shell
    f32 pump_timer_ = 0.0f;           // Shotgun pump sound that follows a shot
    f32 throwable_timer_ = 0.0f;      // Lets a throw finish before the next grenade, mine or snark comes up
    f32 satchel_radio_timer_ = 0.0f;  // Keeps the detonator up for its "fire" animation
    bool prev_fire_ = false;
    bool prev_alt_fire_ = false;
    int mp5_grenades_ = 4;
    f32 zoom_fov_ = 0.0f;
    bool rpg_laser_on_ = true;
    bool gauss_charging_ = false;
    f32 gauss_charge_ = 0.0f;
    f32 gauss_charge_time_ = 0.0f;
    f32 gauss_cell_accum_ = 0.0f;
    int gauss_cells_loaded_ = 0;
    bool grenade_primed_ = false;
    f32 grenade_fuse_ = 3.0f;
    bool egon_firing_ = false;
    int active_satchels_ = 0;
    f32 hornet_regen_accum_ = 0.0f;
};

} // namespace gsr::world

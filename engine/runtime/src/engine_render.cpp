#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

f32 Engine::active_zoom_fov() const noexcept {
    const bool mod_wep = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const f32 fov = mod_wep ? mod_arsenal_.zoom_fov() : weapons_.zoom_fov();
    return (fov > 1.0f && fov < 89.0f && !player_dead_) ? fov : 0.0f;
}

f32 Engine::look_scale() const {
    const f32 zoom_fov = active_zoom_fov();
    if (zoom_fov <= 0.0f) return 1.0f;
    return zoom_fov / std::max(1.0f, console_.get_float("default_fov", 90.0f)) * console_.get_float("zoom_sensitivity_ratio", 1.2f);
}

bool Engine::render_frame(const rhi::FrameInput& input) {
    if (!initialized_ || !device_) {
        return false;
    }
    if (main_menu_state_.visible || console_overlay_open_) {
        stop_weapon_loop_sounds(false);
    }

    const bool want_vsync = console_.get_bool("gl_vsync", false);
    if (device_->vsync_enabled() != want_vsync) {
        device_->set_vsync(want_vsync);
    }
    const bool want_linear = console_.get_bool("r_texture_filter", true);
    const f32 want_aniso = std::clamp(console_.get_float("r_anisotropy", 8.0f), 1.0f, 16.0f);
    if (device_->texture_filter_linear() != want_linear ||
        std::abs(device_->texture_anisotropy() - want_aniso) > 0.25f) {
        device_->set_texture_filter(want_linear, want_aniso);
    }
    {
        rhi::NeuralRenderConfig nr_cfg{};
        const std::string upscaler_str = formats::to_lower_ascii(console_.get_string("r_upscaler", "off"));
        nr_cfg.enabled = console_.get_bool("r_dlss5", false) || (upscaler_str == "dlss5");
        nr_cfg.intensity = std::clamp(console_.get_float("r_dlss5_intensity", 0.5f), 0.0f, 1.0f);
        nr_cfg.style = static_cast<decltype(nr_cfg.style)>(std::clamp(static_cast<int>(std::lround(console_.get_float("r_dlss5_style", 0.0f))), 0, 16));
        nr_cfg.preset = static_cast<decltype(nr_cfg.preset)>(std::clamp(static_cast<int>(std::lround(console_.get_float("r_dlss5_preset", 0.0f))), 0, 16));
        nr_cfg.local_tone_strength = std::clamp(console_.get_float("r_dlss5_local_tone", 0.0f), -1.0f, 1.0f);
        nr_cfg.local_structure_strength = std::clamp(console_.get_float("r_dlss5_local_structure", 0.0f), -1.0f, 1.0f);
        nr_cfg.global_tone_strength = std::clamp(console_.get_float("r_dlss5_global_tone", 0.0f), -1.0f, 1.0f);
        nr_cfg.use_auto_mask = console_.get_bool("r_dlss5_auto_mask", true);
        nr_cfg.skin_structure_strength = std::clamp(console_.get_float("r_dlss5_skin_structure", 0.0f), -1.0f, 1.0f);
        device_->set_neural_render_config(nr_cfg);

        rhi::RayTracingConfig rt_cfg{};
        const int rt_mode_i = std::clamp(static_cast<int>(std::lround(console_.get_float("r_rt_mode", 0.0f))), 0, 2);
        const int rt_debug_i = std::clamp(static_cast<int>(std::lround(console_.get_float("r_rt_debug", 0.0f))), 0, 10);
        rt_cfg.mode = static_cast<rhi::RayTracingMode>(rt_mode_i);
        rt_cfg.debug_view = static_cast<rhi::RayTracingDebugView>(rt_debug_i);
        rt_cfg.shadows = console_.get_bool("r_rt_shadows", true);
        rt_cfg.reflections = console_.get_bool("r_rt_reflections", true);
        rt_cfg.ao = console_.get_bool("r_rt_ao", true);
        rt_cfg.gi = console_.get_bool("r_rt_gi", true);
        rt_cfg.emissive = console_.get_bool("r_rt_emissive", true);
        rt_cfg.denoiser = rhi::parse_rt_denoiser_backend(console_.get_string("r_rt_denoiser", "auto"));
        rt_cfg.upscaler = rhi::parse_upscaler_backend(console_.get_string("r_upscaler", "off"));
        rt_cfg.upscaler_quality = rhi::parse_upscaler_quality(console_.get_string("r_upscaler_quality", "quality"));
        rt_cfg.frame_gen = rhi::parse_frame_gen_mode(console_.get_string("r_frame_gen", "off"));
        rt_cfg.low_latency = rhi::parse_low_latency_mode(console_.get_string("r_reflex", "off"));
        device_->set_ray_tracing_config(rt_cfg);
    }

    poll_async_dns_connect();
    poll_ai_studio_bridge();
    rhi::FrameInput effective = input;
    if (net_client_.is_connected() && !spec_cam_active_) {
        const f32 rec_dt = (smoothed_wall_fps_ > 1.0f) ? std::clamp(1.0f / smoothed_wall_fps_, 0.001f, 0.05f) : (1.0f / 60.0f);
        const Vec3 rec_g = net_client_.sample_reconcile_offset_goldsrc(rec_dt);
        if (std::abs(rec_g.x) > 1e-4f || std::abs(rec_g.y) > 1e-4f || std::abs(rec_g.z) > 1e-4f) {
            const Vec3 rec_y = physics::BspCollisionWorld::goldsrc_to_yup(rec_g);
            effective.camera_position.x += rec_y.x;
            effective.camera_position.y += rec_y.y;
            effective.camera_position.z += rec_y.z;
        }
    }
    effective.fov_degrees = console_.get_float("default_fov", 90.0f);
    effective.overbright_scale = std::clamp(console_.get_float("r_overbright", 1.85f), 0.5f, 3.0f);
    effective.enable_skybox = console_.get_bool("r_skybox", true);
    effective.lightstyles = world::evaluate_goldsrc_lightstyles(effective.time_seconds);
    if (console_.get_bool("r_fullbright", false)) {
        effective.fullbright_mode = true;
    }

    const auto cpu_frame_start = std::chrono::steady_clock::now();
    if (has_wall_frame_tp_) {
        const f32 wall_ms = std::chrono::duration<f32, std::milli>(cpu_frame_start - last_wall_frame_tp_).count();
        const f32 clamped_ms = std::clamp(wall_ms, 0.05f, 250.0f);
        const f32 inst_fps = 1000.0f / clamped_ms;
        smoothed_wall_fps_ = (smoothed_wall_fps_ <= 0.1f) ? inst_fps : (smoothed_wall_fps_ * 0.90f + inst_fps * 0.10f);
        if (frametime_ring_count_ < frametime_ring_ms_.size()) {
            frametime_ring_ms_[frametime_ring_count_++] = clamped_ms;
        } else {
            for (std::size_t k = 1u; k < frametime_ring_ms_.size(); ++k) {
                frametime_ring_ms_[k - 1u] = frametime_ring_ms_[k];
            }
            frametime_ring_ms_.back() = clamped_ms;
        }
    }
    last_wall_frame_tp_ = cpu_frame_start;
    has_wall_frame_tp_ = true;
    const auto disp_pre = device_->display_extent();
    const f32 aspect_pre = static_cast<f32>(std::max(1u, disp_pre.width)) /
                           static_cast<f32>(std::max(1u, disp_pre.height));
    // Apply AI Debug Studio Bot Camera or CS 1.6 Spectator Camera override BEFORE PVS culling
    if (ai_studio_open_ && ai_studio_cam_active_ && has_world_) {
        effective.use_free_camera = true;
        effective.camera_position = ai_studio_cam_eye_yup_;
        effective.camera_yaw = ai_studio_cam_yaw_;
        effective.camera_pitch = ai_studio_cam_pitch_;
    } else if (spec_cam_active_ && has_world_) {
        effective.use_free_camera = true;
        effective.camera_position = spec_cam_eye_yup_;
        effective.camera_yaw = spec_cam_yaw_;
        effective.camera_pitch = spec_cam_pitch_;
    } else if (const auto view = world_sim_.camera_view(); view && has_world_) { // trigger_camera
        const Vec3 look = view->look_goldsrc;
        effective.use_free_camera = true;
        effective.camera_position = physics::BspCollisionWorld::goldsrc_to_yup(view->origin_goldsrc);
        effective.camera_yaw = std::atan2(look.x, look.y);
        effective.camera_pitch = std::clamp(std::asin(std::clamp(look.z, -1.0f, 1.0f)), -1.52f, 1.52f);
    }

    if (!player_dead_ && !effective.use_free_camera && mod_arsenal_.is_active()) {
        const Vec2 punch = mod_arsenal_.punch_angle_deg();
        constexpr f32 kPunchRad = math::kPi / 180.0f;
        effective.camera_pitch = std::clamp(effective.camera_pitch + punch.x * kPunchRad, -1.52f, 1.52f);
        effective.camera_yaw += punch.y * kPunchRad;
    }
    if (cs_nightvision_on_ && cs_has_nightvision_ && !player_dead_) {
        effective.overbright_scale = std::min(3.0f, effective.overbright_scale * 1.45f);
    }

    const bool mod_wep_pre = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const bool mflash_pre = mod_wep_pre ? mod_arsenal_.muzzle_flash_active() : weapons_.muzzle_flash_active();
    const bool dyn_lights_pre = console_.get_bool("r_dynamic", true);
    effective.muzzle_flash = mflash_pre && dyn_lights_pre;
    effective.flashlight_on = flashlight_on_ && !player_dead_ && dyn_lights_pre;
    populate_frame_lighting_and_fx(effective);
    update_world_sprites_and_lightmaps(effective);
    configure_bot_pip_camera(effective, disp_pre.width, disp_pre.height);
    update_pvs_if_needed(effective.camera_position, effective.time_seconds);
    update_animated_studios(effective);
    update_remote_player_meshes(effective, aspect_pre);
    upload_active_viewmodel();
    update_viewmodel_animation();
    last_frame_time_ = effective.time_seconds;

    // Populate 3D first-person viewmodel bob, recoil kick & reload dip (ModArsenal or HL1 WeaponArsenal)
    const bool mod_wep = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const f32 bob_ph = mod_wep ? mod_arsenal_.bob_phase() : weapons_.bob_phase();
    const f32 bob_am = mod_wep ? mod_arsenal_.bob_amplitude() : weapons_.bob_amplitude();
    const f32 rec_off = mod_wep ? mod_arsenal_.recoil_offset() : weapons_.recoil_offset();
    const bool is_rld = mod_wep ? mod_arsenal_.is_reloading() : weapons_.is_reloading();
    const bool mflash = mod_wep ? mod_arsenal_.muzzle_flash_active() : weapons_.muzzle_flash_active();
    const f32 bob_x = std::cos(bob_ph) * bob_am * 0.42f;
    const f32 bob_y = -std::abs(std::sin(bob_ph)) * bob_am * 0.34f;
    const f32 reload_dip = (is_rld && !active_vm_is_mdl_) ? -1.4f : 0.0f; // Real models animate the reload
    const f32 recoil_z = rec_off * 26.0f;
    const f32 zoom_fov = active_zoom_fov();
    if (zoom_fov > 0.0f) {
        effective.fov_degrees = zoom_fov;
    }
    const bool is_hl1_magnum = (!mod_wep && weapons_.active_weapon() == world::WeaponId::Magnum357);
    const bool sniper_scoped = (zoom_fov > 1.0f && zoom_fov <= 42.0f && !player_dead_ && !is_hl1_magnum);
    effective.draw_viewmodel = console_.get_bool("r_drawviewmodel", true) && !world_sim_.camera_view() && !player_dead_ && !sniper_scoped &&
                               !(ai_studio_open_ && ai_studio_cam_active_) &&
                               (mod_wep || weapons_.has_active_weapon());
    const bool dynamic_lights = console_.get_bool("r_dynamic", true);
    effective.muzzle_flash = mflash && dynamic_lights;
    effective.flashlight_on = flashlight_on_ && !player_dead_ && dynamic_lights;
    const f32 rh_sign = console_.get_bool("cl_righthand", true) ? 1.0f : -1.0f;
    const f32 vm_ox = console_.get_float("vm_offset_x", 0.0f) * rh_sign;
    const f32 vm_oy = console_.get_float("vm_offset_y", -1.0f);
    const f32 vm_oz = console_.get_float("vm_offset_z", 0.0f);
    effective.viewmodel_offset = {bob_x + vm_ox, bob_y + reload_dip + (active_vm_is_mdl_ ? vm_oy : 0.0f), recoil_z + vm_oz};
    effective.viewmodel_pitch_kick = rec_off * 2.2f;
    effective.viewmodel_fov_degrees = console_.get_float("vm_fov", 74.0f);
    constexpr f32 kDeg2Rad = math::kPi / 180.0f;
    effective.viewmodel_euler_radians = {
        console_.get_float("vm_pitch", 0.0f) * kDeg2Rad,
        console_.get_float("vm_yaw", 0.0f) * kDeg2Rad,
        console_.get_float("vm_roll", 0.0f) * kDeg2Rad
    };
    effective.viewmodel_scale = console_.get_float("vm_scale", 1.0f);

    // Build 2D Orthographic GoldSrc HUD, PC Main Menu & optional Console Overlay
    const auto disp = device_->display_extent();
    hud_.begin_frame(static_cast<f32>(std::max(1u, disp.width)), static_cast<f32>(std::max(1u, disp.height)));
    if (has_world_ && console_.get_bool("hud_draw", true)) {
        ui::HudStatusState st{};
        st.health = hud_health_;
        st.suit = hud_suit_;
        st.is_scoped = sniper_scoped;
        st.is_dead = player_dead_;
        st.mp_spectating = cs_spectating_ || spec_cam_active_;
        if (spec_cam_active_) {
            st.spectator_mode_label = (spec_cam_mode_ == SpectatorCamMode::FirstPerson)
                ? "FIRST PERSON"
                : ((spec_cam_mode_ == SpectatorCamMode::ThirdPerson) ? "CHASE CAM" : "FREE LOOK");
            st.spectator_target_name = spec_target_name_;
            st.spectator_target_hp = spec_target_hp_;
            st.spectator_target_team = spec_target_team_;
        }
        st.has_suit = (mod_manifest_.kind == formats::ModKind::CounterStrike) || has_suit_;
        st.show_flashlight = (!player_dead_) && ((mod_manifest_.kind != formats::ModKind::CounterStrike && has_suit_) || flashlight_on_ || flashlight_battery_ < 99.5f);
        st.flashlight_on = flashlight_on_ && !player_dead_;
        st.flashlight_battery = std::clamp(static_cast<int>(std::lround(flashlight_battery_)), 0, 100);
        st.pickup_history.reserve(pickup_notices_.size());
        for (const auto& pn : pickup_notices_) {
            st.pickup_history.push_back(pn.notice);
        }
        if (mod_wep) {
            const auto* mdef = mod_arsenal_.active_def();
            const auto* mslot = mod_arsenal_.active_slot_state();
            st.ammo_clip = mslot ? mslot->clip : 0;
            st.ammo_reserve = mslot ? mslot->reserve : 0;
            st.is_melee = mdef->melee;
            st.has_clip = (mdef->clip_size > 0);
            st.secondary_ammo = -1;
            st.charge_ratio = 0.0f;
            st.is_reloading = mod_arsenal_.is_reloading();
            st.muzzle_flash = mod_arsenal_.muzzle_flash_active();
            st.weapon_name = mdef->display_name;
            st.weapon_sprite_name = mdef->classname;
            if (console_.get_bool("cl_dynamiccrosshair", true)) {
                st.crosshair_gap_px = mod_arsenal_.crosshair_gap();
            }
            if (mod_arsenal_.profile() == world::ModProfile::CounterStrike) {
                st.is_cstrike = true;
                st.has_helmet = cs_has_helmet_;
                st.has_defuse_kit = cs_has_defuse_kit_;
                st.player_team = cs_player_team_;
                st.player_yaw_rad = effective.camera_yaw;
                st.crosshair_green = true;
                st.show_money = true;
                st.money_amount = mod_arsenal_.money();
                if (mod_arsenal_.is_silenced()) st.weapon_mode_tag = "SILENCED";
                else if (mod_arsenal_.is_burst_mode()) st.weapon_mode_tag = "BURST (3X)";
                else if (zoom_fov > 1.0f && zoom_fov <= 20.0f) st.weapon_mode_tag = "ZOOM 6X";
                else if (zoom_fov > 1.0f && zoom_fov < 80.0f) st.weapon_mode_tag = "ZOOM 2X";
                const auto& rs = cs_round_.state();
                const int sec = std::max(0, static_cast<int>(std::ceil(rs.phase_timer_s)));
                st.cs_round_time_s = sec;
                st.cs_ct_score = rs.ct_score;
                st.cs_t_score = rs.t_score;
                st.cs_round_banner = rs.winner_banner;
                st.cs_bomb_planted = rs.bomb_planted || cs_match_.c4_planted();
                const Vec3 p_g = player_.origin_goldsrc();
                st.in_buyzone = console_.get_bool("mp_buyanywhere", false) || cs_match_.is_in_buyzone(p_g, cs_player_team_);
                st.in_bomb_site = cs_match_.is_in_bomb_site(p_g);
                st.has_c4 = cs_match_.player_has_c4();
                if (cs_match_.planting_active()) {
                    st.action_progress = cs_match_.plant_progress();
                    st.action_progress_label = "PLANTING C4...";
                } else if (cs_match_.defusing_active()) {
                    st.action_progress = cs_match_.defuse_progress();
                    const bool with_kit = cs_match_.defusing_by_player() ? cs_has_defuse_kit_ : cs_match_.defusing_with_kit();
                    st.action_progress_label = with_kit ? "DEFUSING C4 (KIT)..." : "DEFUSING C4...";
                }
                for (const auto& h : cs_match_.hostages()) {
                    if (h.rescued) {
                        ++st.hostages_rescued;
                    } else if (h.alive) {
                        ++st.hostages_remaining;
                        st.radar_blips.push_back(ui::HudRadarBlip{
                            h.origin_g.x - p_g.x,
                            h.origin_g.y - p_g.y,
                            2u
                        });
                    }
                }
                for (const auto& bot : cs_match_.bots()) {
                    if (!bot.alive) continue;
                    if (bot.team == cs_player_team_) {
                        st.radar_blips.push_back(ui::HudRadarBlip{
                            bot.pos_g.x - p_g.x,
                            bot.pos_g.y - p_g.y,
                            0u
                        });
                    }
                }
                if (cs_match_.c4_planted()) {
                    st.radar_blips.push_back(ui::HudRadarBlip{
                        cs_match_.c4_pos_g().x - p_g.x,
                        cs_match_.c4_pos_g().y - p_g.y,
                        1u
                    });
                } else {
                    for (const auto& dw : cs_match_.dropped_weapons()) {
                        if (dw.is_c4) {
                            st.radar_blips.push_back(ui::HudRadarBlip{
                                dw.pos_g.x - p_g.x,
                                dw.pos_g.y - p_g.y,
                                1u
                            });
                        }
                    }
                }
                st.team_menu_open = team_menu_open_;
                st.team_menu_selected = team_menu_selected_;
                if (buy_menu_open_) {
                    struct CsWeaponSpecMeta {
                        const char* cls;
                        const char* origin;
                        const char* caliber;
                        const char* weight;
                    };
                    static constexpr std::array<CsWeaponSpecMeta, 25> kCsSpecs = {{
                        {"weapon_glock18", "Austria", "9mm Parabellum", "0.9 kg"},
                        {"weapon_usp", "Germany", ".45 ACP", "1.0 kg"},
                        {"weapon_p228", "Switzerland / Germany", ".357 SIG", "1.03 kg"},
                        {"weapon_deagle", "Israel", ".50 Action Express", "1.8 kg"},
                        {"weapon_fiveseven", "Belgium", "5.7x28mm", "0.74 kg"},
                        {"weapon_elite", "Italy", "9mm Parabellum", "2.1 kg"},
                        {"weapon_m3", "Italy", "12 Gauge", "3.5 kg"},
                        {"weapon_xm1014", "Italy", "12 Gauge", "4.0 kg"},
                        {"weapon_mac10", "United States", ".45 ACP", "3.82 kg"},
                        {"weapon_tmp", "Austria", "9mm Parabellum", "1.3 kg"},
                        {"weapon_mp5navy", "Germany", "9mm Parabellum", "3.42 kg"},
                        {"weapon_ump45", "Germany", ".45 ACP", "2.27 kg"},
                        {"weapon_p90", "Belgium", "5.7x28mm", "3.0 kg"},
                        {"weapon_galil", "Israel", "5.56mm NATO", "4.35 kg"},
                        {"weapon_famas", "France", "5.56mm NATO", "3.61 kg"},
                        {"weapon_ak47", "Russia", "7.62x39mm", "4.79 kg"},
                        {"weapon_m4a1", "United States", "5.56mm NATO", "3.22 kg"},
                        {"weapon_sg552", "Switzerland", "5.56mm NATO", "3.1 kg"},
                        {"weapon_aug", "Austria", "5.56mm NATO", "4.09 kg"},
                        {"weapon_scout", "Austria", "7.62mm NATO", "3.3 kg"},
                        {"weapon_awp", "United Kingdom", ".338 Lapua Magnum", "6.0 kg"},
                        {"weapon_g3sg1", "Germany", "7.62mm NATO", "4.41 kg"},
                        {"weapon_sg550", "Switzerland", "5.56mm NATO", "7.02 kg"},
                        {"weapon_m249", "Belgium", "5.56mm Parabellum", "6.0 kg"},
                        {"weapon_shield", "Germany / USA", "Ballistic Composite", "7.5 kg"}
                    }};
                    const int cash = mod_arsenal_.money();
                    st.buy_menu_open = true;
                    st.buy_menu_category = buy_menu_category_;
                    st.buy_menu_selected = buy_menu_selected_;
                    st.buy_menu_quick_hover = buy_menu_quick_hover_;
                    const std::string team_tag = (cs_player_team_ == 1) ? "Terrorist" : "Counter-Terrorist";
                    if (buy_menu_category_ == 0) {
                        st.buy_menu_title = "Buy Item — " + team_tag;
                        st.buy_menu_items = {
                            "1. Handguns (Secondary)",
                            "2. Shotguns (Primary)",
                            "3. Sub-Machine Guns (Primary)",
                            "4. Rifles (Primary)",
                            "5. Machine Guns (Primary)",
                            "6. Primary Weapon Ammo ($60)",
                            "7. Secondary Weapon Ammo ($60)",
                            "8. Equipment",
                            "0. Cancel"
                        };
                        st.buy_menu_affordable = {true, true, true, true, true, cash >= 60, cash >= 60, true, true};
                        static constexpr std::array<const char*, 9> kCatPreview = {
                            "Handguns — Pistols & Sidearms",
                            "Shotguns — Close-Quarters 12-Gauge",
                            "Sub-Machine Guns — High Mobility",
                            "Assault & Sniper Rifles",
                            "FN M249 Para Light Machine Gun",
                            "Refill Primary Weapon Reserve ($60)",
                            "Refill Pistol Reserve ($60)",
                            "Armor, Grenades, Defuse Kit & NVG",
                            "Close Buy Menu"
                        };
                        const int csel = std::clamp(buy_menu_selected_, 0, 8);
                        st.buy_preview_name = kCatPreview[static_cast<std::size_t>(csel)];
                        st.buy_preview_price = "$" + std::to_string(cash) + " Available";
                        st.buy_preview_special = "Click with Mouse or press 1-8";
                        clear_buy_preview_texture();
                    } else if (buy_menu_category_ == 8) {
                        struct EqEntry { const char* label; int cost; const char* tga; const char* desc; };
                        const int helm_cost = (hud_suit_ >= 100 && !cs_has_helmet_) ? 350 : 1000;
                        std::vector<EqEntry> eqs = {
                            {"1. Kevlar Vest", 650, "kevlar", "Protects torso & stomach against gunfire"},
                            {"2. Kevlar + Helmet", helm_cost, "kevlar_helmet", "Full body & ballistic head protection"},
                            {"3. Flashbang", 200, "flashbang", "Temporarily blinds & deafens nearby players"},
                            {"4. HE Grenade", 300, "hegrenade", "High-explosive fragmentation grenade"},
                            {"5. Smoke Grenade", 300, "smokegrenade", "Deploys vision-blocking tactical smoke screen"}
                        };
                        if (cs_player_team_ == 2) {
                            eqs.push_back({"6. Defusal Kit", 200, "defuser", "Halves C4 bomb defusal time from 10s to 5s"});
                            eqs.push_back({"7. Tactical Shield", 2200, "shield", "Ballistic riot shield paired with sidearm"});
                            eqs.push_back({"8. NightVision Goggles", 1250, "nvgs", "Press N to toggle low-light amplification"});
                        } else {
                            eqs.push_back({"6. NightVision Goggles", 1250, "nvgs", "Press N to toggle low-light amplification"});
                        }
                        st.buy_menu_title = "Buy Equipment — " + team_tag;
                        for (const auto& e : eqs) {
                            st.buy_menu_items.push_back(std::string(e.label) + " ($" + std::to_string(e.cost) + ")");
                            st.buy_menu_affordable.push_back(cash >= e.cost);
                        }
                        st.buy_menu_items.push_back("0. Back");
                        st.buy_menu_affordable.push_back(true);
                        if (buy_menu_selected_ >= 0 && static_cast<std::size_t>(buy_menu_selected_) < eqs.size()) {
                            const auto& e = eqs[static_cast<std::size_t>(buy_menu_selected_)];
                            st.buy_preview_name = std::string(e.label).substr(3);
                            st.buy_preview_price = "$" + std::to_string(e.cost);
                            st.buy_preview_special = e.desc;
                            update_buy_preview_texture(e.tga);
                        } else {
                            st.buy_preview_name = "Return to Categories";
                            clear_buy_preview_texture();
                        }
                    } else {
                        static constexpr const char* kCatNames[] = {"", "Buy Handgun", "Buy Shotgun", "Buy Sub-Machine Gun", "Buy Rifle", "Buy Machine Gun"};
                        st.buy_menu_title = std::string(kCatNames[buy_menu_category_]) + " — " + team_tag;
                        const auto bcat = mod_arsenal_.buy_catalog(cs_player_team_);
                        std::vector<const world::DynamicWeaponDef*> filtered;
                        for (const auto* d : bcat) {
                            if (cs_weapon_buy_category(*d) == buy_menu_category_) filtered.push_back(d);
                        }
                        for (std::size_t i = 0; i < filtered.size(); ++i) {
                            st.buy_menu_items.push_back(
                                std::to_string(i + 1) + ". " + filtered[i]->display_name +
                                " ($" + std::to_string(filtered[i]->price) + ")"
                            );
                            st.buy_menu_affordable.push_back(cash >= filtered[i]->price);
                        }
                        st.buy_menu_items.push_back("0. Back");
                        st.buy_menu_affordable.push_back(true);
                        if (buy_menu_selected_ >= 0 && static_cast<std::size_t>(buy_menu_selected_) < filtered.size()) {
                            const auto* sel = filtered[static_cast<std::size_t>(buy_menu_selected_)];
                            st.buy_preview_name = sel->display_name;
                            st.buy_preview_price = "$" + std::to_string(sel->price);
                            st.buy_preview_clip = std::to_string(sel->clip_size) + " / " + std::to_string(sel->max_reserve) + " rounds";
                            const int rpm = (sel->fire_interval > 0.01f) ? static_cast<int>(std::round(60.0f / sel->fire_interval)) : 600;
                            st.buy_preview_rof = std::to_string(rpm) + " rpm";
                            st.buy_preview_origin = "Military Issue";
                            st.buy_preview_caliber = std::to_string(static_cast<int>(sel->damage)) + " base dmg";
                            st.buy_preview_weight = "3.2 kg";
                            for (const auto& m : kCsSpecs) {
                                if (sel->classname == m.cls) {
                                    st.buy_preview_origin = m.origin;
                                    st.buy_preview_caliber = m.caliber;
                                    st.buy_preview_weight = m.weight;
                                    break;
                                }
                            }
                            st.buy_preview_special = (sel->alt_mode == world::WeaponAltMode::SilencerToggle) ? "Detachable Silencer (RMB)"
                                : ((sel->alt_mode == world::WeaponAltMode::BurstToggle) ? "3-Round Burst Mode (RMB)"
                                : ((sel->alt_mode == world::WeaponAltMode::SingleZoom || sel->alt_mode == world::WeaponAltMode::DualZoom) ? "Optical Scope Zoom (RMB)" : "Semi / Full-Auto"));
                            update_buy_preview_texture(sel->classname);
                        } else {
                            st.buy_preview_name = "Return to Categories";
                            clear_buy_preview_texture();
                        }
                    }
                }
            }
            // Populate authentic 1..5 multi-weapon buckets + legacy flat bar for CS 1.6
            const auto owned = mod_arsenal_.owned_weapons();
            for (u8 s = 1; s <= 5; ++s) {
                bool added_flat = false;
                for (u32 idx : owned) {
                    const auto& d = mod_arsenal_.catalog()[idx];
                    if (d.hud_slot == s) {
                        const std::string spr = d.classname;
                        f32 ratio = -1.0f;
                        bool empty = false;
                        if (!d.melee && (d.clip_size > 0 || d.max_reserve > 0) && d.classname != "weapon_c4") {
                            ratio = 1.0f;
                            const auto* sl = mod_arsenal_.slot_state(idx);
                            if (sl) {
                                const int tot = std::max(0, sl->clip) + std::max(0, sl->reserve);
                                const int cap = std::max(1, d.clip_size + d.max_reserve);
                                ratio = std::clamp(static_cast<f32>(tot) / static_cast<f32>(cap), 0.0f, 1.0f);
                                empty = (tot <= 0);
                            }
                        }
                        const bool is_act = (idx == mod_arsenal_.active_index());
                        if (is_act) {
                            st.active_weapon_bucket = static_cast<int>(s - 1u);
                        }
                        st.weapon_buckets[static_cast<std::size_t>(s - 1u)].push_back(
                            ui::HudStatusState::WeaponBucketItem{d.display_name.substr(0, 12), spr, ratio, is_act, -1.0f, empty}
                        );
                        if (!added_flat) {
                            if (is_act) {
                                st.active_slot_bar_index = static_cast<int>(st.weapon_slots_bar.size());
                            }
                            st.weapon_slots_bar.push_back("[" + std::to_string(s) + "] " + d.display_name.substr(0, 10));
                            st.weapon_slots_sprites.push_back(spr);
                            st.weapon_slots_ammo_ratio.push_back(ratio);
                            added_flat = true;
                        }
                    }
                }
            }
        } else if (!weapons_.has_active_weapon()) {
            st.ammo_clip = 0;
            st.ammo_reserve = 0;
            st.is_melee = true;
            st.has_clip = false;
            st.secondary_ammo = -1;
            st.charge_ratio = 0.0f;
            st.is_reloading = false;
            st.muzzle_flash = false;
            st.weapon_name.clear();
            st.weapon_sprite_name.clear();
        } else {
            const auto& spec = weapons_.active_spec();
            const auto& slot = weapons_.slot(weapons_.active_weapon());
            st.ammo_clip = slot.clip;
            st.ammo_reserve = slot.reserve;
            st.is_melee = spec.melee;
            st.has_clip = (spec.clip_size > 0);
            st.secondary_ammo = (weapons_.active_weapon() == world::WeaponId::Mp5) ? weapons_.mp5_grenades() : -1;
            st.charge_ratio = weapons_.gauss_charge();
            st.is_reloading = weapons_.is_reloading();
            st.muzzle_flash = weapons_.muzzle_flash_active();
            st.weapon_name = spec.display_name;

            // Populate authentic HL1 1..5 multi-weapon buckets (all owned weapons grouped under their slot key!)
            static constexpr std::pair<world::WeaponId, const char*> kHl1Buckets[] = {
                {world::WeaponId::Crowbar, "weapon_crowbar"},
                {world::WeaponId::Handgun9mm, "weapon_9mmhandgun"},
                {world::WeaponId::Magnum357, "weapon_357"},
                {world::WeaponId::Mp5, "weapon_9mmar"},
                {world::WeaponId::Shotgun, "weapon_shotgun"},
                {world::WeaponId::Crossbow, "weapon_crossbow"},
                {world::WeaponId::Rpg, "weapon_rpg"},
                {world::WeaponId::Gauss, "weapon_gauss"},
                {world::WeaponId::Egon, "weapon_egon"},
                {world::WeaponId::Hornetgun, "weapon_hornetgun"},
                {world::WeaponId::HandGrenade, "weapon_handgrenade"},
                {world::WeaponId::Satchel, "weapon_satchel"},
                {world::WeaponId::Tripmine, "weapon_tripmine"},
                {world::WeaponId::Snark, "weapon_snark"},
            };
            for (const auto& [wid, spr_name] : kHl1Buckets) {
                const auto& wsl = weapons_.slot(wid);
                if (!wsl.owned) continue;
                const auto& wsp = world::weapon_spec(wid);
                f32 ratio = -1.0f;
                bool empty = false;
                if (!wsp.melee && (wsp.clip_size > 0 || wsp.max_reserve > 0)) {
                    const int tot = std::max(0, wsl.clip) + std::max(0, wsl.reserve);
                    const int cap = std::max(1, wsp.clip_size + wsp.max_reserve);
                    ratio = std::clamp(static_cast<f32>(tot) / static_cast<f32>(cap), 0.0f, 1.0f);
                    empty = (tot <= 0);
                }
                const f32 sec_ratio = (wid == world::WeaponId::Mp5)
                    ? std::clamp(static_cast<f32>(weapons_.mp5_grenades()) / 10.0f, 0.0f, 1.0f)
                    : -1.0f;
                const bool is_act = (wid == weapons_.active_weapon());
                const std::size_t b_idx = (wsp.hud_slot >= 1u && wsp.hud_slot <= 5u)
                                              ? static_cast<std::size_t>(wsp.hud_slot - 1u)
                                              : 0u;
                if (is_act) {
                    st.weapon_sprite_name = spr_name;
                    st.active_weapon_bucket = static_cast<int>(b_idx);
                    st.active_slot_bar_index = static_cast<int>(st.weapon_slots_bar.size());
                }
                st.weapon_buckets[b_idx].push_back(
                    ui::HudStatusState::WeaponBucketItem{std::string(wsp.display_name).substr(0, 12), spr_name, ratio, is_act, sec_ratio, empty}
                );
                st.weapon_slots_bar.push_back(std::string(wsp.display_name).substr(0, 12));
                st.weapon_slots_sprites.push_back(spr_name);
                st.weapon_slots_ammo_ratio.push_back(ratio);
            }
        }
        if (cs_nightvision_on_ && cs_has_nightvision_ && !player_dead_ && flash_rgba_[3] < 0.25f) {
            st.flash_r = 0.08f;
            st.flash_g = 0.92f;
            st.flash_b = 0.22f;
            st.flash_a = 0.22f;
        } else {
            st.flash_r = flash_rgba_[0];
            st.flash_g = flash_rgba_[1];
            st.flash_b = flash_rgba_[2];
            st.flash_a = flash_rgba_[3];
        }
        st.show_crosshair = console_.get_bool("crosshair", true) && !player_dead_;
        st.show_use_prompt = (mod_manifest_.kind != formats::ModKind::CounterStrike) && world_sim_.has_nearby_usable() && !player_dead_;
        st.on_ladder = player_.is_on_ladder();
        st.water_level = player_.water_level();
        st.noclip = player_.is_noclip();
        st.map_label = world_info_.map_name;
        st.is_multiplayer = net_client_.is_connected();
        st.chat_lines = chat_lines_;
        st.kill_feed = kill_feed_;
        st.kill_feed_entries.reserve(kill_feed_entries_.size());
        for (const auto& tke : kill_feed_entries_) {
            st.kill_feed_entries.push_back(tke.entry);
        }
        const bool is_hl1_dm = !st.is_cstrike && !is_hl1_campaign_map(world_info_.map_name);
        st.titles = hud_titles();
        const bool bounty_active = cs_match_.is_bounty_coalition_active();
        const i32 bounty_target_id = bounty_active ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;
        st.bounty_coalition_active = bounty_active;
        st.show_scoreboard = scoreboard_open_ && (net_client_.is_connected() || st.is_cstrike || is_hl1_dm);
        st.voice_transmitting = voice_ptt_active_ && console_.get_bool("voice_enable", true);
        if (net_client_.is_connected()) {
            st.voice_speakers = net_client_.active_voice_speakers();
        }
        if (st.voice_transmitting) {
            st.voice_speakers.push_back(console_.get_string("name", "Freeman") + " (MIC)");
        }
        if (st.show_scoreboard && !net_client_.is_connected()) {
            st.scoreboard.push_back(ui::HudScoreEntry{
                console_.get_string("name", "Player"),
                local_cs_kills_, local_cs_deaths_, 0,
                st.is_cstrike ? cs_player_team_ : world::kCsTeamNone,
                true, player_dead_, false,
                bounty_active && bounty_target_id == 0
            });
            for (const auto& bot : cs_match_.bots()) {
                st.scoreboard.push_back(ui::HudScoreEntry{
                    bot.name, bot.kills, bot.deaths, 0,
                    st.is_cstrike ? bot.team : world::kCsTeamNone,
                    false, !bot.alive, true,
                    bounty_active && bounty_target_id == bot.id
                });
            }
            ui::sort_scoreboard_entries(st.scoreboard);
        }
        st.hitmarker_alpha = console_.get_bool("cl_hitmarker", false)
            ? std::clamp(hitmarker_timer_ / 0.25f, 0.0f, 1.0f)
            : 0.0f;
        st.hitmarker_kill = hitmarker_kill_;
        st.chat_input_open = chat_input_open_;
        st.chat_input_team = chat_input_team_;
        st.chat_input_text = chat_input_buffer_;
        if (st.is_multiplayer) {
            st.ping_ms = static_cast<int>(net_client_.ping_ms());
            const auto& ms = net_client_.match_state();
            if (ms.game_mode == net::GameMode::TeamDeathmatch) st.mp_mode_label = "TDM";
            else if (ms.game_mode == net::GameMode::Coop) st.mp_mode_label = "COOP";
            else st.mp_mode_label = "DM";
            st.mp_time_remaining_s = static_cast<int>(ms.time_remaining_s);
            st.mp_frag_limit = static_cast<int>(ms.frag_limit);
            st.mp_red_score = static_cast<int>(ms.red_score);
            st.mp_blue_score = static_cast<int>(ms.blue_score);
            st.mp_intermission = ms.intermission;
            st.mp_winner_name = ms.winner_name;
            if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
                st.frags = static_cast<int>(ls->frags);
                st.deaths = static_cast<int>(ls->deaths);
                st.mp_spectating = (ls->flags & net::kStateSpectating) != 0u;
                if (st.is_cstrike && !st.mp_spectating) {
                    if (ls->team == net::TeamId::Red) cs_player_team_ = 1u;
                    else if (ls->team == net::TeamId::Blue) cs_player_team_ = 2u;
                }
            }

            if (st.show_scoreboard) {
                for (const auto& p : net_client_.active_players()) {
                    st.scoreboard.push_back(ui::HudScoreEntry{
                        p.name, p.frags, p.deaths, static_cast<int>(p.ping_ms),
                        static_cast<u8>(p.team),
                        p.slot == net_client_.local_slot(),
                        false, false, false
                    });
                }
                if (net_server_.is_running()) {
                    for (const auto& bot : cs_match_.bots()) {
                        st.scoreboard.push_back(ui::HudScoreEntry{
                            bot.name, bot.kills, bot.deaths, 0,
                            st.is_cstrike ? bot.team : world::kCsTeamNone,
                            false, !bot.alive, true,
                            bounty_active && bounty_target_id == bot.id
                        });
                    }
                }
                ui::sort_scoreboard_entries(st.scoreboard);
            }
        }
        if (console_.get_bool("vm_debug", false)) {
            auto fmt1 = [](f32 v) {
                char b[24];
                std::snprintf(b, sizeof(b), "%.1f", v);
                return std::string(b);
            };
            st.debug_lines.push_back(
                "VM DEBUG: " + st.weapon_name +
                " (" + std::string(active_vm_is_mdl_ ? "MDL" : "PROC") + ") | F7 ROT | F8 DUMP"
            );
            if (!scratch_vm_gpu_.empty()) {
                f32 mnx = 1e9f, mny = 1e9f, mnz = 1e9f, mxx = -1e9f, mxy = -1e9f, mxz = -1e9f;
                for (const auto& v : scratch_vm_gpu_) {
                    mnx = std::min(mnx, v.pos[0]); mxx = std::max(mxx, v.pos[0]);
                    mny = std::min(mny, v.pos[1]); mxy = std::max(mxy, v.pos[1]);
                    mnz = std::min(mnz, v.pos[2]); mxz = std::max(mxz, v.pos[2]);
                }
                st.debug_lines.push_back(
                    "BBOX X[" + fmt1(mnx) + ".." + fmt1(mxx) +
                    "] Y[" + fmt1(mny) + ".." + fmt1(mxy) +
                    "] Z[" + fmt1(mnz) + ".." + fmt1(mxz) + "]"
                );
            }
            st.debug_lines.push_back(
                "ROT_MODE=" + std::to_string(active_vm_rot_mode_) +
                "  FOV=" + fmt1(effective.viewmodel_fov_degrees) +
                "  SCALE=" + fmt1(effective.viewmodel_scale) +
                "  OFS=(" + fmt1(vm_ox) + "," + fmt1(vm_oy) + "," + fmt1(vm_oz) + ")"
            );
            st.debug_lines.push_back(
                "EULER P=" + fmt1(console_.get_float("vm_pitch", 0.0f)) +
                " Y=" + fmt1(console_.get_float("vm_yaw", 0.0f)) +
                " R=" + fmt1(console_.get_float("vm_roll", 0.0f)) +
                " | ~ CONSOLE: vm_offset_y / vm_pitch / vm_yaw / vm_reset"
            );
        }
        const int hud_bot_dbg = static_cast<int>(console_.get_float("bot_debug", 0.0f));
        if (hud_bot_dbg > 0) {
            const auto& bots = cs_match_.bots();
            if (st.is_cstrike && !cs_match_.is_deathmatch_mode()) {
                int alive_t = 0, alive_ct = 0;
                for (const auto& b : bots) {
                    if (!b.alive) continue;
                    if (b.team == world::kCsTeamT) ++alive_t;
                    else if (b.team == world::kCsTeamCT) ++alive_ct;
                }
                st.debug_lines.push_back(
                    "CS BOT DEBUG (lvl=" + std::to_string(hud_bot_dbg) +
                    ") | BOTS=" + std::to_string(bots.size()) +
                    " (T:" + std::to_string(alive_t) + " CT:" + std::to_string(alive_ct) +
                    ") | NAV_NODES=" + std::to_string(cs_match_.nav_node_count()) +
                    " | DIFF=" + std::to_string(cs_match_.bot_settings().bot_difficulty)
                );
            } else {
                int alive_ffa = 0;
                for (const auto& b : bots) {
                    if (b.alive) ++alive_ffa;
                }
                st.debug_lines.push_back(
                    "HL1 DM BOT DEBUG (lvl=" + std::to_string(hud_bot_dbg) +
                    ") | FFA BOTS=" + std::to_string(alive_ffa) + "/" + std::to_string(bots.size()) +
                    " | NAV_NODES=" + std::to_string(cs_match_.nav_node_count()) +
                    " | DIFF=" + std::to_string(cs_match_.bot_settings().bot_difficulty)
                );
            }
            const bool coal_active = cs_match_.is_bounty_coalition_active();
            const i32 coal_target = coal_active ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;
            if (coal_active) {
                std::array<ai::ClearedSectorRecord, ai::SquadBlackboard::kMaxClearedSectors> clr{};
                const std::size_t n_clr = cs_match_.ai_squad(0u).collect_cleared_sectors(
                    cs_match_.ai_sim_time_s(), clr, 12.0f
                );
                st.debug_lines.push_back(
                    "COALITION ACTIVE -> TARGET=" + std::to_string(coal_target) +
                    " (FRAGS=" + std::to_string(cs_match_.ai_squad(0u).bounty().target_frags) +
                    " LEAD=+" + std::to_string(cs_match_.ai_squad(0u).bounty().target_lead) +
                    " CLEARED_SECTORS=" + std::to_string(n_clr) + ")"
                );
            }
            int shown = 0;
            for (const auto& b : bots) {
                if (!b.alive || shown >= 16) continue;
                const f32 spd_xy = std::sqrt(b.vel_g.x * b.vel_g.x + b.vel_g.y * b.vel_g.y);
                const char* state_lbl = "NAV";
                if (b.reload_timer > 0.0f) state_lbl = "RELOAD";
                else if (b.cached_enemy_visible) state_lbl = (coal_active && b.id != coal_target) ? "HUNT-LOS" : "COMBAT";
                else if (coal_active && b.id != coal_target) state_lbl = "SEARCH";
                else if (b.investigate_timer > 0.0f) state_lbl = "SOUND";
                char line[192];
                std::snprintf(
                    line, sizeof(line),
                    "#%-2d %-9.9s %-10.10s HP:%3.0f SPD:%3.0f WP:%2zu/%-2zu %-8s%s",
                    b.id,
                    b.name.c_str(),
                    b.weapon_name.c_str(),
                    b.health,
                    spd_xy,
                    b.nav_path_idx,
                    b.nav_path.size(),
                    state_lbl,
                    b.stuck_timer > 0.35f ? " [STUCK]" : ""
                );
                st.debug_lines.emplace_back(line);
                ++shown;
            }
            if (hud_bot_dbg >= 3) {
                const auto brain_lines = cs_match_.build_bot_debug_lines(3);
                for (const auto& bl : brain_lines) {
                    if (bl.rfind("BRAIN ", 0) == 0) {
                        st.debug_lines.push_back(bl);
                    }
                }
            }
        }
        last_hud_debug_lines_ = st.debug_lines;
        st.show_fps_counter = console_.get_bool("cl_showfps", false);
        st.current_fps = smoothed_wall_fps_;
        const std::string_view backend_sv = rhi::to_string(device_->info().backend);
        const int ng_mode = std::clamp(static_cast<int>(console_.get_float("net_graph", 0.0f) + 0.5f), 0, 3);
        if (ng_mode > 0) {
            const auto fstats = device_->last_frame_stats();
            st.show_net_graph = true;
            st.net_graph_mode = ng_mode;
            st.net_graph_frametimes_ms = frametime_ring_ms_;
            st.net_graph_sample_count = frametime_ring_count_;
            char l1[144], l2[144], l3[144];
            const f32 disp_fps = (smoothed_wall_fps_ > 0.1f) ? smoothed_wall_fps_ : ((cpu_frame_ms_ > 0.01f) ? (1000.0f / cpu_frame_ms_) : 0.0f);
            std::snprintf(l1, sizeof(l1), "FPS: %.0f  MS: %.2f  RHI: %.*s%s",
                          disp_fps, cpu_frame_ms_,
                          static_cast<int>(backend_sv.size()), backend_sv.data(),
                          "");
            if (net_client_.is_connected()) {
                const auto ng = net_client_.net_graph_stats();
                std::snprintf(l2, sizeof(l2), "IN:%.1fKB/s OUT:%.1fKB/s PING:%ums LOSS:%.1f%%",
                              ng.in_kbps, ng.out_kbps, ng.ping_ms, ng.packet_loss_pct);
                std::snprintf(l3, sizeof(l3), "INTERP:%.0fms SNAP:%.0fHz(%u) DRAWS:%u TRIS:%.1fk",
                              ng.interp_ms, ng.snap_rate_hz, ng.buffered_snaps,
                              fstats.draw_calls, static_cast<f32>(fstats.triangles) * 0.001f);
            } else {
                std::snprintf(l2, sizeof(l2), "LOCAL  BOTS:%zu  DRAWS:%u  TRIS:%.1fk",
                              cs_match_.bots().size(), fstats.draw_calls,
                              static_cast<f32>(fstats.triangles) * 0.001f);
                std::snprintf(l3, sizeof(l3), "WORLD:%u  DYN:%u  CULLED:%u",
                              fstats.world_batches, fstats.dyn_batches, last_culled_entities_);
            }
            st.net_graph_line1 = l1;
            st.net_graph_line2 = l2;
            st.net_graph_line3 = l3;
        }
        if (console_.get_bool("r_speeds", false)) {
            const auto fstats = device_->last_frame_stats();
            char rbuf[192];
            std::snprintf(
                rbuf, sizeof(rbuf),
                "R_SPEEDS [%.*s%s]: %.2fms | DRAWS: %u (W:%u D:%u) | TRIS: %.1fk | CULLED: %u",
                static_cast<int>(backend_sv.size()), backend_sv.data(),
                "",
                cpu_frame_ms_,
                fstats.draw_calls,
                fstats.world_batches,
                fstats.dyn_batches,
                static_cast<f32>(fstats.triangles) * 0.001f,
                last_culled_entities_
            );
            st.debug_lines.push_back(rbuf);
        }
        populate_crosshair_and_menu_hud(st);
        hud_.draw_goldsrc_hud(st);
        draw_bot_pip_hud_overlay(disp.width, disp.height);

        if (client_bridge_.is_loaded()) {
            client_bridge_.redraw(effective.time_seconds);
        }
    }
    if (main_menu_state_.visible) {
        hud_.draw_main_menu(main_menu_state_);
    }
    if (create_server_dialog_.visible) {
        ui::draw_create_server_dialog(hud_, create_server_dialog_);
    }
    if (server_browser_dialog_.visible) {
        ui::draw_server_browser_dialog(hud_, server_browser_dialog_);
    }
    if (options_dialog_.visible) {
        ui::draw_options_dialog(hud_, options_dialog_);
    }
    if (motd_dialog_.visible) {
        ui::draw_motd_dialog(hud_, motd_dialog_);
    }
    refresh_ai_studio_cached_snapshot();
    if (console_overlay_open_) {
        hud_.draw_console_overlay(
            console_.history(),
            console_input_,
            console_scroll_offset_,
            compute_console_autocomplete_hint()
        );
    }

    const auto& hud_v = hud_.vertices();
    scratch_hud_verts_.clear();
    scratch_hud_verts_.reserve(hud_v.size());
    for (const auto& v : hud_v) {
        scratch_hud_verts_.push_back(rhi::HudVertexData{
            {v.pos[0], v.pos[1]},
            {v.uv[0], v.uv[1]},
            {v.color[0], v.color[1], v.color[2], v.color[3]}
        });
    }
    device_->update_hud_vertices(scratch_hud_verts_);
    const auto& hud_b = hud_.batches();
    scratch_hud_batches_.clear();
    scratch_hud_batches_.reserve(hud_b.size());
    for (const auto& b : hud_b) {
        scratch_hud_batches_.push_back(rhi::HudDrawBatch{
            b.first_vertex,
            b.vertex_count,
            static_cast<rhi::UiTextureSlot>(b.texture),
            b.additive,
            b.has_clip,
            b.clip_x,
            b.clip_y,
            b.clip_w,
            b.clip_h
        });
    }
    device_->update_hud_batches(scratch_hud_batches_);

    submit_rt_frame_motion(effective);
    const bool ok = device_->render_demo_frame(effective);
    const f32 frame_ms = std::chrono::duration<f32, std::milli>(
        std::chrono::steady_clock::now() - cpu_frame_start
    ).count();
    cpu_frame_ms_ = (cpu_frame_ms_ <= 0.001f) ? frame_ms : (cpu_frame_ms_ * 0.88f + frame_ms * 0.12f);
    if (ok) {
        ++frame_index_;
    }
    return ok;
}

} // namespace gsr::runtime

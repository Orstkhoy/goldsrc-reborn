#include "gsr/runtime/engine.hpp"
#include "gsr/ui/hud_hl1_weapons.hpp"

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

bool Engine::ensure_sound_loaded(std::string_view clip_path) {
    const std::string norm = normalize_sound_clip_path(clip_path);
    if (norm.empty()) {
        return false;
    }
    if (audio_.has_clip(norm)) {
        return true;
    }
    {
        std::scoped_lock lock(asset_mutex_);
        if (missing_sound_cache_.count(norm) > 0u) {
            return false;
        }
    }

    std::vector<std::string> candidates;
    candidates.reserve(6u);
    candidates.push_back(norm);

    // Smart CS 1.6 / GoldSrc mod filename fallbacks when exact WAV variant is absent
    auto push_unique = [&](std::string cand) {
        if (!cand.empty() && std::find(candidates.begin(), candidates.end(), cand) == candidates.end()) {
            candidates.push_back(std::move(cand));
        }
    };
    if (norm == "weapons/usp_unsil-1.wav") {
        push_unique("weapons/usp1.wav");
        push_unique("weapons/usp_unsil-2.wav");
        push_unique("weapons/usp2.wav");
    } else if (norm == "weapons/m4a1_unsil-1.wav") {
        push_unique("weapons/m4a1-1.wav");
        push_unique("weapons/m4a1_unsil-2.wav");
        push_unique("weapons/m4a1-2.wav");
    } else if (const auto pos = norm.find("_unsil-1.wav"); pos != std::string::npos) {
        const std::string prefix = norm.substr(0u, pos);
        push_unique(prefix + "-1.wav");
        push_unique(prefix + "1.wav");
        push_unique(prefix + "_unsil-2.wav");
    }

    if (norm.size() > 6u && norm.compare(norm.size() - 6u, 6u, "-1.wav") == 0) {
        const std::string stem = norm.substr(0u, norm.size() - 6u);
        push_unique(stem + "-2.wav");
        push_unique(stem + "1.wav");
        push_unique(stem + "2.wav");
    } else if (norm.size() > 6u && norm.compare(norm.size() - 6u, 6u, "-2.wav") == 0) {
        const std::string stem = norm.substr(0u, norm.size() - 6u);
        push_unique(stem + "-1.wav");
        push_unique(stem + "1.wav");
    } else if (norm.size() > 5u && norm.compare(norm.size() - 5u, 5u, "1.wav") == 0) {
        const std::string stem = norm.substr(0u, norm.size() - 5u);
        push_unique(stem + "-1.wav");
        push_unique(stem + "2.wav");
    }

    if (norm.rfind("weapons/hegrenade-", 0u) == 0u) {
        push_unique("weapons/explode3.wav"); // Mods without the CS 1.6 recording
    }

    for (const std::string& cand : candidates) {
        std::vector<u8> bytes = read_ui_asset_bytes("sound/" + cand);
        if (bytes.empty()) {
            if (auto vb = vfs_.read_file("sound/" + cand); vb && !vb.value().empty()) {
                bytes = std::move(vb.value());
            }
        }
        if (!bytes.empty() && audio_.load_audio_bytes(norm, bytes)) {
            return true;
        }
    }

    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.insert(norm);
    }
    return false;
}

u32 Engine::play_sound_auto(const audio::PlayDesc& desc) {
    const std::string norm = normalize_sound_clip_path(desc.clip_name);
    if (norm.empty()) {
        return 0u;
    }
    (void)ensure_sound_loaded(norm);
    audio::PlayDesc resolved = desc;
    resolved.clip_name = norm;
    return audio_.play(resolved);
}

void Engine::set_main_menu_state(ui::MainMenuState menu) {
    main_menu_state_ = std::move(menu);
    if (main_menu_state_.visible) {
        class_menu_open_ = false;
        radio_menu_page_ = 0;
        cancel_fastswitch_preview();
        clear_held_key_binds();
        stop_weapon_loop_sounds(false);
    }
}

void Engine::toggle_console_overlay() {
    console_overlay_open_ = !console_overlay_open_;
    if (console_overlay_open_) {
        console_history_cursor_ = -1;
        console_scroll_offset_ = 0;
        cancel_fastswitch_preview();
        clear_held_key_binds();
        stop_weapon_loop_sounds(false);
    }
}

void Engine::stop_weapon_loop_sounds(bool play_egon_off_sfx) {
    if (gauss_charge_voice_ != 0u) {
        audio_.stop_voice(gauss_charge_voice_);
        gauss_charge_voice_ = 0u;
    }
    if (egon_beam_voice_ != 0u) {
        audio_.stop_voice(egon_beam_voice_);
        egon_beam_voice_ = 0u;
        if (play_egon_off_sfx && ensure_sound_loaded("weapons/egon_off1.wav")) {
            audio::PlayDesc off_desc{};
            off_desc.clip_name = "weapons/egon_off1.wav";
            off_desc.spatial = false;
            off_desc.volume = 0.72f;
            off_desc.pitch = 1.0f;
            off_desc.loop = false;
            (void)play_sound_auto(off_desc);
        }
    }
}

void Engine::update_weapon_loop_sounds() {
    const bool allow_hl_loops = has_world_ && !mod_arsenal_.is_active() && !player_dead_ &&
                                !main_menu_state_.visible && !console_overlay_open_;
    const bool want_gauss = allow_hl_loops &&
                            weapons_.active_weapon() == world::WeaponId::Gauss &&
                            weapons_.is_gauss_charging();
    const bool want_egon = allow_hl_loops &&
                           weapons_.active_weapon() == world::WeaponId::Egon &&
                           weapons_.is_egon_firing();

    if (want_gauss) {
        const f32 pitch = 1.0f + std::clamp(weapons_.gauss_charge(), 0.0f, 1.0f) * 1.45f;
        if (gauss_charge_voice_ == 0u || !audio_.is_voice_active(gauss_charge_voice_)) {
            std::string clip;
            if (ensure_sound_loaded("weapons/gauss_spin.wav")) {
                clip = "weapons/gauss_spin.wav";
            } else if (ensure_sound_loaded("ambience/pulsemachine.wav")) {
                clip = "ambience/pulsemachine.wav";
            } else {
                clip = "ambience/labdrone1.wav";
            }
            audio::PlayDesc desc{};
            desc.clip_name = std::move(clip);
            desc.spatial = false;
            desc.volume = 0.72f;
            desc.pitch = pitch;
            desc.loop = true;
            gauss_charge_voice_ = play_sound_auto(desc);
        } else {
            audio_.set_voice_pitch(gauss_charge_voice_, pitch);
        }
    } else if (gauss_charge_voice_ != 0u) {
        audio_.stop_voice(gauss_charge_voice_);
        gauss_charge_voice_ = 0u;
    }

    if (want_egon) {
        if (egon_beam_voice_ == 0u || !audio_.is_voice_active(egon_beam_voice_)) {
            if (egon_beam_voice_ == 0u && ensure_sound_loaded("weapons/egon_windup2.wav")) {
                audio::PlayDesc windup{};
                windup.clip_name = "weapons/egon_windup2.wav";
                windup.spatial = false;
                windup.volume = 0.78f;
                windup.pitch = 1.0f;
                windup.loop = false;
                (void)play_sound_auto(windup);
            }
            const bool has_egon_run = ensure_sound_loaded("weapons/egon_run3.wav");
            audio::PlayDesc desc{};
            desc.clip_name = has_egon_run ? "weapons/egon_run3.wav" : "ambience/labdrone1.wav";
            desc.spatial = false;
            desc.volume = 0.80f;
            desc.pitch = has_egon_run ? 1.0f : 1.80f;
            desc.loop = true;
            egon_beam_voice_ = play_sound_auto(desc);
        }
    } else if (egon_beam_voice_ != 0u) {
        audio_.stop_voice(egon_beam_voice_);
        egon_beam_voice_ = 0u;
        if (allow_hl_loops && weapons_.active_weapon() == world::WeaponId::Egon &&
            ensure_sound_loaded("weapons/egon_off1.wav")) {
            audio::PlayDesc off_desc{};
            off_desc.clip_name = "weapons/egon_off1.wav";
            off_desc.spatial = false;
            off_desc.volume = 0.72f;
            off_desc.pitch = 1.0f;
            off_desc.loop = false;
            (void)play_sound_auto(off_desc);
        }
    }
}

void Engine::push_pickup_notice(std::string sprite_name, int count) {
    if (sprite_name.empty()) return;
    if (pickup_notices_.size() >= 6u) {
        pickup_notices_.erase(pickup_notices_.begin());
    }
    TimedPickupNotice item{};
    item.notice.sprite_name = std::move(sprite_name);
    item.notice.count = count;
    item.notice.alpha = 1.0f;
    item.timer_s = 3.5f;
    pickup_notices_.push_back(std::move(item));
}

void Engine::play_ui_sound(bool click) {
    if (click) {
        if (ensure_sound_loaded("ui/buttonclick.wav")) {
            play_sound_auto({"ui/buttonclick.wav", {}, false, 0.72f, 1.0f});
        } else if (ensure_sound_loaded("buttons/button9.wav")) {
            play_sound_auto({"buttons/button9.wav", {}, false, 0.55f, 1.0f});
        }
    } else {
        if (ensure_sound_loaded("ui/buttonrollover.wav")) {
            play_sound_auto({"ui/buttonrollover.wav", {}, false, 0.55f, 1.0f});
        }
    }
}

void Engine::load_original_ui_resources() {
    const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike);

    // 1. VGUI2 Color Scheme (resource/ClientScheme.res -> resource/TrackerScheme.res)
    vgui_scheme_ = formats::default_vgui_scheme(is_cs);
    if (auto bytes = read_ui_asset_bytes("resource/ClientScheme.res"); !bytes.empty()) {
        const std::string_view txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        vgui_scheme_ = formats::parse_client_scheme_res(txt, is_cs);
    } else if (auto tbytes = read_ui_asset_bytes("resource/TrackerScheme.res"); !tbytes.empty()) {
        const std::string_view txt(reinterpret_cast<const char*>(tbytes.data()), tbytes.size());
        vgui_scheme_ = formats::parse_client_scheme_res(txt, is_cs);
    }
    hud_.set_vgui_scheme(vgui_scheme_);

    // 2. Original Main Menu definition (resource/GameMenu.res)
    game_menu_entries_.clear();
    if (auto bytes = read_ui_asset_bytes("resource/GameMenu.res"); !bytes.empty()) {
        const std::string_view txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        game_menu_entries_ = formats::parse_game_menu_res(txt);
    }
    if (game_menu_entries_.empty()) {
        game_menu_entries_ = formats::default_game_menu_entries(is_cs);
    }

    // 3. Original Main Menu Background (resource/BackgroundLayout.txt + stitched 800_*_loading.tga)
    bool bg_loaded = false;
    if (device_) {
        if (auto layout_bytes = read_ui_asset_bytes("resource/BackgroundLayout.txt"); !layout_bytes.empty()) {
            const std::string_view ltxt(reinterpret_cast<const char*>(layout_bytes.data()), layout_bytes.size());
            const auto tiles = formats::parse_background_layout(ltxt);
            if (!tiles.empty()) {
                auto stitched = formats::stitch_background_tiles(tiles, [&](std::string_view p) {
                    return read_ui_asset_bytes(p);
                });
                if (stitched.ok() && stitched.value().width > 0 && stitched.value().height > 0) {
                    const auto& img = stitched.value();
                    if (device_->upload_ui_texture(rhi::UiTextureSlot::Background,
                                                   rhi::WorldTextureData{img.width, img.height, img.rgba8}).ok()) {
                        bg_loaded = true;
                    }
                }
            }
        }
    }
    hud_.set_has_background_texture(bg_loaded);

    // 4. Original GoldSrc HUD Sprite Atlas (sprites/hud.txt + sprites/weapon_*.txt + 640hud*.spr + crosshairs.spr + radar640.spr)
    hud_.set_hud_sprite_entries({});
    if (device_) {
        if (auto hud_bytes = read_ui_asset_bytes("sprites/hud.txt"); !hud_bytes.empty()) {
            const std::string_view htxt(reinterpret_cast<const char*>(hud_bytes.data()), hud_bytes.size());
            std::vector<formats::HudSpriteRect> defs = formats::parse_hud_sprite_defs(htxt);

            static constexpr const char* kGoldSrcWeaponScripts[] = {
                // Half-Life 1
                "weapon_crowbar", "weapon_9mmhandgun", "weapon_357", "weapon_9mmar",
                "weapon_shotgun", "weapon_crossbow", "weapon_rpg", "weapon_gauss",
                "weapon_egon", "weapon_hornetgun", "weapon_handgrenade",
                "weapon_satchel", "weapon_tripmine", "weapon_snark",
                // Counter-Strike 1.6
                "weapon_knife", "weapon_glock18", "weapon_usp", "weapon_p228",
                "weapon_deagle", "weapon_elite", "weapon_fiveseven",
                "weapon_m3", "weapon_xm1014",
                "weapon_mac10", "weapon_tmp", "weapon_mp5navy", "weapon_ump45", "weapon_p90",
                "weapon_galil", "weapon_famas", "weapon_ak47", "weapon_m4a1", "weapon_sg552", "weapon_aug",
                "weapon_scout", "weapon_awp", "weapon_g3sg1", "weapon_sg550",
                "weapon_m249",
                "weapon_hegrenade", "weapon_flashbang", "weapon_smokegrenade", "weapon_c4",
                "weapon_shieldgun", "weapon_shield"
            };
            std::vector<std::string> script_names;
            script_names.reserve(48u);
            auto add_script = [&](std::string_view nm) {
                if (nm.empty()) return;
                const std::string low = formats::to_lower_ascii(nm);
                if (std::find(script_names.begin(), script_names.end(), low) == script_names.end()) {
                    script_names.push_back(low);
                }
            };
            for (const char* wname : kGoldSrcWeaponScripts) add_script(wname);
            for (const auto& d : mod_arsenal_.catalog()) add_script(d.classname);

            for (const std::string& wname : script_names) {
                const std::string wpath = "sprites/" + wname + ".txt";
                if (auto wbytes = read_ui_asset_bytes(wpath); !wbytes.empty()) {
                    const std::string_view wtxt(reinterpret_cast<const char*>(wbytes.data()), wbytes.size());
                    auto wdefs = ui::parse_weapon_hud_sprite_defs(wname, wtxt);
                    for (auto& wd : wdefs) {
                        defs.push_back(std::move(wd));
                    }
                }
            }
            if (!read_ui_asset_bytes("sprites/sniper_scope.spr").empty()) {
                defs.push_back(formats::HudSpriteRect{"sniper_scope", 640, "sniper_scope", 0, 0, 256, 256});
            }

            if (!defs.empty()) {
                auto atlas = formats::build_hud_sprite_atlas(defs, [&](std::string_view p) {
                    return read_ui_asset_bytes(p);
                });
                if (atlas.ok() && atlas.value().width > 0 && atlas.value().height > 0) {
                    auto& a = atlas.value();
                    if (device_->upload_ui_texture(rhi::UiTextureSlot::HudSprites,
                                                   rhi::WorldTextureData{a.width, a.height, a.rgba8}).ok()) {
                        hud_.set_hud_sprite_entries(std::move(a.entries));
                    }
                }
            }
        }
    }

    // 5. Authentic UI Sounds (sound/UI/buttonrollover.wav & buttonclick.wav)
    for (const char* sfx : {"sound/ui/buttonrollover.wav", "sound/ui/buttonclick.wav", "sound/ui/buttonclickrelease.wav"}) {
        if (auto wav = read_ui_asset_bytes(sfx); !wav.empty()) {
            const std::string clip_name = std::string(sfx).substr(6); // strip "sound/"
            (void)audio_.load_wav_bytes(clip_name, wav);
        }
    }
    uploaded_preview_path_.clear();
    hud_.set_has_preview_texture(false);
}

void Engine::clear_buy_preview_texture() noexcept {
    uploaded_preview_path_.clear();
    hud_.set_has_preview_texture(false);
}

void Engine::update_buy_preview_texture(std::string_view weapon_classname) {
    if (!device_) return;
    std::string short_name(weapon_classname);
    if (short_name.rfind("weapon_", 0) == 0) short_name = short_name.substr(7);
    const std::string path = "gfx/vgui/" + short_name + ".tga";
    if (path == uploaded_preview_path_) return;
    uploaded_preview_path_ = path;
    if (auto bytes = read_ui_asset_bytes(path); !bytes.empty()) {
        if (auto tga = formats::decode_tga(bytes); tga.ok() && tga.value().width > 0 && tga.value().height > 0) {
            const auto& img = tga.value();
            if (device_->upload_ui_texture(rhi::UiTextureSlot::Preview,
                                           rhi::WorldTextureData{img.width, img.height, img.rgba8}).ok()) {
                hud_.set_has_preview_texture(true);
                return;
            }
        }
    }
    hud_.set_has_preview_texture(false);
}

void Engine::toggle_buy_menu() noexcept {
    if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) {
        buy_menu_open_ = false;
        return;
    }
    team_menu_open_ = false;
    class_menu_open_ = false;
    radio_menu_page_ = 0;
    cancel_fastswitch_preview();
    if (!buy_menu_open_) {
        std::string reason;
        if (!can_buy_now(reason)) {
            console_.print(reason);
            return;
        }
    }
    buy_menu_open_ = !buy_menu_open_;
    buy_menu_category_ = 0;
    buy_menu_selected_ = 0;
    buy_menu_quick_hover_ = -1;
}

void Engine::buy_menu_move(int delta) noexcept {
    if (!buy_menu_open_) return;
    int n = 9;
    if (buy_menu_category_ >= 1 && buy_menu_category_ <= 5) {
        const auto all = mod_arsenal_.buy_catalog(cs_player_team_);
        int count = 0;
        for (const auto* d : all) {
            if (cs_weapon_buy_category(*d) == buy_menu_category_) ++count;
        }
        n = std::max(1, count + 1); // +1 for 0. Back
    } else if (buy_menu_category_ == 8) {
        n = (cs_player_team_ == 2) ? 9 : 7; // CT: 8 items + Back; T: 6 items + Back
    }
    buy_menu_selected_ = (buy_menu_selected_ + delta + n) % n;
}

bool Engine::can_buy_now(std::string& out_reason) const {
    if (mod_manifest_.kind != formats::ModKind::CounterStrike) return true;
    if (player_dead_) {
        out_reason = "You cannot buy while dead.";
        return false;
    }
    if (!console_.get_bool("mp_buyanywhere", false) && !cs_match_.buy_zones().empty()) {
        if (!cs_match_.is_in_buyzone(player_.origin_goldsrc(), cs_player_team_)) {
            out_reason = "You are not in a buy zone!";
            return false;
        }
    }
    const f32 buytime_s = std::max(0.0f, console_.get_float("mp_buytime", 1.5f) * 60.0f);
    if (buytime_s > 0.0f && cs_round_elapsed_s_ > buytime_s) {
        out_reason = std::to_string(static_cast<int>(std::round(buytime_s))) + " seconds have passed. You can't buy anything now!";
        return false;
    }
    return true;
}

bool Engine::buy_menu_select_number(int num) {
    if (!buy_menu_open_) return false;
    if (num != 0) {
        std::string reason;
        if (!can_buy_now(reason)) {
            buy_menu_open_ = false;
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            console_.print(reason);
            return false;
        }
    }
    if (num == 0) {
        if (buy_menu_category_ != 0) {
            buy_menu_category_ = 0;
            buy_menu_selected_ = 0;
            play_ui_sound(true);
        } else {
            buy_menu_open_ = false;
        }
        return true;
    }

    if (buy_menu_category_ == 0) {
        if (num >= 1 && num <= 5) {
            buy_menu_category_ = num;
            buy_menu_selected_ = 0;
            play_ui_sound(true);
            return true;
        }
        if (num == 6 || num == 7) {
            // Primary (6 -> slot 1) or Secondary (7 -> slot 2) Ammo refill ($60)
            const int cost = 60;
            const u8 slot = (num == 6) ? 1u : 2u;
            if (mod_arsenal_.money() >= cost && mod_arsenal_.refill_slot_ammo(slot)) {
                mod_arsenal_.set_money(mod_arsenal_.money() - cost);
                for (u32 idx : mod_arsenal_.owned_weapons()) {
                    const auto& d = mod_arsenal_.catalog()[idx];
                    if (d.hud_slot == slot) {
                        push_pickup_notice(d.classname + "_ammo");
                        break;
                    }
                }
                play_sound_auto({"items/9mmclip1.wav", {}, false, 0.70f, 1.0f});
                return true;
            }
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            return false;
        }
        if (num == 8) {
            buy_menu_category_ = 8;
            buy_menu_selected_ = 0;
            play_ui_sound(true);
            return true;
        }
        return false;
    }

    if (buy_menu_category_ == 8) {
        // Equipment: 1=Kevlar ($650), 2=Kevlar+Helmet ($1000 / $350 upgrade), 3=Flashbang ($200), 4=HE ($300), 5=Smoke ($300), 6=Defuse Kit ($200)
        if (num == 1 && hud_suit_ < 100 && mod_arsenal_.money() >= 650) {
            mod_arsenal_.set_money(mod_arsenal_.money() - 650);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            last_bought_vest_ = true;
            buy_menu_open_ = false;
            play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
            return true;
        }
        if (num == 2 && (!cs_has_helmet_ || hud_suit_ < 100)) {
            const int cost = (hud_suit_ >= 100 && !cs_has_helmet_) ? 350 : 1000;
            if (mod_arsenal_.money() >= cost) {
                mod_arsenal_.set_money(mod_arsenal_.money() - cost);
                hud_suit_ = 100;
                suit_f_ = 100.0f;
                cs_has_helmet_ = true;
                last_bought_helmet_ = true;
                buy_menu_open_ = false;
                play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
                return true;
            }
        }
        if (num == 3) return mod_arsenal_.buy_weapon("weapon_flashbang", cs_player_team_) && ((buy_menu_open_ = false), upload_active_viewmodel(), true);
        if (num == 4) return mod_arsenal_.buy_weapon("weapon_hegrenade", cs_player_team_) && ((buy_menu_open_ = false), upload_active_viewmodel(), true);
        if (num == 5) return mod_arsenal_.buy_weapon("weapon_smokegrenade", cs_player_team_) && ((buy_menu_open_ = false), upload_active_viewmodel(), true);
        if (num == 6 && cs_player_team_ == 2 && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
            mod_arsenal_.set_money(mod_arsenal_.money() - 200);
            cs_has_defuse_kit_ = true;
            last_bought_defuser_ = true;
            buy_menu_open_ = false;
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            return true;
        }
        if (num == 7 && cs_player_team_ == 2 && mod_arsenal_.buy_weapon("weapon_shield", cs_player_team_)) {
            last_bought_primary_ = "weapon_shield";
            buy_menu_open_ = false;
            buy_menu_category_ = 0;
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            return true;
        }
        const int nvg_slot = (cs_player_team_ == 2) ? 8 : 6;
        if (num == nvg_slot && !cs_has_nightvision_ && mod_arsenal_.money() >= 1250) {
            mod_arsenal_.set_money(mod_arsenal_.money() - 1250);
            cs_has_nightvision_ = true;
            last_bought_nvgs_ = true;
            buy_menu_open_ = false;
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            return true;
        }
        play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
        return false;
    }

    // Categories 1..5: pick Nth weapon in that category
    const auto all = mod_arsenal_.buy_catalog(cs_player_team_);
    int idx = 0;
    for (const auto* d : all) {
        if (cs_weapon_buy_category(*d) != buy_menu_category_) continue;
        ++idx;
        if (idx == num) {
            const bool ok = mod_arsenal_.buy_weapon(d->classname, cs_player_team_);
            if (ok) {
                if (d->hud_slot == 1u) last_bought_primary_ = d->classname;
                else if (d->hud_slot == 2u) last_bought_secondary_ = d->classname;
                push_pickup_notice(d->classname + "_weapon");
                buy_menu_open_ = false;
                buy_menu_category_ = 0;
                upload_active_viewmodel();
                play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return ok;
        }
    }
    return false;
}

bool Engine::buy_menu_confirm() {
    if (!buy_menu_open_) return false;
    if (buy_menu_category_ == 0) {
        if (buy_menu_selected_ == 8) return buy_menu_select_number(0);
        return buy_menu_select_number(buy_menu_selected_ + 1);
    }
    if (buy_menu_category_ == 8) {
        const int eq_count = (cs_player_team_ == 2) ? 8 : 6;
        if (buy_menu_selected_ >= eq_count) return buy_menu_select_number(0);
        return buy_menu_select_number(buy_menu_selected_ + 1);
    }
    const auto all = mod_arsenal_.buy_catalog(cs_player_team_);
    int count = 0;
    for (const auto* d : all) {
        if (cs_weapon_buy_category(*d) == buy_menu_category_) ++count;
    }
    if (buy_menu_selected_ >= count) return buy_menu_select_number(0);
    return buy_menu_select_number(buy_menu_selected_ + 1);
}

void Engine::toggle_team_menu() noexcept {
    if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
        team_menu_open_ = false;
        return;
    }
    buy_menu_open_ = false;
    class_menu_open_ = false;
    radio_menu_page_ = 0;
    cancel_fastswitch_preview();
    team_menu_open_ = !team_menu_open_;
    team_menu_selected_ = (cs_player_team_ == 1) ? 0 : 1;
}

void Engine::team_menu_move(int delta) noexcept {
    if (!team_menu_open_) return;
    team_menu_selected_ = (team_menu_selected_ + delta + 4) % 4;
}

void Engine::team_menu_select(int option) {
    const u8 prev_team = cs_player_team_;
    u8 next_team = prev_team;
    bool to_spec = false;
    if (option == 1) {
        next_team = 1;
    } else if (option == 2) {
        next_team = 2;
    } else if (option == 5) {
        next_team = (prev_team == 1) ? 2 : 1;
    } else if (option == 6) {
        to_spec = true;
    } else {
        return;
    }
    team_menu_open_ = false;
    const bool was_spec = cs_spectating_;
    const bool team_changed = (to_spec != was_spec) || (!to_spec && next_team != prev_team);
    cs_spectating_ = to_spec;
    if (!to_spec) {
        cs_player_team_ = next_team;
        console_.set_cvar("cl_model", ui::cs_class_model_name(cs_player_team_, cs_player_class_));
        remote_player_mdl_dirty_ = true;
    }
    if (net_client_.is_connected()) {
        const net::TeamId tid = to_spec
            ? net::TeamId::Spectator
            : ((next_team == 2u) ? net::TeamId::Blue : net::TeamId::Red);
        net_client_.send_team_select(tid);
        if (!to_spec) {
            mod_arsenal_.reset_loadout(cs_player_team_);
            upload_active_viewmodel();
        }
        console_.print(to_spec ? "Joined Spectator." : (next_team == 2u ? "Joined Counter-Terrorists." : "Joined Terrorists."));
        if (!to_spec) open_class_menu();
        play_ui_sound(true);
        return;
    }
    if (team_changed && has_world_ && !player_dead_) {
        // Authentic CS 1.6: switching teams while alive slays the player & drops carried weapon/C4
        if (cs_match_.player_has_c4()) {
            const Vec3 p_g = player_.origin_goldsrc();
            cs_match_.drop_weapon("weapon_c4", "C4 Explosive", "models/w_c4.mdl", p_g, 0, 1, true, 0.75f, &collision_);
            cs_match_.set_player_has_c4(false);
            (void)mod_arsenal_.remove_weapon("weapon_c4");
        }
        cs_has_helmet_ = false;
        cs_has_defuse_kit_ = false;
        cs_has_nightvision_ = false;
        cs_nightvision_on_ = false;
        const bool prev_god = god_mode_;
        god_mode_ = false;
        apply_damage(10000.0f, true);
        god_mode_ = prev_god;
        console_.print(to_spec ? "Joined Spectator — you have been slain." : "Switched teams — you will respawn next round.");
        if (!to_spec) open_class_menu();
        play_ui_sound(true);
        return;
    }
    if (to_spec) {
        class_menu_open_ = false;
        play_ui_sound(true);
        return;
    }
    cs_has_helmet_ = false;
    cs_has_defuse_kit_ = false;
    cs_has_nightvision_ = false;
    cs_nightvision_on_ = false;
    mod_arsenal_.reset_loadout(cs_player_team_);
    upload_active_viewmodel();
    open_class_menu();
    play_ui_sound(true);
}



ui::HudStatusState build_cs_overlay_hit_state(
    bool buy_open, int buy_cat, int buy_sel, u8 team, const world::ModArsenal& arsenal
) {
    ui::HudStatusState st{};
    st.buy_menu_open = buy_open;
    st.buy_menu_category = buy_cat;
    st.buy_menu_selected = buy_sel;
    if (buy_open) {
        if (buy_cat == 0) {
            st.buy_menu_items = {"1", "2", "3", "4", "5", "6", "7", "8", "0. CANCEL"};
        } else if (buy_cat == 8) {
            const int n = (team == 2u) ? 8 : 6;
            for (int i = 0; i < n; ++i) st.buy_menu_items.push_back(std::to_string(i + 1));
            st.buy_menu_items.push_back("0. BACK");
        } else {
            const auto all = arsenal.buy_catalog(team);
            int cnt = 0;
            for (const auto* d : all) {
                if (engine_detail::cs_weapon_buy_category(*d) == buy_cat) {
                    ++cnt;
                    st.buy_menu_items.push_back(std::to_string(cnt));
                }
            }
            st.buy_menu_items.push_back("0. BACK");
        }
    }
    return st;
}

bool Engine::handle_cs_overlay_mouse_move(f32 mx, f32 my) noexcept {
    if (buy_menu_open_) {
        const auto st = build_cs_overlay_hit_state(true, buy_menu_category_, buy_menu_selected_, cs_player_team_, mod_arsenal_);
        const int hit = hud_.hit_test_cs_buy_menu(st, mx, my);
        if (hit >= 100 && hit <= 103) {
            buy_menu_quick_hover_ = hit - 100;
        } else {
            buy_menu_quick_hover_ = -1;
            if (hit >= 0) {
                buy_menu_selected_ = hit;
            }
        }
        return true;
    }
    if (team_menu_open_) {
        ui::HudStatusState st{};
        st.team_menu_open = true;
        const int hit = hud_.hit_test_cs_team_menu(st, mx, my);
        if (hit >= 0) {
            team_menu_selected_ = hit;
        }
        return true;
    }
    if (class_menu_open_) {
        const int hit = ui::hit_test_cs_class_menu(hud_.screen_width(), hud_.screen_height(), mx, my);
        if (hit >= 0) {
            class_menu_selected_ = hit;
        }
        return true;
    }
    if (radio_menu_page_ > 0) {
        const int hit = ui::hit_test_cs_radio_menu(hud_.screen_width(), hud_.screen_height(), radio_menu_page_, mx, my);
        if (hit >= 1) {
            radio_menu_selected_ = hit - 1;
        }
        return true;
    }
    return false;
}

bool Engine::handle_cs_overlay_click(f32 mx, f32 my) {
    if (buy_menu_open_) {
        const auto st = build_cs_overlay_hit_state(true, buy_menu_category_, buy_menu_selected_, cs_player_team_, mod_arsenal_);
        const int hit = hud_.hit_test_cs_buy_menu(st, mx, my);
        if (hit == 100) {
            console_.execute_line("autobuy");
            buy_menu_open_ = false;
            return true;
        }
        if (hit == 101) {
            console_.execute_line("rebuy");
            buy_menu_open_ = false;
            return true;
        }
        if (hit == 102) {
            console_.execute_line("buyammo1");
            return true;
        }
        if (hit == 103) {
            console_.execute_line("buyammo2");
            return true;
        }
        if (hit >= 0) {
            buy_menu_selected_ = hit;
            (void)buy_menu_confirm();
            return true;
        }
        return true;
    }
    if (team_menu_open_) {
        ui::HudStatusState st{};
        st.team_menu_open = true;
        const int hit = hud_.hit_test_cs_team_menu(st, mx, my);
        if (hit >= 0 && hit < 4) {
            static constexpr int kTeamOpts[4] = {1, 2, 5, 6};
            team_menu_selected_ = hit;
            team_menu_select(kTeamOpts[hit]);
        }
        return true;
    }
    if (class_menu_open_) {
        const int hit = ui::hit_test_cs_class_menu(hud_.screen_width(), hud_.screen_height(), mx, my);
        if (hit >= 0 && hit < 5) {
            class_menu_selected_ = hit;
            class_menu_select(hit + 1);
        }
        return true;
    }
    if (radio_menu_page_ > 0) {
        const int hit = ui::hit_test_cs_radio_menu(hud_.screen_width(), hud_.screen_height(), radio_menu_page_, mx, my);
        if (hit >= 0) {
            (void)radio_menu_select(hit);
        }
        return true;
    }
    return false;
}

} // namespace gsr::runtime

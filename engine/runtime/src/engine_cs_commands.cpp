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
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;


void Engine::register_cs_gameplay_commands() {
    console_.register_command("buy", [this](const std::vector<std::string>& args) {
        if (!mod_arsenal_.is_active()) {
            console_.print("Buy menu is active when a Counter-Strike or mod folder is loaded.");
            return;
        }
        if (args.size() < 2) {
            toggle_buy_menu();
            return;
        }
        std::string reason;
        if (!can_buy_now(reason)) {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            console_.print(reason);
            return;
        }
        std::string item = formats::to_lower_ascii(args[1]);
        const bool is_remote_mp = net_client_.is_connected() && !net_server_.is_running();
        if (is_remote_mp) {
            if (item == "vest") {
                net_client_.send_buy_request(net::BuyActionKind::Kevlar);
                return;
            }
            if (item == "vesthelm") {
                net_client_.send_buy_request(net::BuyActionKind::AssaultSuit);
                return;
            }
            if (item == "defuser") {
                net_client_.send_buy_request(net::BuyActionKind::DefuseKit);
                return;
            }
            if (item == "primammo") {
                net_client_.send_buy_request(net::BuyActionKind::PrimaryAmmo);
                return;
            }
            if (item == "secammo") {
                net_client_.send_buy_request(net::BuyActionKind::SecondaryAmmo);
                return;
            }
            std::string cls = item;
            if (cls == "mp5") cls = "weapon_mp5navy";
            else if (cls == "hegren") cls = "weapon_hegrenade";
            else if (cls == "flash") cls = "weapon_flashbang";
            else if (cls == "sgren") cls = "weapon_smokegrenade";
            else if (cls.rfind("weapon_", 0) != 0) cls = "weapon_" + cls;
            net_client_.send_buy_request(net::BuyActionKind::WeaponByClassname, cls);
            return;
        }
        if (item == "vest") {
            if (hud_suit_ < 100 && mod_arsenal_.money() >= 650) {
                mod_arsenal_.add_money(-650);
                hud_suit_ = 100; suit_f_ = 100.0f;
                last_bought_vest_ = true;
                play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
                console_.print("Purchased Kevlar Vest (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return;
        }
        if (item == "vesthelm") {
            const int cost = (hud_suit_ >= 100 && !cs_has_helmet_) ? 350 : 1000;
            if ((!cs_has_helmet_ || hud_suit_ < 100) && mod_arsenal_.money() >= cost) {
                mod_arsenal_.add_money(-cost);
                hud_suit_ = 100; suit_f_ = 100.0f; cs_has_helmet_ = true;
                last_bought_helmet_ = true;
                play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
                console_.print("Purchased Kevlar + Helmet (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return;
        }
        if (item == "defuser") {
            if (cs_player_team_ == 2u && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
                mod_arsenal_.add_money(-200);
                cs_has_defuse_kit_ = true;
                last_bought_defuser_ = true;
                play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
                console_.print("Purchased Defuse Kit (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return;
        }
        if (item == "nvgs" || item == "nightvision") {
            if (!cs_has_nightvision_ && mod_arsenal_.money() >= 1250) {
                mod_arsenal_.add_money(-1250);
                cs_has_nightvision_ = true;
                last_bought_nvgs_ = true;
                play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
                console_.print("Purchased NightVision Goggles (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return;
        }
        if (item == "mp5") item = "weapon_mp5navy";
        else if (item == "hegren") item = "weapon_hegrenade";
        else if (item == "flash") item = "weapon_flashbang";
        else if (item == "sgren") item = "weapon_smokegrenade";
        else if (item.rfind("weapon_", 0) != 0) item = "weapon_" + item;
        if (mod_arsenal_.buy_weapon(item, cs_player_team_)) {
            if (const auto* d = mod_arsenal_.active_def()) {
                if (d->hud_slot == 1u) last_bought_primary_ = d->classname;
                else if (d->hud_slot == 2u) last_bought_secondary_ = d->classname;
            }
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            console_.print("Purchased " + item + " (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
        } else {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            console_.print("Cannot buy " + item + " (insufficient cash, wrong team, or unknown weapon).");
        }
    }, "Open CS Buy Menu or buy a weapon (buy [ak47|m4a1|awp|deagle|...])");

    console_.register_command("give_mod", [this](const std::vector<std::string>& args) {
        if (!mod_arsenal_.is_active() || args.size() < 2) {
            console_.print("Usage: give_mod <weapon_classname>");
            return;
        }
        std::string item = formats::to_lower_ascii(args[1]);
        if (item.rfind("weapon_", 0) != 0) item = "weapon_" + item;
        if (mod_arsenal_.give_weapon(item, true)) {
            upload_active_viewmodel();
            console_.print("Equipped " + item);
        } else {
            console_.print("Unknown mod weapon: " + item);
        }
    }, "Give and equip a discovered mod weapon");

    console_.register_command("cs_team", [this](const std::vector<std::string>& args) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("cs_team is only available in Counter-Strike.");
            return;
        }
        if (args.size() < 2) {
            console_.print(std::string("Current CS team: ") + (cs_player_team_ == 1 ? "Terrorist" : "Counter-Terrorist"));
            return;
        }
        const std::string t = formats::to_lower_ascii(args[1]);
        const int opt = (t == "t" || t == "terrorist" || t == "1") ? 1 : 2;
        team_menu_select(opt);
    }, "Switch Counter-Strike team (cs_team <ct|t>)");

    console_.register_command("changelevel", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: changelevel <mapname>");
            return;
        }
        console_.execute_line("map " + args[1]);
    }, "Change the active map");

    console_.register_command("buyammo1", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active()) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        constexpr int kAmmoCost = 60;
        if (mod_arsenal_.money() >= kAmmoCost && mod_arsenal_.refill_slot_ammo(1u)) {
            mod_arsenal_.add_money(-kAmmoCost);
            play_sound_auto({"items/9mmclip1.wav", {}, false, 0.70f, 1.0f});
        } else {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
        }
    }, "Buy primary weapon ammunition ($60)");

    console_.register_command("buyammo2", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active()) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        constexpr int kAmmoCost = 60;
        if (mod_arsenal_.money() >= kAmmoCost && mod_arsenal_.refill_slot_ammo(2u)) {
            mod_arsenal_.add_money(-kAmmoCost);
            play_sound_auto({"items/9mmclip1.wav", {}, false, 0.70f, 1.0f});
        } else {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
        }
    }, "Buy secondary weapon ammunition ($60)");

    console_.register_command("nightvision", [this](const std::vector<std::string>&) {
        toggle_nightvision();
    }, "Toggle CS 1.6 NightVision Goggles");

    console_.register_command("buyequip", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        team_menu_open_ = false;
        buy_menu_open_ = true;
        buy_menu_category_ = 8;
        buy_menu_selected_ = 0;
        play_ui_sound(true);
    }, "Open CS Equipment Buy Menu");

    console_.register_command("rebuy", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        bool bought_any = false;
        if (last_bought_helmet_ && mod_arsenal_.money() >= 1000 && (!cs_has_helmet_ || hud_suit_ < 100)) {
            mod_arsenal_.add_money(-1000);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            cs_has_helmet_ = true;
            bought_any = true;
        } else if (last_bought_vest_ && mod_arsenal_.money() >= 650 && hud_suit_ < 100) {
            mod_arsenal_.add_money(-650);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            bought_any = true;
        }
        if (!last_bought_primary_.empty() && mod_arsenal_.buy_weapon(last_bought_primary_, cs_player_team_)) {
            bought_any = true;
        }
        if (!last_bought_secondary_.empty() && mod_arsenal_.buy_weapon(last_bought_secondary_, cs_player_team_)) {
            bought_any = true;
        }
        if (last_bought_defuser_ && cs_player_team_ == 2u && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
            mod_arsenal_.add_money(-200);
            cs_has_defuse_kit_ = true;
            bought_any = true;
        }
        if (last_bought_nvgs_ && !cs_has_nightvision_ && mod_arsenal_.money() >= 1250) {
            mod_arsenal_.add_money(-1250);
            cs_has_nightvision_ = true;
            bought_any = true;
        }
        if (bought_any) {
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
        }
    }, "Rebuy previous round CS equipment and weapons");

    console_.register_command("autobuy", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        bool bought_any = false;
        if (mod_arsenal_.money() >= 1000 && (!cs_has_helmet_ || hud_suit_ < 100)) {
            mod_arsenal_.add_money(-1000);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            cs_has_helmet_ = true;
            last_bought_helmet_ = true;
            bought_any = true;
        } else if (mod_arsenal_.money() >= 650 && hud_suit_ < 100) {
            mod_arsenal_.add_money(-650);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            last_bought_vest_ = true;
            bought_any = true;
        }
        const std::array<const char*, 3> pri_order = (cs_player_team_ == 2u)
            ? std::array<const char*, 3>{"weapon_m4a1", "weapon_famas", "weapon_mp5navy"}
            : std::array<const char*, 3>{"weapon_ak47", "weapon_galil", "weapon_mp5navy"};
        for (const char* w : pri_order) {
            if (mod_arsenal_.buy_weapon(w, cs_player_team_)) {
                last_bought_primary_ = w;
                bought_any = true;
                break;
            }
        }
        if (cs_player_team_ == 2u && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
            mod_arsenal_.add_money(-200);
            cs_has_defuse_kit_ = true;
            last_bought_defuser_ = true;
            bought_any = true;
        }
        if (bought_any) {
            mod_arsenal_.refill_all_ammo();
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
        }
    }, "Automatically buy optimal CS armor and primary weapon");

    console_.register_command("chooseteam", [this](const std::vector<std::string>&) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("chooseteam is only available in Counter-Strike.");
            return;
        }
        toggle_team_menu();
    }, "Open the Counter-Strike team selection menu");

    console_.register_command("jointeam", [this](const std::vector<std::string>& args) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("jointeam is only available in Counter-Strike.");
            return;
        }
        if (args.size() < 2) {
            toggle_team_menu();
            return;
        }
        int opt = 0;
        const std::string t = formats::to_lower_ascii(args[1]);
        if (t == "1" || t == "t" || t == "terrorist") opt = 1;
        else if (t == "2" || t == "ct" || t == "counter-terrorist") opt = 2;
        else if (t == "5" || t == "auto") opt = 5;
        else if (t == "6" || t == "spec" || t == "spectator") opt = 6;
        if (opt != 0) {
            team_menu_select(opt);
        }
    }, "Join a Counter-Strike team (1=T, 2=CT, 5=Auto, 6=Spectator)");

    console_.register_command("drop", [this](const std::vector<std::string>&) {
        if (net_client_.is_connected() && !net_server_.is_running()) { net_client_.send_buy_request(net::BuyActionKind::DropActive); return; }
        (void)drop_active_weapon();
    }, "Drop the currently equipped weapon");

    console_.register_command("lastinv", [this](const std::vector<std::string>&) {
        (void)switch_last_weapon();
    }, "Switch to the last equipped weapon");

}

} // namespace gsr::runtime

#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

std::string_view trim_cfg_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::vector<std::string> tokenize_cfg_line(std::string_view line) {
    std::vector<std::string> tokens;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i >= line.size()) break;
        if (line[i] == '/' && (i + 1u) < line.size() && line[i + 1u] == '/') break;
        if (line[i] == '"') {
            ++i;
            const std::size_t start = i;
            while (i < line.size() && line[i] != '"') ++i;
            tokens.emplace_back(line.substr(start, i - start));
            if (i < line.size() && line[i] == '"') ++i;
        } else {
            const std::size_t start = i;
            while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) {
                if (line[i] == '/' && (i + 1u) < line.size() && line[i + 1u] == '/') break;
                ++i;
            }
            if (i > start) {
                tokens.emplace_back(line.substr(start, i - start));
            }
        }
    }
    return tokens;
}

bool is_safe_legacy_bind_key(std::string_view key_low) noexcept {
    if (key_low.empty() || key_low == "escape" || key_low == "~" || key_low == "`") {
        return false;
    }
    return true;
}

bool is_safe_legacy_bind_cmd(std::string_view cmd) noexcept {
    const std::string low = formats::to_lower_ascii(trim_cfg_sv(cmd));
    if (low.empty() || low.size() > 96u) return false;
    for (char c : low) {
        if (c == '\n' || c == '\r') return false;
    }
    if (low == "cancelselect" || low == "toggleconsole" || low == "quit" || low == "exit" ||
        low.starts_with("connect ") || low.starts_with("rcon ") || low.starts_with("exec ") ||
        low.starts_with("unbind")) {
        return false;
    }
    static constexpr std::array<std::string_view, 41> kAllowedPrefixes = {
        "+forward", "+back", "+moveleft", "+moveright", "+moveup", "+movedown",
        "+jump", "+duck", "+speed", "+use", "+attack", "+attack2", "+reload",
        "+left", "+right", "+lookup", "+lookdown", "+showscores", "+voicerecord",
        "slot1", "slot2", "slot3", "slot4", "slot5", "slot6", "slot7", "slot8", "slot9", "slot10",
        "invnext", "invprev", "lastinv", "drop", "buy", "buyequip", "buyammo1", "buyammo2",
        "autobuy", "rebuy", "chooseteam", "nightvision"
    };
    for (std::string_view p : kAllowedPrefixes) {
        if (low == p) return true;
    }
    if (low == "impulse 100" || low == "impulse 201" ||
        low == "messagemode" || low == "messagemode2" ||
        low == "radio1" || low == "radio2" || low == "radio3" ||
        low.starts_with("weapon_")) {
        return true;
    }
    return false;
}

} // namespace

void Engine::set_voice_push_to_talk(bool active) noexcept {
    if (voice_ptt_active_ == active) {
        return;
    }
    voice_ptt_active_ = active;
    if (voice_ptt_active_) {
        if (initialized_ && console_.get_bool("voice_enable", true)) {
            (void)desktop_mic_.start();
        }
    } else {
        desktop_mic_.stop();
    }
}

void Engine::step_voice_rcon_and_chat(f32 dt) {
    // 1. Drain native Desktop 16 kHz microphone PCM while +voicerecord is held
    if (voice_ptt_active_) {
        if (!console_.get_bool("voice_enable", true)) {
            desktop_mic_.stop();
        } else {
            if (desktop_mic_.is_capturing()) {
                scratch_mic_pcm_.clear();
                desktop_mic_.drain_pcm_16k(scratch_mic_pcm_);
                if (!scratch_mic_pcm_.empty()) {
                    push_local_voice_pcm(scratch_mic_pcm_);
                }
            }
        }
    } else if (desktop_mic_.is_capturing()) {
        desktop_mic_.stop();
    }

    // 2. Drain queued RCON bot/engine commands on listen host
    if (net_server_.is_running()) {
        net_server_.set_decal_frequency(console_.get_float("decalfrequency", 30.0f));
        for (const auto& rcmd : net_server_.take_pending_rcon_engine_commands()) {
            console_.execute_line(rcmd);
        }
    }

    // 3. Age and expire HUD chat lines after hud_saytext_time seconds (default 6.0s)
    if (chat_lines_.empty()) {
        chat_line_ages_.clear();
        return;
    }
    if (chat_line_ages_.size() < chat_lines_.size()) {
        chat_line_ages_.resize(chat_lines_.size(), 0.0f);
    } else if (chat_line_ages_.size() > chat_lines_.size()) {
        const std::size_t excess = chat_line_ages_.size() - chat_lines_.size();
        chat_line_ages_.erase(chat_line_ages_.begin(),
                              chat_line_ages_.begin() + static_cast<std::ptrdiff_t>(excess));
    }

    const f32 max_age = std::clamp(console_.get_float("hud_saytext_time", 6.0f), 1.0f, 60.0f);
    if (dt > 0.0f && std::isfinite(dt)) {
        for (std::size_t i = 0; i < chat_lines_.size();) {
            chat_line_ages_[i] += dt;
            if (chat_line_ages_[i] >= max_age) {
                chat_lines_.erase(chat_lines_.begin() + static_cast<std::ptrdiff_t>(i));
                chat_line_ages_.erase(chat_line_ages_.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }
}

std::vector<Engine::SpectatorTargetView> Engine::collect_spectator_targets() const {
    std::vector<SpectatorTargetView> targets;

    if (net_client_.is_connected()) {
        const auto remotes = net_client_.sample_remote_players(net_clock_s_);
        for (const auto& rp : remotes) {
            // Skip replicated bots when we are the local host (we'll read authoritative cs_match_.bots() below)
            if (net_server_.is_running() && rp.slot >= net::kBotSlotBase) {
                continue;
            }
            if (!rp.alive || rp.spectating) {
                continue;
            }
            SpectatorTargetView tv{};
            tv.name = rp.name.empty() ? ("Player " + std::to_string(rp.slot)) : rp.name;
            const f32 eye_z = rp.crouching ? 12.0f : 28.0f;
            tv.eye_g = {rp.origin_goldsrc.x, rp.origin_goldsrc.y, rp.origin_goldsrc.z + eye_z};
            if (rp.slot >= net::kBotSlotBase) {
                tv.yaw_yup_rad = (math::kPi * 0.5f) - rp.yaw;
                tv.pitch_rad = std::clamp(rp.pitch, -1.2f, 1.2f);
            } else {
                tv.yaw_yup_rad = rp.yaw;
                tv.pitch_rad = std::clamp(rp.pitch, -1.2f, 1.2f);
            }
            tv.hp = static_cast<int>(rp.health);
            tv.team = (rp.team == net::TeamId::Red) ? 1u : ((rp.team == net::TeamId::Blue) ? 2u : 0u);
            targets.push_back(std::move(tv));
        }
    }

    if (!net_client_.is_connected() || net_server_.is_running()) {
        for (const auto& b : cs_match_.bots()) {
            if (!b.alive) continue;
            SpectatorTargetView tv{};
            tv.name = b.name;
            const f32 eye_z = b.crouching ? 12.0f : 28.0f;
            tv.eye_g = {b.pos_g.x, b.pos_g.y, b.pos_g.z + eye_z};
            tv.yaw_yup_rad = (math::kPi * 0.5f) - b.yaw_rad;
            tv.pitch_rad = std::clamp(-b.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -1.2f, 1.2f);
            tv.hp = static_cast<int>(std::max(0.0f, b.health));
            tv.team = b.team;
            targets.push_back(std::move(tv));
        }
    }

    return targets;
}

void Engine::cycle_spectator_target(int delta) noexcept {
    const auto targets = collect_spectator_targets();
    if (targets.empty()) {
        spec_target_idx_ = 0;
        return;
    }
    if (device_) {
        device_->request_temporal_reset();
    }
    rt_has_prev_camera_ = false;
    const int n = static_cast<int>(targets.size());
    const int step = (delta >= 0) ? 1 : -1;
    int cur = spec_target_idx_;
    if (cur < 0 || cur >= n) cur = 0;
    spec_target_idx_ = (cur + step + n) % n;
}

bool Engine::update_spectator_camera(const physics::MoveCommand& cmd, bool is_cs_mode, f32 dt) {
    bool mp_spectating = false;
    if (net_client_.is_connected()) {
        if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
            mp_spectating = (ls->flags & net::kStateSpectating) != 0u;
        }
    }
    const auto targets = collect_spectator_targets();
    spec_cam_active_ = cs_spectating_ || mp_spectating ||
                       (player_dead_ && ((is_cs_mode && !targets.empty()) ||
                                         (net_client_.is_connected() && !targets.empty())));
    if (!spec_cam_active_) {
        return false;
    }

    if (cmd.jump && !spec_prev_jump_) {
        cycle_spectator_cam_mode();
    }
    if (cmd.fire && !spec_prev_fire_) {
        cycle_spectator_target(+1);
    }
    if (cmd.alt_fire && !spec_prev_alt_fire_) {
        cycle_spectator_target(-1);
    }
    spec_prev_jump_ = cmd.jump;
    spec_prev_fire_ = cmd.fire;
    spec_prev_alt_fire_ = cmd.alt_fire;

    const SpectatorTargetView* target = nullptr;
    if (!targets.empty()) {
        if (spec_target_idx_ < 0 || spec_target_idx_ >= static_cast<int>(targets.size())) {
            spec_target_idx_ = 0;
        }
        target = &targets[static_cast<std::size_t>(spec_target_idx_)];
    }

    if (spec_cam_mode_ == SpectatorCamMode::FreeLook || target == nullptr) {
        const f32 speed = cmd.crouch ? 240.0f : 560.0f;
        const f32 cp = std::cos(cmd.pitch);
        const Vec3 fwd{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
        const Vec3 right{std::cos(cmd.yaw), 0.0f, std::sin(cmd.yaw)};
        if (spec_cam_eye_yup_.x == 0.0f && spec_cam_eye_yup_.y == 0.0f && spec_cam_eye_yup_.z == 0.0f) {
            spec_cam_eye_yup_ = player_.eye_position_yup();
        }
        spec_cam_eye_yup_.x += (fwd.x * cmd.forward + right.x * cmd.right) * speed * dt;
        spec_cam_eye_yup_.y += (fwd.y * cmd.forward + right.y * cmd.right) * speed * dt;
        spec_cam_eye_yup_.z += (fwd.z * cmd.forward + right.z * cmd.right) * speed * dt;
        spec_cam_yaw_ = cmd.yaw;
        spec_cam_pitch_ = cmd.pitch;
        spec_target_name_.clear();
        spec_target_hp_ = 0;
        spec_target_team_ = 0;
    } else {
        spec_target_name_ = target->name;
        spec_target_hp_ = target->hp;
        spec_target_team_ = target->team;
        const Vec3 target_eye_yup = physics::BspCollisionWorld::goldsrc_to_yup(target->eye_g);
        if (spec_cam_mode_ == SpectatorCamMode::FirstPerson) {
            spec_cam_eye_yup_ = target_eye_yup;
            spec_cam_yaw_ = target->yaw_yup_rad;
            spec_cam_pitch_ = target->pitch_rad;
        } else {
            const f32 cp = std::cos(cmd.pitch);
            const Vec3 look_yup{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
            const f32 chase_dist = 92.0f;
            const Vec3 desired_yup{
                target_eye_yup.x - look_yup.x * chase_dist,
                target_eye_yup.y - look_yup.y * chase_dist + 12.0f,
                target_eye_yup.z - look_yup.z * chase_dist
            };
            const Vec3 desired_g = physics::BspCollisionWorld::yup_to_goldsrc(desired_yup);
            const auto tr = collision_.trace_hull(target->eye_g, desired_g, 0u);
            const Vec3 clamped_g = (tr.fraction < 1.0f && !tr.all_solid)
                ? Vec3{
                      target->eye_g.x + (desired_g.x - target->eye_g.x) * std::max(0.15f, tr.fraction - 0.08f),
                      target->eye_g.y + (desired_g.y - target->eye_g.y) * std::max(0.15f, tr.fraction - 0.08f),
                      target->eye_g.z + (desired_g.z - target->eye_g.z) * std::max(0.15f, tr.fraction - 0.08f)
                  }
                : desired_g;
            spec_cam_eye_yup_ = physics::BspCollisionWorld::goldsrc_to_yup(clamped_g);
            spec_cam_yaw_ = cmd.yaw;
            spec_cam_pitch_ = cmd.pitch;
        }
    }
    audio_.update_listener(spec_cam_eye_yup_, spec_cam_yaw_, spec_cam_pitch_);
    return true;
}

bool Engine::try_spray_decal() {
    if (!has_world_ || player_dead_ || cs_spectating_) {
        return false;
    }
    if (net_client_.is_connected()) {
        if (const auto* ls = net_client_.local_player_state(); ls && (ls->flags & net::kStateSpectating) != 0u) {
            return false;
        }
    }

    const f64 cooldown = static_cast<f64>(std::max(0.0f, console_.get_float("decalfrequency", 30.0f)));
    if ((net_clock_s_ - last_local_spray_time_s_) < cooldown) {
        const int rem = std::max(1, static_cast<int>(std::ceil(cooldown - (net_clock_s_ - last_local_spray_time_s_))));
        console_.print("Spraypaint on cooldown (" + std::to_string(rem) + "s remaining).");
        return false;
    }

    const Vec3 eye_yup = player_.eye_position_yup();
    const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);
    const f32 cp = std::cos(last_view_pitch_);
    const Vec3 look_yup{
        cp * std::sin(last_view_yaw_),
        std::sin(last_view_pitch_),
        -cp * std::cos(last_view_yaw_)
    };
    const Vec3 look_g = physics::BspCollisionWorld::yup_to_goldsrc(look_yup);
    constexpr f32 kSprayReachUnits = 128.0f;
    const Vec3 end_g{
        eye_g.x + look_g.x * kSprayReachUnits,
        eye_g.y + look_g.y * kSprayReachUnits,
        eye_g.z + look_g.z * kSprayReachUnits
    };

    const auto tr = collision_.trace_hull(eye_g, end_g, 0u);
    if (tr.all_solid || tr.fraction >= 1.0f) {
        return false;
    }

    u8 logo_id = static_cast<u8>(std::clamp(console_.get_int("cl_logo", 0), 0, 3));
    if (!checked_tempdecal_wad_) {
        checked_tempdecal_wad_ = true;
        if (auto wad_res = vfs_.read_file("tempdecal.wad"); wad_res && !wad_res.value().empty()) {
            if (auto parsed = formats::parse_wad3_directory(wad_res.value()); parsed) {
                for (const auto& entry : parsed.value().entries) {
                    if (formats::to_lower_ascii(entry.name) == "{logo") {
                        has_custom_tempdecal_logo_ = true;
                        break;
                    }
                }
                if (has_custom_tempdecal_logo_) {
                    core::log_info("Spray", "Detected custom GoldSrc tempdecal.wad ({LOGO).");
                }
            }
        }
    }

    last_local_spray_time_s_ = net_clock_s_;
    if (net_client_.is_connected()) {
        net_client_.send_spray(logo_id, tr.end_pos, tr.plane_normal);
    } else {
        spawn_spray_decal(tr.end_pos, tr.plane_normal, logo_id);
        const Vec3 hit_yup = physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos);
        if (!play_sound_auto({"player/sprayer.wav", hit_yup, true, 0.80f, 1.0f})) {
            (void)play_sound_auto({"weapons/cbar_miss1.wav", hit_yup, true, 0.45f, 1.45f});
        }
    }
    return true;
}

std::vector<std::string> Engine::load_active_mapcycle_entries() const {
    std::vector<std::string> cycle;
    const std::string cycle_str = console_.get_string("mp_mapcycle", "");
    if (!cycle_str.empty()) {
        std::size_t pos = 0;
        while (pos < cycle_str.size()) {
            const std::size_t comma = cycle_str.find(',', pos);
            std::string entry = (comma == std::string::npos) ? cycle_str.substr(pos) : cycle_str.substr(pos, comma - pos);
            const std::string_view trimmed = trim_cfg_sv(entry);
            if (!trimmed.empty()) {
                cycle.emplace_back(trimmed);
            }
            if (comma == std::string::npos) break;
            pos = comma + 1u;
        }
        return cycle;
    }

    if (auto mc_bytes = vfs_.read_file("mapcycle.txt"); mc_bytes && !mc_bytes.value().empty()) {
        const auto& bytes = mc_bytes.value();
        const std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        cycle = net::parse_mapcycle_text(sv);
    }
    return cycle;
}

void Engine::import_legacy_goldsrc_cfg_if_needed() {
    checked_tempdecal_wad_ = false;
    has_custom_tempdecal_logo_ = false;
    if (game_folder_path_.empty()) {
        return;
    }
    std::error_code ec;
    // Never overwrite existing GoldSrc Reborn saved configs
    if (std::filesystem::exists(game_folder_path_ / "gsr_config.cfg", ec) && !ec) {
        return;
    }

    std::size_t imported_binds = 0u;
    std::size_t imported_cvars = 0u;

    auto import_file = [&](const std::filesystem::path& cfg_path) {
        if (!std::filesystem::is_regular_file(cfg_path, ec) || ec) return;
        std::ifstream in(cfg_path);
        if (!in.is_open()) return;
        std::string line;
        while (std::getline(in, line)) {
            const auto toks = tokenize_cfg_line(line);
            if (toks.size() < 2u) continue;
            const std::string verb = formats::to_lower_ascii(toks[0]);
            if (verb == "bind" && toks.size() >= 3u) {
                const std::string key = formats::to_lower_ascii(toks[1]);
                if (is_safe_legacy_bind_key(key) && is_safe_legacy_bind_cmd(toks[2])) {
                    bind_key(key, toks[2]);
                    ++imported_binds;
                }
                continue;
            }
            if (verb == "m_pitch") {
                char* endp = nullptr;
                const float mp = std::strtof(toks[1].c_str(), &endp);
                if (endp != toks[1].c_str() && std::isfinite(mp)) {
                    console_.set_cvar("m_invert_y", (mp < 0.0f) ? "1" : "0");
                    ++imported_cvars;
                }
                continue;
            }
            static constexpr std::array<std::pair<std::string_view, std::string_view>, 15> kSafeCvars = {{
                {"name", "name"},
                {"sensitivity", "sensitivity"},
                {"zoom_sensitivity_ratio", "zoom_sensitivity_ratio"},
                {"m_invert_y", "m_invert_y"},
                {"volume", "volume"},
                {"mp3volume", "MP3Volume"},
                {"bgmvolume", "bgmvolume"},
                {"cl_righthand", "cl_righthand"},
                {"cl_dynamiccrosshair", "cl_dynamiccrosshair"},
                {"cl_crosshair_color", "cl_crosshair_color"},
                {"cl_crosshair_size", "cl_crosshair_size"},
                {"cl_crosshair_translucent", "cl_crosshair_translucent"},
                {"hud_fastswitch", "hud_fastswitch"},
                {"default_fov", "default_fov"},
                {"crosshair", "crosshair"},
            }};
            for (const auto& [legacy_low, gsr_name] : kSafeCvars) {
                if (verb == legacy_low && !toks[1].empty()) {
                    console_.set_cvar(std::string(gsr_name), toks[1]);
                    ++imported_cvars;
                    break;
                }
            }
        }
    };

    import_file(game_folder_path_ / "config.cfg");
    import_file(game_folder_path_ / "userconfig.cfg");

    if (imported_binds > 0u || imported_cvars > 0u) {
        core::log_info("Config", "Imported classic GoldSrc config.cfg/userconfig.cfg fallback (" +
                                     std::to_string(imported_binds) + " binds, " +
                                     std::to_string(imported_cvars) + " CVars).");
    }
}

} // namespace gsr::runtime

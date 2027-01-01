// Whose game is it? A guest on the server of somebody else must not cheat there, and must not try to run that server.

#include "gsr/runtime/engine.hpp"

#include "gsr/formats/bsp30.hpp"

#include <algorithm>
#include <array>

namespace gsr::runtime {

std::string Engine::why_not_as_guest(const std::vector<std::string>& args, u32 cvar_flags) const {
    if (!is_guest() || args.empty()) return {};
    static constexpr std::array<std::string_view, 12> kOnlyForTheHost = {
        "noclip", "god", "hurt", "ent_fire", "give_mod", "kick", "mp_restart", "changelevel", "host_timescale", "sv_restart",
        "sv_restartround", "save"
    };
    const std::string name = formats::to_lower_ascii(args.front());
    const bool is_cheat = name == "impulse" && args.size() >= 2 && args[1] != "100" && args[1] != "201"; // Flashlight and spray
    if (is_cheat || (cvar_flags & (core::FCVAR_SERVER | core::FCVAR_CHEAT)) != 0u || name.starts_with("bot_") ||
        std::find(kOnlyForTheHost.begin(), kOnlyForTheHost.end(), name) != kOnlyForTheHost.end()) {
        return "This is not your server, so \"" + name + (is_cheat ? " " + args[1] : "") + "\" does nothing here. Only the host can use it.";
    }
    return {};
}

// Whoever starts a game of their own says goodbye first. Else the server would go on moving the player on the wrong map.
void Engine::leave_server_of_others() {
    if (is_guest()) disconnect_multiplayer();
}

} // namespace gsr::runtime

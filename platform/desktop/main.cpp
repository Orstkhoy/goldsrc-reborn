#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#include <iostream>
#include <string>
#include <string_view>

namespace {

void print_usage() {
    std::cout
        << "GoldSrc Reborn Desktop Launcher\n"
        << "Usage: goldsrc_reborn [options]\n"
        << "  --backend=<auto|vulkan|null>   Select RHI backend (default: auto)\n"
        << "  --game=<mod_dir>               Game/mod directory (default: valve)\n"
        << "  --base=<path>                  Base game installation path (default: .)\n"
        << "  --no-validation                Disable Vulkan validation layers\n"
        << "  --help                         Show this message\n";
}

} // namespace

int main(int argc, char** argv) {
    gsr::runtime::EngineConfig config{};

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else if (arg == "--backend=vulkan") {
            config.graphics_backend = gsr::rhi::BackendType::Vulkan;
        } else if (arg == "--backend=null") {
            config.graphics_backend = gsr::rhi::BackendType::Null;
        } else if (arg == "--backend=auto") {
            config.graphics_backend = gsr::rhi::BackendType::Auto;
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
        } else {
            gsr::core::log_warn("Desktop", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }

    // Milestone 0 smoke tick: verify job system + RHI frame submission + clean teardown.
    engine.tick_once();
    engine.shutdown();
    return 0;
}

#include "gsr/formats/test_map_gen.hpp"

#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    const char* out_path = (argc > 1) ? argv[1] : "gsr_testchamber.bsp";
    const auto bytes = gsr::formats::generate_testchamber_bsp30();
    std::ofstream out(out_path, std::ios::binary);
    if (!out) {
        std::cerr << "Failed to open output file: " << out_path << "\n";
        return 1;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out.good()) {
        std::cerr << "Failed to write output file: " << out_path << "\n";
        return 1;
    }
    std::cout << "Exported " << out_path << " (" << bytes.size() << " bytes)\n";
    return 0;
}

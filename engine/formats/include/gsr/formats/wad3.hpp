#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace gsr::formats {

inline constexpr std::array<char, 4> kWad3Magic = {'W', 'A', 'D', '3'};

struct Wad3Entry {
    u32 file_offset = 0;
    u32 disk_size = 0;
    u32 uncompressed_size = 0;
    u8 type = 0;
    u8 compression = 0;
    std::string name;
};

struct Wad3Archive {
    std::vector<Wad3Entry> entries;
};

[[nodiscard]] Result<Wad3Archive> parse_wad3_directory(std::span<const u8> bytes);

} // namespace gsr::formats

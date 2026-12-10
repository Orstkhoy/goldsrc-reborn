#include "gsr/formats/wad3.hpp"

#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kWad3HeaderSize = 12;
constexpr std::size_t kWad3DirEntrySize = 32;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

} // namespace

Result<Wad3Archive> parse_wad3_directory(std::span<const u8> bytes) {
    if (bytes.size() < kWad3HeaderSize) {
        return Error{"WAD3 buffer is too small for header"};
    }

    if (std::memcmp(bytes.data(), kWad3Magic.data(), kWad3Magic.size()) != 0) {
        return Error{"Invalid WAD3 magic signature"};
    }

    const i32 entry_count = read_le<i32>(bytes.data() + 4);
    const i32 dir_offset = read_le<i32>(bytes.data() + 8);
    if (entry_count < 0 || dir_offset < 0) {
        return Error{"WAD3 header contains negative count or offset"};
    }

    const auto ucount = static_cast<std::size_t>(entry_count);
    const auto uoffset = static_cast<std::size_t>(dir_offset);
    if (uoffset > bytes.size() || ucount > ((bytes.size() - uoffset) / kWad3DirEntrySize)) {
        return Error{"WAD3 directory table exceeds buffer size"};
    }

    Wad3Archive archive{};
    archive.entries.reserve(ucount);

    for (std::size_t i = 0; i < ucount; ++i) {
        const u8* ptr = bytes.data() + uoffset + i * kWad3DirEntrySize;
        Wad3Entry entry{};
        entry.file_offset = read_le<u32>(ptr + 0);
        entry.disk_size = read_le<u32>(ptr + 4);
        entry.uncompressed_size = read_le<u32>(ptr + 8);
        entry.type = ptr[12];
        entry.compression = ptr[13];

        const char* raw_name = reinterpret_cast<const char*>(ptr + 16);
        std::size_t name_len = 0;
        while (name_len < 16 && raw_name[name_len] != '\0') {
            ++name_len;
        }
        entry.name.assign(raw_name, name_len);
        archive.entries.push_back(std::move(entry));
    }

    return archive;
}

} // namespace gsr::formats

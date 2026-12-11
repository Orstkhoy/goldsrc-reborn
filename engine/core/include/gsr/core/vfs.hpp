#pragma once

#include "gsr/core/types.hpp"

#include <filesystem>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::core {

struct MountPoint {
    std::filesystem::path host_path;
    i32 priority = 0; // Higher priority overrides lower (e.g. mod dir > valve/)
};

class Vfs {
public:
    void mount_directory(std::filesystem::path host_path, i32 priority = 0);
    void clear_mounts();

    void mount_memory_file(std::string_view virtual_path, std::vector<u8> bytes, i32 priority = 20);
    void clear_memory_files();

    [[nodiscard]] bool exists(std::string_view virtual_path) const;
    [[nodiscard]] Result<std::vector<u8>> read_file(std::string_view virtual_path) const;
    [[nodiscard]] std::size_t mount_count() const noexcept;
    [[nodiscard]] std::size_t memory_file_count() const noexcept;
    [[nodiscard]] std::vector<std::string> list_files(
        std::string_view prefix = {},
        std::string_view extension = {}
    ) const;

private:
    struct MemoryFile {
        std::string virtual_path;
        std::vector<u8> bytes;
        i32 priority = 20;
    };

    mutable std::shared_mutex mutex_;
    std::vector<MountPoint> mounts_;
    std::unordered_map<std::string, MemoryFile> memory_files_;
};

} // namespace gsr::core

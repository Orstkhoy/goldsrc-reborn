#pragma once

#include "gsr/core/types.hpp"

#include <filesystem>
#include <memory>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::core {

struct PakEntryRef {
    std::filesystem::path pak_host_path;
    u64 offset = 0;
    u32 size = 0;
};

struct PakMountIndex {
    std::unordered_map<std::string, PakEntryRef> entries;
    std::vector<std::string> sorted_paths;
    u32 archive_count = 0;
};

struct MountPoint {
    std::filesystem::path host_path;
    i32 priority = 0; // Higher priority overrides lower (e.g. mod dir > valve/)
    std::filesystem::path canonical_root;
    std::shared_ptr<const PakMountIndex> pak_index;
};

class Vfs {
public:
    void mount_directory(std::filesystem::path host_path, i32 priority = 0);
    void mount_dir(std::filesystem::path host_path, i32 priority = 0) {
        mount_directory(std::move(host_path), priority);
    }
    void clear_mounts();

    [[nodiscard]] bool exists(std::string_view virtual_path) const;
    [[nodiscard]] Result<std::vector<u8>> read_file(std::string_view virtual_path) const;
    [[nodiscard]] Result<std::vector<u8>> read_bytes(std::string_view virtual_path) const {
        return read_file(virtual_path);
    }

    // Lists normalized lowercase virtual paths (using '/' separators) under `virtual_dir`
    // ("" = root), optionally filtered by case-insensitive `extension_filter` (e.g. ".bsp" or "bsp").
    [[nodiscard]] std::vector<std::string> list_files(
        std::string_view virtual_dir = {},
        std::string_view extension_filter = {},
        bool recursive = false
    ) const;

    [[nodiscard]] std::size_t mount_count() const;
    [[nodiscard]] std::size_t pak_archive_count() const;

private:
    mutable std::shared_mutex mutex_;
    std::vector<MountPoint> mounts_;
};

} // namespace gsr::core

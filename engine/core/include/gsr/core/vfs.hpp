#pragma once

#include "gsr/core/types.hpp"

#include <filesystem>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::core {

struct MountPoint {
    std::filesystem::path host_path;
    i32 priority = 0; // Higher priority overrides lower (e.g. mod dir > valve/)
    std::filesystem::path canonical_root;
};

class Vfs {
public:
    void mount_directory(std::filesystem::path host_path, i32 priority = 0);
    void clear_mounts();

    [[nodiscard]] bool exists(std::string_view virtual_path) const;
    [[nodiscard]] Result<std::vector<u8>> read_file(std::string_view virtual_path) const;
    [[nodiscard]] std::size_t mount_count() const;

private:
    mutable std::shared_mutex mutex_;
    std::vector<MountPoint> mounts_;
};

} // namespace gsr::core

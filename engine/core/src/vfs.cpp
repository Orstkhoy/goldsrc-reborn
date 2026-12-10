#include "gsr/core/vfs.hpp"

#include <algorithm>
#include <fstream>

namespace gsr::core {

namespace {
std::filesystem::path normalize_virtual_path(std::string_view virtual_path) {
    std::string cleaned(virtual_path);
    std::replace(cleaned.begin(), cleaned.end(), '\\', '/');
    while (!cleaned.empty() && cleaned.front() == '/') {
        cleaned.erase(cleaned.begin());
    }
    return std::filesystem::path(cleaned).lexically_normal();
}
} // namespace

void Vfs::mount_directory(std::filesystem::path host_path, i32 priority) {
    mounts_.push_back(MountPoint{std::move(host_path), priority});
    std::stable_sort(mounts_.begin(), mounts_.end(), [](const MountPoint& a, const MountPoint& b) {
        return a.priority > b.priority;
    });
}

void Vfs::clear_mounts() {
    mounts_.clear();
}

bool Vfs::exists(std::string_view virtual_path) const {
    const auto rel = normalize_virtual_path(virtual_path);
    if (rel.empty() || rel.is_absolute()) {
        return false;
    }

    std::error_code ec;
    for (const auto& mount : mounts_) {
        const auto candidate = mount.host_path / rel;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            return true;
        }
    }
    return false;
}

Result<std::vector<u8>> Vfs::read_file(std::string_view virtual_path) const {
    const auto rel = normalize_virtual_path(virtual_path);
    if (rel.empty() || rel.is_absolute()) {
        return Error{"Invalid virtual file path"};
    }

    std::error_code ec;
    for (const auto& mount : mounts_) {
        const auto candidate = mount.host_path / rel;
        if (!std::filesystem::is_regular_file(candidate, ec) || ec) {
            continue;
        }

        std::ifstream stream(candidate, std::ios::binary | std::ios::ate);
        if (!stream) {
            return Error{"Failed to open file: " + candidate.string()};
        }

        const auto end_pos = stream.tellg();
        if (end_pos < 0) {
            return Error{"Failed to determine file size: " + candidate.string()};
        }

        std::vector<u8> buffer(static_cast<std::size_t>(end_pos));
        stream.seekg(0, std::ios::beg);
        if (!buffer.empty() && !stream.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()))) {
            return Error{"Failed to read file contents: " + candidate.string()};
        }
        return buffer;
    }

    return Error{"File not found in VFS: " + std::string(virtual_path)};
}

} // namespace gsr::core

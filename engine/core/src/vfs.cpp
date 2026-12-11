#include "gsr/core/vfs.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>

namespace gsr::core {

namespace {

u8 ascii_lower_byte(u8 c) noexcept {
    return (c >= static_cast<u8>('A') && c <= static_cast<u8>('Z'))
               ? static_cast<u8>(c + ('a' - 'A'))
               : c;
}

bool iequals_u8_ascii(std::u8string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ascii_lower_byte(static_cast<u8>(a[i])) != ascii_lower_byte(static_cast<u8>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool normalize_virtual_path(
    std::string_view virtual_path,
    std::filesystem::path& out_rel,
    std::vector<std::string>& out_parts
) {
    out_rel.clear();
    out_parts.clear();

    if (virtual_path.empty()) {
        return false;
    }
    if (virtual_path.find('\0') != std::string_view::npos ||
        virtual_path.find(':') != std::string_view::npos) {
        return false;
    }
    if (virtual_path.front() == '/' || virtual_path.front() == '\\') {
        return false;
    }

    std::string cleaned(virtual_path);
    std::replace(cleaned.begin(), cleaned.end(), '\\', '/');
    if (cleaned.back() == '/') {
        return false;
    }

    const std::filesystem::path raw_path(cleaned);
    if (raw_path.is_absolute() || raw_path.has_root_name() || raw_path.has_root_directory()) {
        return false;
    }

    // Split on '/' and enforce lexical containment inside mount root.
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos < cleaned.size()) {
        std::size_t slash = cleaned.find('/', pos);
        if (slash == std::string::npos) {
            slash = cleaned.size();
        }
        const std::string_view seg(cleaned.data() + pos, slash - pos);
        pos = slash + 1;

        if (seg.empty()) {
            continue;
        }
        if (seg.size() >= 2 &&
            std::isalpha(static_cast<unsigned char>(seg[0])) != 0 &&
            seg[1] == ':') {
            return false;
        }
        if (seg == ".") {
            continue;
        }
        if (seg == "..") {
            if (parts.empty()) {
                return false;
            }
            parts.pop_back();
            continue;
        }
        parts.emplace_back(seg);
    }

    if (parts.empty()) {
        return false;
    }

    std::filesystem::path rel;
    for (const auto& part : parts) {
        rel /= part;
    }
    rel = rel.lexically_normal();

    if (rel.empty() || rel == "." || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) {
        return false;
    }
    for (const auto& comp : rel) {
        if (comp.empty() || comp == "." || comp == "..") {
            return false;
        }
    }

    out_rel = std::move(rel);
    out_parts = std::move(parts);
    return true;
}

std::filesystem::path resolve_host_file(
    const std::filesystem::path& mount_root,
    const std::filesystem::path& rel,
    const std::vector<std::string>& parts
) {
    std::error_code ec;
    const auto direct = mount_root / rel;
    if (std::filesystem::is_regular_file(direct, ec) && !ec) {
        return direct;
    }

    // Case-insensitive component-by-component fallback for case-sensitive filesystems (Linux/Android).
    ec.clear();
    if (!std::filesystem::is_directory(mount_root, ec) || ec) {
        return {};
    }

    std::filesystem::path current = mount_root;
    for (std::size_t idx = 0; idx < parts.size(); ++idx) {
        const bool is_last = (idx + 1 == parts.size());
        const std::string& target = parts[idx];

        const auto exact = current / target;
        ec.clear();
        if (is_last) {
            if (std::filesystem::is_regular_file(exact, ec) && !ec) {
                current = exact;
                continue;
            }
        } else {
            if (std::filesystem::is_directory(exact, ec) && !ec) {
                current = exact;
                continue;
            }
        }

        std::error_code dir_ec;
        std::filesystem::directory_iterator it(current, dir_ec);
        const std::filesystem::directory_iterator end{};
        if (dir_ec) {
            return {};
        }

        bool matched = false;
        while (it != end) {
            const auto& entry = *it;
            bool name_matches = false;
            try {
                const auto u8name = entry.path().filename().u8string();
                name_matches = iequals_u8_ascii(u8name, target);
            } catch (...) {
                name_matches = false;
            }

            if (name_matches) {
                std::error_code entry_ec;
                const bool type_ok = is_last
                                         ? entry.is_regular_file(entry_ec)
                                         : entry.is_directory(entry_ec);
                if (!entry_ec && type_ok) {
                    current = entry.path();
                    matched = true;
                    break;
                }
            }

            dir_ec.clear();
            it.increment(dir_ec);
            if (dir_ec) {
                break;
            }
        }

        if (!matched) {
            return {};
        }
    }

    ec.clear();
    if (std::filesystem::is_regular_file(current, ec) && !ec) {
        return current;
    }
    return {};
}

} // namespace

void Vfs::mount_directory(std::filesystem::path host_path, i32 priority) {
    std::unique_lock lock(mutex_);
    mounts_.push_back(MountPoint{std::move(host_path), priority});
    std::stable_sort(mounts_.begin(), mounts_.end(), [](const MountPoint& a, const MountPoint& b) {
        return a.priority > b.priority;
    });
}

void Vfs::clear_mounts() {
    std::unique_lock lock(mutex_);
    mounts_.clear();
}

std::size_t Vfs::mount_count() const {
    std::shared_lock lock(mutex_);
    return mounts_.size();
}

bool Vfs::exists(std::string_view virtual_path) const {
    std::filesystem::path rel;
    std::vector<std::string> parts;
    if (!normalize_virtual_path(virtual_path, rel, parts)) {
        return false;
    }

    std::vector<MountPoint> mounts_snapshot;
    {
        std::shared_lock lock(mutex_);
        mounts_snapshot = mounts_;
    }

    for (const auto& mount : mounts_snapshot) {
        if (!resolve_host_file(mount.host_path, rel, parts).empty()) {
            return true;
        }
    }
    return false;
}

Result<std::vector<u8>> Vfs::read_file(std::string_view virtual_path) const {
    std::filesystem::path rel;
    std::vector<std::string> parts;
    if (!normalize_virtual_path(virtual_path, rel, parts)) {
        return Error{"Invalid virtual file path"};
    }

    std::vector<MountPoint> mounts_snapshot;
    {
        std::shared_lock lock(mutex_);
        mounts_snapshot = mounts_;
    }

    for (const auto& mount : mounts_snapshot) {
        const auto candidate = resolve_host_file(mount.host_path, rel, parts);
        if (candidate.empty()) {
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

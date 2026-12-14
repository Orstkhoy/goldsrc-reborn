#include "gsr/core/vfs.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <fstream>
#include <limits>
#include <mutex>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gsr::core {

namespace {

constexpr std::uintmax_t kMaxVfsFileSize = 512ull * 1024ull * 1024ull; // 512 MB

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

std::filesystem::path verify_contained_regular_file(
    const std::filesystem::path& canon_root,
    const std::filesystem::path& candidate
) {
    std::error_code ec;
    const auto sym_st = std::filesystem::symlink_status(candidate, ec);
    if (ec || std::filesystem::is_symlink(sym_st) || !std::filesystem::is_regular_file(sym_st)) {
        return {};
    }
    const auto canon_file = std::filesystem::canonical(candidate, ec);
    if (ec || !std::filesystem::is_regular_file(canon_file, ec) || ec) {
        return {};
    }

    // Verify strict component-wise prefix containment under canonical mount root.
    auto root_it = canon_root.begin();
    auto file_it = canon_file.begin();
    for (; root_it != canon_root.end(); ++root_it, ++file_it) {
        if (file_it == canon_file.end() || *file_it != *root_it) {
            return {};
        }
    }
    if (file_it == canon_file.end()) {
        return {};
    }
    return canon_file;
}

std::filesystem::path resolve_host_file(
    const MountPoint& mount,
    const std::vector<std::string>& parts
) {
    std::error_code ec;
    std::filesystem::path canon_root = mount.canonical_root;
    if (canon_root.empty()) {
        canon_root = std::filesystem::canonical(mount.host_path, ec);
        if (ec) {
            return {};
        }
    }
    if (!std::filesystem::is_directory(canon_root, ec) || ec) {
        return {};
    }

    // Traverse component-by-component, checking symlink_status at every step so
    // intermediate symlinks cannot escape canon_root.
    std::filesystem::path current = canon_root;
    for (std::size_t idx = 0; idx < parts.size(); ++idx) {
        const bool is_last = (idx + 1 == parts.size());
        const std::string& target = parts[idx];

        const auto exact = current / target;
        ec.clear();
        const auto exact_st = std::filesystem::symlink_status(exact, ec);
        if (!ec && !std::filesystem::is_symlink(exact_st)) {
            if (is_last ? std::filesystem::is_regular_file(exact_st)
                        : std::filesystem::is_directory(exact_st)) {
                current = exact;
                continue;
            }
        }

        // Case-insensitive fallback for case-sensitive filesystems (Linux/Android).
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
                const auto entry_st = std::filesystem::symlink_status(entry.path(), entry_ec);
                if (!entry_ec && !std::filesystem::is_symlink(entry_st)) {
                    const bool type_ok = is_last
                                             ? std::filesystem::is_regular_file(entry_st)
                                             : std::filesystem::is_directory(entry_st);
                    if (type_ok) {
                        current = entry.path();
                        matched = true;
                        break;
                    }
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

    return verify_contained_regular_file(canon_root, current);
}

#ifndef _WIN32
struct FdGuard {
    int fd = -1;
    ~FdGuard() noexcept {
        if (fd >= 0) {
            ::close(fd);
        }
    }
};
#endif

} // namespace

void Vfs::mount_directory(std::filesystem::path host_path, i32 priority) {
    std::error_code ec;
    auto canon_root = std::filesystem::canonical(host_path, ec);
    if (ec || !std::filesystem::is_directory(canon_root, ec) || ec) {
        canon_root.clear();
    }

    std::unique_lock lock(mutex_);
    mounts_.push_back(MountPoint{std::move(host_path), priority, std::move(canon_root)});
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
        if (!resolve_host_file(mount, parts).empty()) {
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
        const auto candidate = resolve_host_file(mount, parts);
        if (candidate.empty()) {
            continue;
        }

#ifndef _WIN32
        const int fd = ::open(candidate.c_str(), O_RDONLY | O_NOFOLLOW);
        if (fd < 0) {
            return Error{"Failed to open file: " + candidate.string()};
        }
        FdGuard fd_guard{fd};

        struct stat st{};
        if (::fstat(fd, &st) != 0) {
            return Error{"Failed to stat file: " + candidate.string()};
        }
        if (!S_ISREG(st.st_mode)) {
            return Error{"Path is not a regular file: " + candidate.string()};
        }
        if (st.st_size < 0) {
            return Error{"Failed to determine file size: " + candidate.string()};
        }
        const auto u_size = static_cast<std::uintmax_t>(st.st_size);
        if (u_size > kMaxVfsFileSize ||
            u_size > static_cast<std::uintmax_t>(std::numeric_limits<std::size_t>::max())) {
            return Error{"File exceeds maximum allowed VFS size: " + candidate.string()};
        }

        std::vector<u8> buffer(static_cast<std::size_t>(u_size));
        std::size_t total = 0;
        while (total < buffer.size()) {
            const ssize_t n = ::read(fd, buffer.data() + total, buffer.size() - total);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return Error{"Failed to read file contents: " + candidate.string()};
            }
            if (n == 0) {
                buffer.resize(total);
                break;
            }
            total += static_cast<std::size_t>(n);
        }
        return buffer;
#else
        std::error_code size_ec;
        const std::uintmax_t file_sz = std::filesystem::file_size(candidate, size_ec);
        if (size_ec) {
            return Error{"Failed to determine file size: " + candidate.string()};
        }
        if (file_sz > kMaxVfsFileSize ||
            file_sz > static_cast<std::uintmax_t>(std::numeric_limits<std::size_t>::max()) ||
            file_sz > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
            return Error{"File exceeds maximum allowed VFS size: " + candidate.string()};
        }

        std::ifstream stream(candidate, std::ios::binary | std::ios::ate);
        if (!stream) {
            return Error{"Failed to open file: " + candidate.string()};
        }

        const auto end_pos = stream.tellg();
        if (end_pos < std::ifstream::pos_type(0)) {
            return Error{"Failed to determine file size: " + candidate.string()};
        }
        const auto end_off = static_cast<std::streamoff>(end_pos);
        if (end_off < 0) {
            return Error{"Failed to determine file size: " + candidate.string()};
        }
        const auto u_size = static_cast<std::uintmax_t>(end_off);
        if (u_size > kMaxVfsFileSize ||
            u_size > static_cast<std::uintmax_t>(std::numeric_limits<std::size_t>::max()) ||
            u_size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
            return Error{"File exceeds maximum allowed VFS size: " + candidate.string()};
        }

        std::vector<u8> buffer(static_cast<std::size_t>(u_size));
        stream.seekg(0, std::ios::beg);
        if (!buffer.empty() && !stream.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()))) {
            return Error{"Failed to read file contents: " + candidate.string()};
        }
        return buffer;
#endif
    }

    return Error{"File not found in VFS: " + std::string(virtual_path)};
}

} // namespace gsr::core

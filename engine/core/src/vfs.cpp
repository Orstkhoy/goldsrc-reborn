#include "gsr/core/vfs.hpp"

#include <algorithm>
#include <fstream>
#include <mutex>
#include <optional>

namespace gsr::core {

namespace {

std::string to_lower_ascii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char c : input) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') {
            out.push_back(static_cast<char>(uc + ('a' - 'A')));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

bool is_ascii_alpha(char c) noexcept {
    const auto uc = static_cast<unsigned char>(c);
    return (uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z');
}

struct NormalizedVirtualPath {
    std::vector<std::string> segments;
    std::string generic_path;
    std::string lower_key;
    std::filesystem::path rel_path;
};

// Validates and normalizes a relative virtual path.
// Rejects empty paths, embedded NULs, absolute/rooted paths (POSIX '/' or Windows drive/UNC),
// trailing directory slashes, and any traversal escaping above the virtual root ("..").
std::optional<NormalizedVirtualPath> normalize_virtual_path(std::string_view virtual_path) {
    if (virtual_path.empty() || virtual_path.find('\0') != std::string_view::npos) {
        return std::nullopt;
    }

    std::string cleaned(virtual_path);
    std::replace(cleaned.begin(), cleaned.end(), '\\', '/');

    // Reject POSIX absolute paths ("/...") and UNC-style paths ("//...").
    if (cleaned.front() == '/') {
        return std::nullopt;
    }

    // Reject Windows drive-letter paths ("C:/...", "C:foo") on all platforms.
    if (cleaned.size() >= 2 && is_ascii_alpha(cleaned[0]) && cleaned[1] == ':') {
        return std::nullopt;
    }

    // Reject trailing directory slash.
    if (cleaned.back() == '/') {
        return std::nullopt;
    }

    std::vector<std::string> segments;
    std::size_t pos = 0;
    while (pos < cleaned.size()) {
        const std::size_t slash = cleaned.find('/', pos);
        const std::size_t end = (slash == std::string::npos) ? cleaned.size() : slash;
        if (end > pos) {
            std::string seg = cleaned.substr(pos, end - pos);
            if (seg == ".") {
                // Skip no-op current-directory segment.
            } else if (seg == "..") {
                if (segments.empty()) {
                    return std::nullopt; // Traversal above virtual root.
                }
                segments.pop_back();
            } else {
                // Reject Windows drive letters / NTFS alternate streams in any path segment.
                if (seg.find(':') != std::string::npos) {
                    return std::nullopt;
                }
                segments.push_back(std::move(seg));
            }
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }

    if (segments.empty()) {
        return std::nullopt;
    }

    NormalizedVirtualPath result;
    result.segments = std::move(segments);
    for (std::size_t i = 0; i < result.segments.size(); ++i) {
        if (i > 0) {
            result.generic_path.push_back('/');
        }
        result.generic_path += result.segments[i];
    }

    result.rel_path = std::filesystem::path(result.generic_path).lexically_normal();
    if (result.rel_path.empty() ||
        result.rel_path.is_absolute() ||
        result.rel_path.has_root_name() ||
        result.rel_path.has_root_directory()) {
        return std::nullopt;
    }

    const auto first_part = *result.rel_path.begin();
    if (first_part == ".." || first_part == ".") {
        return std::nullopt;
    }

    result.lower_key = to_lower_ascii(result.generic_path);
    return result;
}

// Resolves a normalized virtual path inside a host directory mount.
// Tries exact match first, then walks components case-insensitively for POSIX/Linux/Android.
std::optional<std::filesystem::path> resolve_host_file(
    const std::filesystem::path& mount_root,
    const NormalizedVirtualPath& norm
) {
    std::error_code ec;
    const auto exact = mount_root / norm.rel_path;
    if (std::filesystem::is_regular_file(exact, ec) && !ec) {
        return exact;
    }

    ec.clear();
    if (!std::filesystem::is_directory(mount_root, ec) || ec) {
        return std::nullopt;
    }

    std::filesystem::path current = mount_root;
    for (std::size_t i = 0; i < norm.segments.size(); ++i) {
        const bool is_last = (i + 1 == norm.segments.size());
        const auto& seg = norm.segments[i];

        ec.clear();
        const auto exact_step = current / seg;
        const bool exact_ok = is_last
                                  ? (std::filesystem::is_regular_file(exact_step, ec) && !ec)
                                  : (std::filesystem::is_directory(exact_step, ec) && !ec);
        if (exact_ok) {
            current = exact_step;
            continue;
        }

        const std::string target_lower = to_lower_ascii(seg);
        ec.clear();
        std::filesystem::directory_iterator it(
            current,
            std::filesystem::directory_options::skip_permission_denied,
            ec
        );
        if (ec) {
            return std::nullopt;
        }

        bool found = false;
        const std::filesystem::directory_iterator end_it;
        while (it != end_it) {
            const auto entry_path = it->path();
            const std::string entry_name_lower = to_lower_ascii(entry_path.filename().string());
            if (entry_name_lower == target_lower) {
                std::error_code type_ec;
                const bool type_ok = is_last
                                         ? (it->is_regular_file(type_ec) && !type_ec)
                                         : (it->is_directory(type_ec) && !type_ec);
                if (type_ok) {
                    current = entry_path;
                    found = true;
                    break;
                }
            }
            it.increment(ec);
            if (ec) {
                break;
            }
        }

        if (!found) {
            return std::nullopt;
        }
    }

    ec.clear();
    if (std::filesystem::is_regular_file(current, ec) && !ec) {
        return current;
    }
    return std::nullopt;
}

bool matches_prefix_and_ext(
    const std::string& lower_path,
    const std::string& lower_prefix,
    const std::string& lower_ext
) noexcept {
    if (!lower_prefix.empty()) {
        if (lower_path.size() < lower_prefix.size() ||
            lower_path.compare(0, lower_prefix.size(), lower_prefix) != 0) {
            return false;
        }
    }
    if (!lower_ext.empty()) {
        if (lower_path.size() < lower_ext.size() ||
            lower_path.compare(lower_path.size() - lower_ext.size(), lower_ext.size(), lower_ext) != 0) {
            return false;
        }
    }
    return true;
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

void Vfs::mount_memory_file(std::string_view virtual_path, std::vector<u8> bytes, i32 priority) {
    auto norm = normalize_virtual_path(virtual_path);
    if (!norm) {
        return;
    }

    std::unique_lock lock(mutex_);
    const auto it = memory_files_.find(norm->lower_key);
    if (it == memory_files_.end() || priority >= it->second.priority) {
        memory_files_[norm->lower_key] = MemoryFile{
            std::move(norm->generic_path),
            std::move(bytes),
            priority
        };
    }
}

void Vfs::clear_memory_files() {
    std::unique_lock lock(mutex_);
    memory_files_.clear();
}

std::size_t Vfs::mount_count() const noexcept {
    std::shared_lock lock(mutex_);
    return mounts_.size();
}

std::size_t Vfs::memory_file_count() const noexcept {
    std::shared_lock lock(mutex_);
    return memory_files_.size();
}

bool Vfs::exists(std::string_view virtual_path) const {
    const auto norm = normalize_virtual_path(virtual_path);
    if (!norm) {
        return false;
    }

    std::vector<MountPoint> mounts_snapshot;
    {
        std::shared_lock lock(mutex_);
        if (memory_files_.find(norm->lower_key) != memory_files_.end()) {
            return true;
        }
        mounts_snapshot = mounts_;
    }

    for (const auto& mount : mounts_snapshot) {
        if (resolve_host_file(mount.host_path, *norm).has_value()) {
            return true;
        }
    }
    return false;
}

Result<std::vector<u8>> Vfs::read_file(std::string_view virtual_path) const {
    const auto norm = normalize_virtual_path(virtual_path);
    if (!norm) {
        return Error{"Invalid virtual file path"};
    }

    std::optional<std::filesystem::path> winning_host_path;
    {
        std::shared_lock lock(mutex_);
        const auto mem_it = memory_files_.find(norm->lower_key);
        const MemoryFile* mem = (mem_it != memory_files_.end()) ? &mem_it->second : nullptr;

        for (const auto& mount : mounts_) {
            if (mem != nullptr && mem->priority >= mount.priority) {
                return mem->bytes;
            }
            if (auto resolved = resolve_host_file(mount.host_path, *norm)) {
                winning_host_path = std::move(resolved);
                break;
            }
        }

        if (!winning_host_path && mem != nullptr) {
            return mem->bytes;
        }
    }

    if (!winning_host_path) {
        return Error{"File not found in VFS: " + std::string(virtual_path)};
    }

    const auto& candidate = *winning_host_path;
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
    if (!buffer.empty() &&
        !stream.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()))) {
        return Error{"Failed to read file contents: " + candidate.string()};
    }
    return buffer;
}

std::vector<std::string> Vfs::list_files(std::string_view prefix, std::string_view extension) const {
    std::string norm_prefix(prefix);
    std::replace(norm_prefix.begin(), norm_prefix.end(), '\\', '/');
    norm_prefix = to_lower_ascii(norm_prefix);

    std::string norm_ext = to_lower_ascii(extension);
    if (!norm_ext.empty() && norm_ext.front() != '.') {
        norm_ext.insert(norm_ext.begin(), '.');
    }

    struct ListedEntry {
        std::string display_path;
        i32 priority = 0;
    };
    std::unordered_map<std::string, ListedEntry> entries;
    std::vector<MountPoint> mounts_snapshot;

    {
        std::shared_lock lock(mutex_);
        mounts_snapshot = mounts_;
        for (const auto& [lower_key, mem] : memory_files_) {
            if (matches_prefix_and_ext(lower_key, norm_prefix, norm_ext)) {
                entries.emplace(lower_key, ListedEntry{mem.virtual_path, mem.priority});
            }
        }
    }

    for (const auto& mount : mounts_snapshot) {
        std::error_code ec;
        if (!std::filesystem::is_directory(mount.host_path, ec) || ec) {
            continue;
        }

        std::filesystem::recursive_directory_iterator it(
            mount.host_path,
            std::filesystem::directory_options::skip_permission_denied,
            ec
        );
        if (ec) {
            continue;
        }

        const std::filesystem::recursive_directory_iterator end_it;
        while (it != end_it) {
            std::error_code file_ec;
            if (it->is_regular_file(file_ec) && !file_ec) {
                const auto rel = it->path().lexically_relative(mount.host_path);
                const std::string virt = rel.generic_string();
                if (!virt.empty() && virt.rfind("..", 0) != 0) {
                    const std::string lower = to_lower_ascii(virt);
                    if (matches_prefix_and_ext(lower, norm_prefix, norm_ext)) {
                        const auto existing = entries.find(lower);
                        if (existing == entries.end() || mount.priority > existing->second.priority) {
                            entries[lower] = ListedEntry{virt, mount.priority};
                        }
                    }
                }
            }
            it.increment(ec);
            if (ec) {
                ec.clear();
                break;
            }
        }
    }

    std::vector<std::string> out;
    out.reserve(entries.size());
    for (auto& [key, entry] : entries) {
        (void)key;
        out.push_back(std::move(entry.display_path));
    }

    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        const std::string la = to_lower_ascii(a);
        const std::string lb = to_lower_ascii(b);
        if (la != lb) {
            return la < lb;
        }
        return a < b;
    });

    return out;
}

} // namespace gsr::core

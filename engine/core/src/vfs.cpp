#include "gsr/core/vfs.hpp"
#include "zip_archive.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <unordered_set>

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

bool is_contained_under_root(
    const std::filesystem::path& canon_root,
    const std::filesystem::path& canon_target,
    bool allow_equal = false
) {
    auto root_it = canon_root.begin();
    auto target_it = canon_target.begin();
    for (; root_it != canon_root.end(); ++root_it, ++target_it) {
        if (target_it == canon_target.end() || *target_it != *root_it) {
            return false;
        }
    }
    if (!allow_equal && target_it == canon_target.end()) {
        return false;
    }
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
    if (!is_contained_under_root(canon_root, canon_file, false)) {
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

[[nodiscard]] std::string to_lower_ascii_vfs(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char ch : sv) {
        out.push_back(static_cast<char>(ascii_lower_byte(static_cast<u8>(ch))));
    }
    return out;
}

[[nodiscard]] bool iequals_ascii_vfs(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ascii_lower_byte(static_cast<u8>(a[i])) != ascii_lower_byte(static_cast<u8>(b[i]))) {
            return false;
        }
    }
    return true;
}

constexpr std::uintmax_t kPakHeaderBytes = 12u;
constexpr std::uintmax_t kPakDirEntryBytes = 64u;
constexpr std::uintmax_t kMaxPakDirEntries = 262144u; // 16 MiB directory table cap

[[nodiscard]] u32 read_le_u32_pak(const u8* p) noexcept {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8u) |
           (static_cast<u32>(p[2]) << 16u) |
           (static_cast<u32>(p[3]) << 24u);
}

[[nodiscard]] std::string join_normalized_key(const std::vector<std::string>& parts) {
    std::string key;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0u) key.push_back('/');
        key += to_lower_ascii_vfs(parts[i]);
    }
    return key;
}

[[nodiscard]] bool parse_pak_archive_number(std::string_view filename, u32& out_number) noexcept {
    if (filename.size() < 8u) return false;
    const std::string lower = to_lower_ascii_vfs(filename);
    if (!lower.starts_with("pak") || !lower.ends_with(".pak")) {
        return false;
    }
    const std::string_view digits(lower.data() + 3u, lower.size() - 7u);
    if (digits.empty() || digits.size() > 6u) {
        return false;
    }
    u32 value = 0u;
    for (char ch : digits) {
        if (ch < '0' || ch > '9') return false;
        value = value * 10u + static_cast<u32>(ch - '0');
    }
    out_number = value;
    return true;
}

[[nodiscard]] bool is_any_pak_filename(std::string_view filename) noexcept {
    if (filename.size() < 5u) return false;
    return to_lower_ascii_vfs(filename).ends_with(".pak");
}

[[nodiscard]] bool is_any_zip_filename(std::string_view filename) noexcept {
    if (filename.size() < 5u) return false;
    const std::string lower = to_lower_ascii_vfs(filename);
    return lower.ends_with(".zip") || lower.ends_with(".pk3");
}

void index_single_zip_archive(const std::filesystem::path& zip_file, PakMountIndex& out_idx) {
    bool indexed_any = false;
    const bool ok = zip_detail::index_zip_archive_file(
        zip_file,
        static_cast<u64>(kMaxVfsFileSize),
        [&](std::string_view raw_name, const zip_detail::ZipEntryMeta& meta) {
            std::filesystem::path norm_rel;
            std::vector<std::string> norm_parts;
            if (!normalize_virtual_path(raw_name, norm_rel, norm_parts)) {
                return;
            }
            const std::string key = join_normalized_key(norm_parts);
            if (key.empty()) {
                return;
            }
            PakEntryRef ref{};
            ref.pak_host_path = zip_file;
            ref.offset = meta.local_header_offset;
            ref.size = static_cast<u32>(std::min<u64>(meta.compressed_size, std::numeric_limits<u32>::max()));
            ref.uncompressed_size = static_cast<u32>(std::min<u64>(meta.uncompressed_size, std::numeric_limits<u32>::max()));
            ref.compression_method = meta.compression_method;
            ref.is_zip = true;
            out_idx.entries[key] = std::move(ref);
            indexed_any = true;
        }
    );
    if (ok && indexed_any) {
        ++out_idx.archive_count;
    }
}

[[nodiscard]] Result<std::vector<u8>> read_host_slice(
    const std::filesystem::path& host_file,
    u64 offset,
    u32 byte_len
) {
    if (static_cast<std::uintmax_t>(byte_len) > kMaxVfsFileSize ||
        static_cast<std::uintmax_t>(byte_len) > static_cast<std::uintmax_t>(std::numeric_limits<std::size_t>::max())) {
        return Error{"PAK entry exceeds maximum allowed VFS size: " + host_file.string()};
    }

#ifndef _WIN32
    const int fd = ::open(host_file.c_str(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        return Error{"Failed to open file: " + host_file.string()};
    }
    FdGuard fd_guard{fd};

    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        return Error{"Invalid regular file: " + host_file.string()};
    }
    const auto file_sz = static_cast<u64>(st.st_size);
    if (offset > file_sz || static_cast<u64>(byte_len) > (file_sz - offset)) {
        return Error{"PAK entry slice out of bounds: " + host_file.string()};
    }

    std::vector<u8> buffer(static_cast<std::size_t>(byte_len));
    std::size_t total = 0;
    while (total < buffer.size()) {
        const ssize_t n = ::pread(
            fd,
            buffer.data() + total,
            buffer.size() - total,
            static_cast<off_t>(offset + total)
        );
        if (n < 0) {
            if (errno == EINTR) continue;
            return Error{"Failed to read file slice: " + host_file.string()};
        }
        if (n == 0) {
            return Error{"Unexpected EOF while reading PAK slice: " + host_file.string()};
        }
        total += static_cast<std::size_t>(n);
    }
    return buffer;
#else
    std::error_code size_ec;
    const std::uintmax_t file_sz = std::filesystem::file_size(host_file, size_ec);
    if (size_ec || offset > file_sz || static_cast<std::uintmax_t>(byte_len) > (file_sz - offset)) {
        return Error{"PAK entry slice out of bounds: " + host_file.string()};
    }
    if (offset + byte_len > static_cast<std::uintmax_t>(std::numeric_limits<std::streamoff>::max())) {
        return Error{"PAK entry offset overflow: " + host_file.string()};
    }

    std::ifstream stream(host_file, std::ios::binary);
    if (!stream) {
        return Error{"Failed to open file: " + host_file.string()};
    }
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream) {
        return Error{"Failed to seek in PAK archive: " + host_file.string()};
    }
    std::vector<u8> buffer(static_cast<std::size_t>(byte_len));
    if (!buffer.empty() &&
        !stream.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()))) {
        return Error{"Failed to read PAK entry contents: " + host_file.string()};
    }
    return buffer;
#endif
}

void index_single_pak_archive(const std::filesystem::path& pak_file, PakMountIndex& out_idx) {
    std::error_code ec;
    const std::uintmax_t file_sz = std::filesystem::file_size(pak_file, ec);
    if (ec || file_sz < kPakHeaderBytes) {
        return;
    }

    auto hdr_res = read_host_slice(pak_file, 0u, static_cast<u32>(kPakHeaderBytes));
    if (!hdr_res || hdr_res.value().size() != kPakHeaderBytes) {
        return;
    }
    const u8* hdr = hdr_res.value().data();
    if (std::memcmp(hdr, "PACK", 4u) != 0) {
        return;
    }

    const u32 dir_offset = read_le_u32_pak(hdr + 4u);
    const u32 dir_length = read_le_u32_pak(hdr + 8u);
    if (dir_length == 0u || (dir_length % kPakDirEntryBytes) != 0u) {
        return;
    }
    const std::uintmax_t entry_count = static_cast<std::uintmax_t>(dir_length) / kPakDirEntryBytes;
    if (entry_count > kMaxPakDirEntries ||
        static_cast<std::uintmax_t>(dir_offset) > file_sz ||
        static_cast<std::uintmax_t>(dir_length) > (file_sz - static_cast<std::uintmax_t>(dir_offset))) {
        return;
    }

    auto dir_res = read_host_slice(pak_file, dir_offset, dir_length);
    if (!dir_res || dir_res.value().size() != dir_length) {
        return;
    }
    const u8* dir_data = dir_res.value().data();

    for (std::uintmax_t i = 0; i < entry_count; ++i) {
        const u8* rec = dir_data + static_cast<std::size_t>(i * kPakDirEntryBytes);
        const char* raw_name = reinterpret_cast<const char*>(rec);
        std::size_t name_len = 0u;
        while (name_len < 56u && raw_name[name_len] != '\0') {
            ++name_len;
        }
        if (name_len == 0u) {
            continue;
        }

        const u32 file_pos = read_le_u32_pak(rec + 56u);
        const u32 file_len = read_le_u32_pak(rec + 60u);
        if (static_cast<std::uintmax_t>(file_len) > kMaxVfsFileSize ||
            static_cast<std::uintmax_t>(file_pos) > file_sz ||
            static_cast<std::uintmax_t>(file_len) > (file_sz - static_cast<std::uintmax_t>(file_pos))) {
            continue;
        }

        std::filesystem::path norm_rel;
        std::vector<std::string> norm_parts;
        if (!normalize_virtual_path(std::string_view(raw_name, name_len), norm_rel, norm_parts)) {
            continue;
        }

        const std::string key = join_normalized_key(norm_parts);
        if (key.empty()) {
            continue;
        }
        out_idx.entries[key] = PakEntryRef{pak_file, static_cast<u64>(file_pos), file_len};
    }

    ++out_idx.archive_count;
}

[[nodiscard]] std::shared_ptr<const PakMountIndex> build_pak_mount_index(
    const std::filesystem::path& canon_root
) {
    if (canon_root.empty()) {
        return nullptr;
    }

    struct CandidatePak {
        u8 tier = 0; // 0 = numbered pak0..pakN, 1 = custom *.pak, 2 = *.zip/*.pk3 packs
        u32 number = 0;
        std::string lower_name;
        std::filesystem::path canonical_file;
    };
    std::vector<CandidatePak> paks;

    std::error_code dir_ec;
    std::filesystem::directory_iterator it(canon_root, dir_ec);
    const std::filesystem::directory_iterator end;
    for (; !dir_ec && it != end; it.increment(dir_ec)) {
        std::error_code st_ec;
        const auto sym_st = std::filesystem::symlink_status(it->path(), st_ec);
        if (st_ec || std::filesystem::is_symlink(sym_st) || !std::filesystem::is_regular_file(sym_st)) {
            continue;
        }
        const std::string fname = it->path().filename().string();
        const bool is_pak = is_any_pak_filename(fname);
        const bool is_zip = !is_pak && is_any_zip_filename(fname);
        if (!is_pak && !is_zip) {
            continue;
        }
        u32 pak_num = 0;
        u8 tier = 2u;
        if (is_pak) {
            tier = parse_pak_archive_number(fname, pak_num) ? 0u : 1u;
        }
        auto verified = verify_contained_regular_file(canon_root, it->path());
        if (!verified.empty()) {
            paks.push_back(CandidatePak{tier, pak_num, to_lower_ascii_vfs(fname), std::move(verified)});
        }
    }

    if (paks.empty()) {
        return nullptr;
    }

    // Index pak0..pakN first, then custom *.pak, then *.zip/*.pk3 packs alphabetically
    // so HD texture packs override base PAK archives cleanly.
    std::sort(paks.begin(), paks.end(), [](const CandidatePak& a, const CandidatePak& b) {
        if (a.tier != b.tier) return a.tier < b.tier;
        if (a.tier == 0u && a.number != b.number) return a.number < b.number;
        return a.lower_name < b.lower_name;
    });

    auto idx = std::make_shared<PakMountIndex>();
    for (const auto& pak : paks) {
        if (pak.tier == 2u) {
            index_single_zip_archive(pak.canonical_file, *idx);
        } else {
            index_single_pak_archive(pak.canonical_file, *idx);
        }
    }
    if (idx->entries.empty() && idx->archive_count == 0u) {
        return nullptr;
    }
    idx->sorted_paths.reserve(idx->entries.size());
    for (const auto& [k, _] : idx->entries) {
        idx->sorted_paths.push_back(k);
    }
    std::sort(idx->sorted_paths.begin(), idx->sorted_paths.end());
    return idx;
}

std::filesystem::path find_case_insensitive_subdir(
    const std::filesystem::path& base,
    std::string_view dir_name
) {
    if (dir_name.empty()) {
        return {};
    }
    std::error_code ec;
    const auto exact = base / dir_name;
    if (std::filesystem::is_directory(exact, ec) && !ec) {
        return exact;
    }
    if (!std::filesystem::is_directory(base, ec) || ec) {
        return {};
    }
    for (std::filesystem::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code st_ec;
        if (!it->is_directory(st_ec) || st_ec) {
            continue;
        }
        if (iequals_ascii_vfs(it->path().filename().string(), dir_name)) {
            return it->path();
        }
    }
    return {};
}

} // namespace

void Vfs::mount_directory(std::filesystem::path host_path, i32 priority) {
    std::error_code ec;
    auto canon_root = std::filesystem::canonical(host_path, ec);
    if (ec || !std::filesystem::is_directory(canon_root, ec) || ec) {
        canon_root.clear();
    }
    auto pak_idx = build_pak_mount_index(canon_root);

    std::unique_lock lock(mutex_);
    mounts_.push_back(MountPoint{
        std::move(host_path),
        priority,
        std::move(canon_root),
        std::move(pak_idx)
    });
    std::stable_sort(mounts_.begin(), mounts_.end(), [](const MountPoint& a, const MountPoint& b) {
        return a.priority > b.priority;
    });
}

bool Vfs::mount_zip(std::filesystem::path zip_path, i32 priority) {
    std::error_code ec;
    const auto sym_st = std::filesystem::symlink_status(zip_path, ec);
    if (ec || std::filesystem::is_symlink(sym_st) || !std::filesystem::is_regular_file(sym_st)) {
        return false;
    }
    const auto canon_zip = std::filesystem::canonical(zip_path, ec);
    if (ec || canon_zip.empty()) {
        return false;
    }

    auto idx = std::make_shared<PakMountIndex>();
    index_single_zip_archive(canon_zip, *idx);
    if (idx->entries.empty()) {
        return false;
    }
    idx->sorted_paths.reserve(idx->entries.size());
    for (const auto& [k, _] : idx->entries) {
        idx->sorted_paths.push_back(k);
    }
    std::sort(idx->sorted_paths.begin(), idx->sorted_paths.end());

    std::unique_lock lock(mutex_);
    mounts_.push_back(MountPoint{
        std::move(zip_path),
        priority,
        {},
        std::move(idx)
    });
    std::stable_sort(mounts_.begin(), mounts_.end(), [](const MountPoint& a, const MountPoint& b) {
        return a.priority > b.priority;
    });
    return true;
}

std::vector<std::filesystem::path> Vfs::mount_goldsrc_search_chain(
    const std::filesystem::path& base_path,
    std::string_view mod_dir,
    std::string_view fallback_dir,
    std::string_view language
) {
    const std::string mod = mod_dir.empty() ? "valve" : std::string(mod_dir);
    const std::string fb  = fallback_dir.empty() ? "valve" : std::string(fallback_dir);
    const std::string lang = to_lower_ascii_vfs(language);

    struct ChainCandidate {
        std::string name;
        i32 priority;
        bool is_primary_write;
    };
    std::vector<ChainCandidate> chain;
    auto push_mod_family = [&](const std::string& stem, i32 base_prio, bool writable_main) {
        chain.push_back({stem + "_downloads", base_prio + 15, false});
        chain.push_back({stem + "_addon",     base_prio + 12, false});
        chain.push_back({stem + "_hd",        base_prio + 9,  false});
        if (!lang.empty() && lang != "english") {
            chain.push_back({stem + "_" + lang, base_prio + 6, false});
        }
        chain.push_back({stem, base_prio, writable_main});
    };

    push_mod_family(mod, 100, true);
    if (!iequals_ascii_vfs(fb, mod)) {
        push_mod_family(fb, 60, false);
    }
    if (!iequals_ascii_vfs(mod, "valve") && !iequals_ascii_vfs(fb, "valve")) {
        push_mod_family("valve", 20, false);
    }
    chain.push_back({"platform", 5, false});

    std::vector<std::filesystem::path> mounted_dirs;
    std::unordered_set<std::string> seen_canon;
    for (const auto& item : chain) {
        const auto found = find_case_insensitive_subdir(base_path, item.name);
        if (found.empty()) {
            continue;
        }
        std::error_code ec;
        const auto canon = std::filesystem::canonical(found, ec);
        if (ec || canon.empty()) {
            continue;
        }
        if (!seen_canon.insert(canon.string()).second) {
            continue;
        }
        mount_directory(found, item.priority);
        if (item.is_primary_write) {
            set_write_directory(found);
        }
        mounted_dirs.push_back(found);
    }
    return mounted_dirs;
}

void Vfs::clear_mounts() {
    std::unique_lock lock(mutex_);
    mounts_.clear();
    write_root_.clear();
    canonical_write_root_.clear();
}

void Vfs::set_write_directory(std::filesystem::path host_path) {
    std::error_code ec;
    std::filesystem::create_directories(host_path, ec);
    auto canon = std::filesystem::canonical(host_path, ec);
    if (ec || !std::filesystem::is_directory(canon, ec) || ec) {
        canon.clear();
    }
    std::unique_lock lock(mutex_);
    write_root_ = std::move(host_path);
    canonical_write_root_ = std::move(canon);
}

std::filesystem::path Vfs::write_directory() const {
    std::shared_lock lock(mutex_);
    return canonical_write_root_.empty() ? write_root_ : canonical_write_root_;
}

Result<bool> Vfs::write_file(std::string_view virtual_path, std::span<const u8> data) {
    std::filesystem::path rel;
    std::vector<std::string> parts;
    if (!normalize_virtual_path(virtual_path, rel, parts)) {
        return Error{"Invalid virtual write path"};
    }
    if (static_cast<std::uintmax_t>(data.size()) > kMaxVfsFileSize) {
        return Error{"Write payload exceeds maximum VFS file size"};
    }

    std::filesystem::path canon_root;
    {
        std::shared_lock lock(mutex_);
        canon_root = canonical_write_root_;
    }
    if (canon_root.empty()) {
        return Error{"VFS has no configured writable directory"};
    }

    // Walk and create intermediate directories while rejecting any symlink component.
    std::error_code ec;
    std::filesystem::path current = canon_root;
    for (std::size_t i = 0; i + 1u < parts.size(); ++i) {
        current /= parts[i];
        const auto st = std::filesystem::symlink_status(current, ec);
        if (!ec) {
            if (std::filesystem::is_symlink(st) || !std::filesystem::is_directory(st)) {
                return Error{"Refusing to traverse non-directory or symlink in VFS write"};
            }
        } else {
            ec.clear();
            if (!std::filesystem::create_directory(current, ec) && ec) {
                return Error{"Failed creating VFS subdirectory: " + current.string()};
            }
        }
    }

    const auto canon_parent = std::filesystem::canonical(current, ec);
    if (ec || !is_contained_under_root(canon_root, canon_parent, /*allow_equal=*/true)) {
        return Error{"VFS write target parent escaped writable root"};
    }

    const std::filesystem::path target_file = canon_parent / parts.back();
    const auto target_st = std::filesystem::symlink_status(target_file, ec);
    if (!ec && std::filesystem::is_symlink(target_st)) {
        return Error{"Refusing to overwrite symlink in VFS write"};
    }

    std::ofstream out(target_file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return Error{"Failed opening file for write: " + target_file.string()};
    }
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out) {
            return Error{"Failed writing bytes to: " + target_file.string()};
        }
    }
    return true;
}

void Vfs::register_memory_file(std::string_view virtual_path, std::vector<u8> bytes) {
    std::filesystem::path rel;
    std::vector<std::string> parts;
    if (!normalize_virtual_path(virtual_path, rel, parts)) {
        return;
    }
    const std::string key = join_normalized_key(parts);
    std::unique_lock lock(mutex_);
    memory_files_[key] = std::move(bytes);
}

void Vfs::unregister_memory_file(std::string_view virtual_path) {
    std::filesystem::path rel;
    std::vector<std::string> parts;
    if (!normalize_virtual_path(virtual_path, rel, parts)) {
        return;
    }
    const std::string key = join_normalized_key(parts);
    std::unique_lock lock(mutex_);
    memory_files_.erase(key);
}

void Vfs::clear_memory_files() {
    std::unique_lock lock(mutex_);
    memory_files_.clear();
}

std::size_t Vfs::mount_count() const {
    std::shared_lock lock(mutex_);
    return mounts_.size();
}

std::size_t Vfs::pak_archive_count() const {
    std::shared_lock lock(mutex_);
    std::size_t total = 0u;
    for (const auto& m : mounts_) {
        if (m.pak_index) {
            total += m.pak_index->archive_count;
        }
    }
    return total;
}

std::optional<std::filesystem::path> Vfs::resolve_host_path(std::string_view virtual_path) const {
    std::filesystem::path rel;
    std::vector<std::string> parts;
    if (!normalize_virtual_path(virtual_path, rel, parts)) {
        return std::nullopt;
    }

    std::vector<MountPoint> mounts_snapshot;
    {
        std::shared_lock lock(mutex_);
        mounts_snapshot = mounts_;
    }

    for (const auto& mount : mounts_snapshot) {
        const auto candidate = resolve_host_file(mount, parts);
        if (!candidate.empty()) {
            return candidate;
        }
    }
    return std::nullopt;
}

bool Vfs::exists(std::string_view virtual_path) const {
    std::filesystem::path rel;
    std::vector<std::string> parts;
    if (!normalize_virtual_path(virtual_path, rel, parts)) {
        return false;
    }
    const std::string key = join_normalized_key(parts);

    std::vector<MountPoint> mounts_snapshot;
    {
        std::shared_lock lock(mutex_);
        if (memory_files_.find(key) != memory_files_.end()) {
            return true;
        }
        mounts_snapshot = mounts_;
    }

    for (const auto& mount : mounts_snapshot) {
        if (!resolve_host_file(mount, parts).empty()) {
            return true;
        }
        if (mount.pak_index && mount.pak_index->entries.find(key) != mount.pak_index->entries.end()) {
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
    const std::string key = join_normalized_key(parts);

    std::vector<MountPoint> mounts_snapshot;
    {
        std::shared_lock lock(mutex_);
        if (const auto mit = memory_files_.find(key); mit != memory_files_.end()) {
            return mit->second;
        }
        mounts_snapshot = mounts_;
    }

    for (const auto& mount : mounts_snapshot) {
        const auto candidate = resolve_host_file(mount, parts);
        if (!candidate.empty()) {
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
                    if (errno == EINTR) continue;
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
            return read_host_slice(candidate, 0u, static_cast<u32>(file_sz));
#endif
        }

        if (mount.pak_index) {
            if (const auto pit = mount.pak_index->entries.find(key);
                pit != mount.pak_index->entries.end()) {
                if (pit->second.is_zip) {
                    zip_detail::ZipEntryMeta meta{};
                    meta.local_header_offset = pit->second.offset;
                    meta.compressed_size = pit->second.size;
                    meta.uncompressed_size = pit->second.uncompressed_size;
                    meta.compression_method = pit->second.compression_method;
                    return zip_detail::read_zip_archive_entry(
                        pit->second.pak_host_path,
                        meta,
                        static_cast<u64>(kMaxVfsFileSize)
                    );
                }
                return read_host_slice(pit->second.pak_host_path, pit->second.offset, pit->second.size);
            }
        }
    }

    return Error{"File not found in VFS: " + std::string(virtual_path)};
}

std::vector<std::string> Vfs::list_files(
    std::string_view virtual_dir,
    std::string_view extension_filter,
    bool recursive
) const {
    std::string dir_prefix;
    std::vector<std::string> dir_parts;
    std::string trimmed_dir(virtual_dir);
    while (!trimmed_dir.empty() && (trimmed_dir.back() == '/' || trimmed_dir.back() == '\\')) {
        trimmed_dir.pop_back();
    }
    while (!trimmed_dir.empty() && (trimmed_dir.front() == '/' || trimmed_dir.front() == '\\')) {
        trimmed_dir.erase(trimmed_dir.begin());
    }
    if (!trimmed_dir.empty()) {
        std::filesystem::path rel;
        if (!normalize_virtual_path(trimmed_dir, rel, dir_parts)) {
            return {};
        }
        dir_prefix = join_normalized_key(dir_parts) + "/";
    }

    std::string ext = to_lower_ascii_vfs(extension_filter);
    if (!ext.empty() && ext.front() != '.') {
        ext.insert(ext.begin(), '.');
    }

    std::vector<MountPoint> mounts_snapshot;
    std::vector<std::string> mem_keys;
    {
        std::shared_lock lock(mutex_);
        mounts_snapshot = mounts_;
        mem_keys.reserve(memory_files_.size());
        for (const auto& [k, _] : memory_files_) {
            mem_keys.push_back(k);
        }
    }

    std::unordered_set<std::string> seen;
    std::vector<std::string> results;

    auto try_accept = [&](const std::string& norm_path) {
        if (!dir_prefix.empty()) {
            if (!norm_path.starts_with(dir_prefix)) return;
            const std::string_view rest(norm_path.data() + dir_prefix.size(), norm_path.size() - dir_prefix.size());
            if (rest.empty()) return;
            if (!recursive && rest.find('/') != std::string_view::npos) return;
        } else if (!recursive && norm_path.find('/') != std::string_view::npos) {
            return;
        }
        if (!ext.empty() && !norm_path.ends_with(ext)) {
            return;
        }
        if (seen.insert(norm_path).second) {
            results.push_back(norm_path);
        }
    };

    for (const auto& mk : mem_keys) {
        try_accept(mk);
    }

    for (const auto& mount : mounts_snapshot) {
        if (!mount.canonical_root.empty()) {
            std::filesystem::path target_dir = mount.canonical_root;
            bool dir_ok = true;
            std::error_code ec;
            for (const auto& part : dir_parts) {
                bool matched = false;
                for (std::filesystem::directory_iterator dit(target_dir, ec), dend;
                     !ec && dit != dend; dit.increment(ec)) {
                    std::error_code st_ec;
                    const auto sym_st = std::filesystem::symlink_status(dit->path(), st_ec);
                    if (st_ec || std::filesystem::is_symlink(sym_st) || !std::filesystem::is_directory(sym_st)) {
                        continue;
                    }
                    if (iequals_ascii_vfs(dit->path().filename().string(), part)) {
                        target_dir = dit->path();
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    dir_ok = false;
                    break;
                }
            }

            if (dir_ok) {
                auto visit_host_entry = [&](const std::filesystem::path& p) {
                    std::error_code st_ec;
                    const auto sym_st = std::filesystem::symlink_status(p, st_ec);
                    if (st_ec || std::filesystem::is_symlink(sym_st) || !std::filesystem::is_regular_file(sym_st)) {
                        return;
                    }
                    if (verify_contained_regular_file(mount.canonical_root, p).empty()) {
                        return;
                    }
                    std::error_code rel_ec;
                    const auto rel_p = std::filesystem::relative(p, mount.canonical_root, rel_ec);
                    if (rel_ec) return;
                    std::filesystem::path dummy_rel;
                    std::vector<std::string> p_parts;
                    if (normalize_virtual_path(rel_p.generic_string(), dummy_rel, p_parts)) {
                        const std::string key = join_normalized_key(p_parts);
                        if (p_parts.size() == 1u && (is_any_pak_filename(p_parts[0]) || is_any_zip_filename(p_parts[0]))) {
                            return;
                        }
                        try_accept(key);
                    }
                };

                if (recursive) {
                    std::filesystem::recursive_directory_iterator rit(target_dir, ec), rend;
                    for (; !ec && rit != rend; rit.increment(ec)) {
                        std::error_code sym_ec;
                        if (std::filesystem::is_symlink(std::filesystem::symlink_status(rit->path(), sym_ec))) {
                            rit.disable_recursion_pending();
                            continue;
                        }
                        visit_host_entry(rit->path());
                    }
                } else {
                    std::filesystem::directory_iterator dit(target_dir, ec), dend;
                    for (; !ec && dit != dend; dit.increment(ec)) {
                        visit_host_entry(dit->path());
                    }
                }
            }
        }

        if (mount.pak_index) {
            const auto& sp = mount.pak_index->sorted_paths;
            auto it = dir_prefix.empty()
                ? sp.begin()
                : std::lower_bound(sp.begin(), sp.end(), dir_prefix);
            for (; it != sp.end(); ++it) {
                if (!dir_prefix.empty() && !it->starts_with(dir_prefix)) {
                    break;
                }
                try_accept(*it);
            }
        }
    }

    std::sort(results.begin(), results.end());
    return results;
}

} // namespace gsr::core

#pragma once

#include "gsr/core/types.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::core {

struct PakEntryRef {
    std::filesystem::path pak_host_path;
    u64 offset = 0;            // Raw byte offset in PAK, or local file header offset in ZIP
    u32 size = 0;              // Raw byte size (PAK) or compressed size (ZIP)
    u32 uncompressed_size = 0; // Uncompressed byte size (ZIP)
    u16 compression_method = 0;// 0 = stored/raw, 8 = RFC 1951 Deflate
    bool is_zip = false;
};

struct PakMountIndex {
    std::unordered_map<std::string, PakEntryRef> entries;
    std::vector<std::string> sorted_paths;
    u32 archive_count = 0;
};

struct MountPoint {
    std::filesystem::path host_path;
    i32 priority = 0; // Higher priority overrides lower (e.g. mod_downloads > mod_hd > mod > valve > platform)
    std::filesystem::path canonical_root;
    std::shared_ptr<const PakMountIndex> pak_index;
};

class Vfs {
public:
    void mount_directory(std::filesystem::path host_path, i32 priority = 0);
    void mount_dir(std::filesystem::path host_path, i32 priority = 0) {
        mount_directory(std::move(host_path), priority);
    }
    // Mounts a standalone .zip / .pk3 archive pack (Store + RFC 1951 Deflate, including ZIP64).
    bool mount_zip(std::filesystem::path zip_path, i32 priority = 150);

    // Mounts the full Steam/GoldSrc directory search chain under `base_path`:
    //   <mod>_downloads > <mod>_addon > <mod>_hd > <mod>_<lang> > <mod> >
    //   <fallback>_addon > <fallback>_hd > <fallback>_<lang> > <fallback> >
    //   valve_hd > valve > platform
    // Also configures `<base_path>/<mod>` as the default writable directory if it exists.
    // Returns the list of existing host directories mounted in descending priority order.
    std::vector<std::filesystem::path> mount_goldsrc_search_chain(
        const std::filesystem::path& base_path,
        std::string_view mod_dir,
        std::string_view fallback_dir = "valve",
        std::string_view language = {}
    );

    void clear_mounts();

    // Writable directory layer (e.g., active mod directory for config.cfg / saves / downloads).
    void set_write_directory(std::filesystem::path host_path);
    [[nodiscard]] std::filesystem::path write_directory() const;
    [[nodiscard]] Result<bool> write_file(std::string_view virtual_path, std::span<const u8> data);

    // High-priority in-memory virtual mount layer (used by Android SAF & unit tests).
    void register_memory_file(std::string_view virtual_path, std::vector<u8> bytes);
    void unregister_memory_file(std::string_view virtual_path);
    void clear_memory_files();

    [[nodiscard]] bool exists(std::string_view virtual_path) const;
    [[nodiscard]] std::optional<std::filesystem::path> resolve_host_path(std::string_view virtual_path) const;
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
    std::unordered_map<std::string, std::vector<u8>> memory_files_;
    std::filesystem::path write_root_;
    std::filesystem::path canonical_write_root_;
};

} // namespace gsr::core

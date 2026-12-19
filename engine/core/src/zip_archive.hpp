#pragma once

#include "gsr/core/types.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace gsr::core::zip_detail {

struct ZipEntryMeta {
    u64 local_header_offset = 0u;
    u64 compressed_size = 0u;
    u64 uncompressed_size = 0u;
    u16 compression_method = 0u; // 0 = Stored, 8 = Deflate
};

// Clean-room RFC 1951 raw Deflate decompressor (zero external dependencies, strict OOM bounds).
[[nodiscard]] Result<std::vector<u8>> inflate_raw_deflate(
    std::span<const u8> compressed,
    std::size_t expected_uncompressed_size,
    std::size_t max_output_bytes
);

// Indexes a .zip / .pk3 archive (including ZIP64) and invokes `on_entry(raw_name, meta)` for each
// readable regular file entry (methods 0 and 8, non-encrypted).
[[nodiscard]] bool index_zip_archive_file(
    const std::filesystem::path& zip_path,
    u64 max_entry_bytes,
    const std::function<void(std::string_view raw_name, const ZipEntryMeta& meta)>& on_entry
);

// Reads and decompresses a single previously indexed entry from a .zip / .pk3 archive.
[[nodiscard]] Result<std::vector<u8>> read_zip_archive_entry(
    const std::filesystem::path& zip_path,
    const ZipEntryMeta& meta,
    u64 max_entry_bytes
);

} // namespace gsr::core::zip_detail

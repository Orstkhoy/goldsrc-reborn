#include "gsr/formats/bsp30.hpp"

#include <algorithm>
#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kBspFaceDiskSize = 20;  // GoldSrc dface_t is 20 bytes
constexpr std::size_t kBspModelDiskSize = 64; // GoldSrc dmodel_t is 64 bytes

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

} // namespace

Result<BspHeader> parse_bsp30_header(std::span<const u8> bytes) {
    constexpr std::size_t kHeaderSize = sizeof(i32) + kBspLumpCount * sizeof(i32) * 2;
    if (bytes.size() < kHeaderSize) {
        return Error{"BSP buffer is too small to contain a valid GoldSrc header"};
    }

    BspHeader header{};
    header.version = read_le<i32>(bytes.data());
    if (header.version != kBspVersionGoldSrc) {
        return Error{"Unsupported BSP version (expected 30 for GoldSrc)"};
    }

    std::size_t cursor = sizeof(i32);
    for (std::size_t i = 0; i < kBspLumpCount; ++i) {
        const i32 offset = read_le<i32>(bytes.data() + cursor);
        const i32 length = read_le<i32>(bytes.data() + cursor + sizeof(i32));
        cursor += sizeof(i32) * 2;

        if (offset < 0 || length < 0) {
            return Error{"BSP lump entry has negative offset or length"};
        }

        const auto uoffset = static_cast<std::size_t>(offset);
        const auto ulength = static_cast<std::size_t>(length);
        if (uoffset > bytes.size() || ulength > (bytes.size() - uoffset)) {
            return Error{"BSP lump entry exceeds file bounds"};
        }

        header.lumps[i] = BspLumpDirEntry{offset, length};
    }

    return header;
}

Result<BspSummary> inspect_bsp30(std::span<const u8> bytes) {
    auto header_res = parse_bsp30_header(bytes);
    if (!header_res) {
        return header_res.error();
    }

    const BspHeader& h = header_res.value();
    const auto& verts = h.lumps[static_cast<std::size_t>(BspLumpType::Vertices)];
    const auto& faces = h.lumps[static_cast<std::size_t>(BspLumpType::Faces)];
    const auto& models = h.lumps[static_cast<std::size_t>(BspLumpType::Models)];
    const auto& ents = h.lumps[static_cast<std::size_t>(BspLumpType::Entities)];

    BspSummary summary{};
    summary.version = h.version;
    summary.vertex_count = static_cast<u32>(static_cast<std::size_t>(verts.length) / sizeof(BspVertex));
    summary.face_count = static_cast<u32>(static_cast<std::size_t>(faces.length) / kBspFaceDiskSize);
    summary.model_count = static_cast<u32>(static_cast<std::size_t>(models.length) / kBspModelDiskSize);

    if (ents.length > 0) {
        const std::size_t preview_len = std::min<std::size_t>(static_cast<std::size_t>(ents.length), 128);
        const char* start = reinterpret_cast<const char*>(bytes.data() + ents.offset);
        summary.entity_text_preview.assign(start, preview_len);
    }

    return summary;
}

} // namespace gsr::formats

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Shared fixed PF envelope, independent of versioned chunk schema JSON.
namespace castlemist::pfwire {
inline constexpr uint16_t signature = 0x4650;
inline constexpr uint16_t pointer64_flag = 0x0004;
inline constexpr size_t header_min = 12;
inline constexpr size_t chunk_header_min = 12;

struct Header {
    uint16_t flags = 0, unknown04 = 0, header_size = 0;
    uint32_t type = 0;
    int pointer_size() const noexcept { return (flags & pointer64_flag) ? 8 : 4; }
};
struct Chunk {
    uint32_t type = 0, next_chunk_offset = 0;
    uint16_t version = 0, header_size = 0;
    uint32_t descriptor_offset = 0;
    bool has_descriptor_field = false;
    size_t offset = 0, root = 0, end = 0;
    size_t payload_size() const noexcept { return end - root; }
};
inline uint16_t u16(std::span<const uint8_t> b, size_t p) noexcept {
    return uint16_t(b[p] | (uint16_t(b[p + 1]) << 8));
}
inline uint32_t u32(std::span<const uint8_t> b, size_t p) noexcept {
    return uint32_t(u16(b, p)) | (uint32_t(u16(b, p + 2)) << 16);
}
inline bool read_header(std::span<const uint8_t> b, Header& out) noexcept {
    if (b.size() < header_min || u16(b, 0) != signature) return false;
    Header h{u16(b, 2), u16(b, 4), u16(b, 6), u32(b, 8)};
    if (h.header_size < header_min || h.header_size > b.size()) return false;
    out = h;
    return true;
}
// nextChunkOffset is relative to +8, while headerSize is relative to +0.
// A descriptor offset word exists only when the header is longer than 12.
// Reject 13..15 rather than read an incomplete descriptor word.
inline bool read_chunk(std::span<const uint8_t> b, size_t pos, Chunk& out) noexcept {
    if (pos > b.size() || b.size() - pos < chunk_header_min) return false;
    Chunk c;
    c.type = u32(b, pos);
    c.next_chunk_offset = u32(b, pos + 4);
    c.version = u16(b, pos + 8);
    c.header_size = u16(b, pos + 10);
    if (c.next_chunk_offset > b.size() - pos - 8 ||
        c.header_size < chunk_header_min ||
        (c.header_size > 12 && c.header_size < 16) ||
        c.header_size > uint64_t(c.next_chunk_offset) + 8) return false;
    c.offset = pos;
    c.root = pos + c.header_size;
    c.end = pos + 8 + c.next_chunk_offset;
    c.has_descriptor_field = c.header_size > 12;
    if (c.has_descriptor_field) c.descriptor_offset = u32(b, pos + 12);
    out = c;
    return true;
}
} // namespace castlemist::pfwire

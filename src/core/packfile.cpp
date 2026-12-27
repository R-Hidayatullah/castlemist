/// @file
/// @brief Implementation of the packfile traversal helpers.

#include "castlemist/core/packfile.h"

#include "castlemist/native/packfile_wire.hpp"

#include <cstdio>
#include <cstring>

namespace castlemist::core {

std::wstring PackfileReader::wstring(size_t offset, size_t max_chars) const {
    size_t at = deref(offset);
    if (!at) return {};
    std::wstring s;
    for (size_t p = at; bytes_.has(p, 2) && s.size() < max_chars; p += 2) {
        wchar_t ch = static_cast<wchar_t>(bytes_.u16(p));
        if (!ch) break;
        s.push_back(ch);
    }
    return s;
}

uint32_t PackfileReader::fileref(size_t offset) const noexcept {
    size_t at = deref(offset);
    if (!at || !bytes_.has(at, 4)) return 0;
    return decode_fileref(bytes_.u16(at), bytes_.u16(at + 2));
}

bool is_packfile(const std::vector<uint8_t>& blob) noexcept {
    return blob.size() >= 12 && blob[0] == 'P' && blob[1] == 'F';
}

bool is_packfile(const std::vector<uint8_t>& blob, const char* container) noexcept {
    return is_packfile(blob) && std::memcmp(blob.data() + 8, container, 4) == 0;
}

bool read_header(const std::vector<uint8_t>& blob, PackfileHeader& out) noexcept {
    pfwire::Header h;
    if (!pfwire::read_header(blob, h)) return false;
    out.version = h.flags;
    out.unknown04 = h.unknown04;
    out.header_size = h.header_size;
    std::memcpy(out.container, blob.data() + 8, 4);
    out.container[4] = '\0';
    out.pointer_size = h.pointer_size();
    return true;
}

std::vector<PackfileChunk> chunks(const std::vector<uint8_t>& blob, size_t max_chunks) {
    std::vector<PackfileChunk> out;
    PackfileHeader h;
    if (!read_header(blob, h)) return out;

    size_t pos = h.header_size;
    // The limit counts examined chunks, including empty ones, so a malicious
    // file cannot bypass it using a long sequence of discarded chunks.
    for (size_t visited = 0; visited < max_chunks; ++visited) {
        pfwire::Chunk wire;
        if (!pfwire::read_chunk(blob, pos, wire)) break;
        pos = wire.end;
        if (!wire.payload_size()) continue; // retail Packfile_Init discards these
        PackfileChunk c;
        std::memcpy(c.name, blob.data() + wire.offset, 4);
        c.size = wire.next_chunk_offset;
        c.version = wire.version;
        c.offset = wire.offset;
        c.root = wire.root;
        c.end = wire.end;
        c.header_size = wire.header_size;
        c.descriptor_offset = wire.descriptor_offset;
        c.has_descriptor_field = wire.has_descriptor_field;
        out.push_back(c);
    }
    return out;
}

bool has_chunk(const std::vector<uint8_t>& blob, const char* name) {
    for (const PackfileChunk& c : chunks(blob)) {
        if (std::memcmp(c.name, name, 4) == 0) return true;
    }
    return false;
}

bool open_chunk(const std::vector<uint8_t>& blob, const char* name,
                PackfileReader& out, size_t& root_out) {
    PackfileHeader h;
    if (!read_header(blob, h)) return false;
    for (const PackfileChunk& c : chunks(blob)) {
        if (std::memcmp(c.name, name, 4) == 0) {
            out = PackfileReader(blob, h.pointer_size);
            root_out = c.root;
            return true;
        }
    }
    return false;
}

std::wstring chunk_listing(const std::vector<uint8_t>& blob) {
    std::wstring s;
    for (const PackfileChunk& c : chunks(blob)) {
        wchar_t line[96];
        swprintf(line, 96, L"  %hs  v%u  (%u bytes)\r\n", c.name, c.version, c.size);
        s += line;
    }
    return s;
}

const wchar_t* language_name(uint32_t language) noexcept {
    switch (language) { // GW2 GameLanguage enum
    case 0: return L"English";
    case 1: return L"Korean";
    case 2: return L"French";
    case 3: return L"German";
    case 4: return L"Spanish";
    case 5: return L"Chinese";
    default: return L"?";
    }
}

} // namespace castlemist::core

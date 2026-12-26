/// @file
/// @brief Font, SWF and Chromium formats. Reference: webfussel/gw2rustbrowser
/// (gw2dat filetype.rs and formats/{truetype,media,web}.rs).
#include "castlemist/core/web_asset.h"
#include "castlemist/core/bytes.h"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace castlemist::core {
namespace {

const char* eot_font(Bytes b, std::wstring* preview) {
    const size_t size = b.u32(0), payload = b.u32(4);
    if (size < 96 || size > b.size() || !payload || payload > size - 96) return nullptr;
    const size_t header = size - payload;
    size_t pos = 80;
    std::wstring names;
    for (auto label : {L"Family", L"Style", L"Version", L"Full name"}) {
        if (pos + 4 > header) return nullptr;
        size_t length = b.u16(pos + 2);
        pos += 4;
        if (length % 2 || length > header - pos) return nullptr;
        if (preview) {
            names += L"\r\n";
            names += label;
            names += L": ";
            for (size_t i = 0; i < length && b.u16(pos + i); i += 2)
                names += wchar_t(b.u16(pos + i));
        }
        pos += length;
    }
    if (preview) {
        *preview = L"Embedded OpenType (EOT)" + names + L"\r\nFont bytes: " + std::to_wstring(payload);
        if (b.u32(12) & 4) *preview += L"\r\nCompression: MicroType Express";
    }
    return "eot";
}

const char* resource_pack(Bytes b, std::wstring* preview) {
    const bool v5 = b.u32(0) == 5;
    const size_t table = v5 ? 12 : 9;
    const size_t count = v5 ? b.u16(8) : b.u32(4);
    const size_t aliases = v5 ? b.u16(10) : 0;
    const auto encoding = v5 ? b.u32(4) : b.u8(8);
    if (encoding > 2 || !count || count > 65536) return nullptr;
    const size_t alias_base = table + 6 * (count + 1);
    const size_t first = alias_base + 4 * aliases;
    if (first > b.size() || b.u32(table + 2) != first) return nullptr;
    std::wostringstream out;
    if (preview) {
        constexpr const wchar_t* encodings[] = {L"binary", L"UTF-8", L"UTF-16"};
        out << L"Chromium resource pack (PAK) v" << b.u32(0) << L"    " << encodings[encoding]
            << L"\r\nResources: " << count << L"    Aliases: " << aliases << L"\r\n\r\nID\tOffset\tBytes\r\n";
    }
    for (size_t i = 0; i < count; ++i) {
        const size_t row = table + 6 * i;
        const size_t pos = b.u32(row + 2), end = b.u32(row + 8);
        if (pos > end || end > b.size()) return nullptr;
        if (preview) {
            out << b.u16(row) << L'\t' << pos << L'\t' << (end - pos);
            Bytes value(b.data() + pos, end - pos);
            if (value.match(0, "\x1f\x8b", 2)) out << L"  gzip";
            else if (value.match(0, "\x1e\x9b", 2)) out << L"  Brotli";
            else if (value.magic("\x89PNG")) out << L"  PNG";
            else if (value.magic("RIFF") && value.match(8, "WEBP", 4)) out << L"  WebP";
            else if (value.magic("wOFF") || value.magic("wOF2")) out << L"  Font";
            out << L"\r\n";
        }
    }
    for (size_t i = 0; i < aliases; ++i) {
        const size_t row = alias_base + 4 * i;
        const size_t index = b.u16(row + 2);
        if (index >= count) return nullptr;
        if (preview) out << b.u16(row) << L"\talias of " << b.u16(table + index * 6) << L"\r\n";
    }
    if (preview) *preview = std::move(out).str();
    return "pak";
}

const char* icu_package(Bytes b, std::wstring* preview) {
    const size_t header = b.u16(0);
    if (b.u8(8) || header < 24 || !b.has(header, 4)) return nullptr;
    Bytes body(b.data() + header, b.size() - header);
    const size_t count = body.u32(0);
    if (!count || count > 65536 || !body.has(4, count * 8)) return nullptr;
    const size_t first = body.u32(8);
    if (first < 4 + count * 8 || first > body.size()) return nullptr;
    std::wostringstream out;
    if (preview) {
        out << L"ICU common data (CmnD)";
        for (size_t pos : {16, 20}) {
            out << (pos == 16 ? L"\r\nFormat version: " : L"\r\nData version: ");
            for (size_t j = 0; j < 4; ++j) out << (j ? L"." : L"") << unsigned(b.u8(pos + j));
        }
        out << L"\r\nEntries: " << count << L"\r\n\r\nBytes\tName\r\n";
    }
    for (size_t i = 0; i < count; ++i) {
        const size_t name = body.u32(4 + 8 * i), pos = body.u32(8 + 8 * i);
        const size_t end = i + 1 == count ? body.size() : body.u32(16 + 8 * i);
        if (name < 4 + count * 8 || name >= first || pos > end || end > body.size()) return nullptr;
        const auto p = body.data() + name;
        const auto limit = p + std::min<size_t>(first - name, 512);
        const auto nul = std::find(p, limit, 0);
        if (nul == p || nul == limit) return nullptr;
        if (preview && i < 4096) out << end - pos << L'\t' << std::wstring(p, nul) << L"\r\n";
    }
    if (preview) {
        if (count > 4096) out << L"Showing first 4096 entries.\r\n";
        *preview = std::move(out).str();
    }
    return "icu";
}

const char* snapshot(Bytes b, std::wstring* preview) {
    size_t pos = 12;
    for (int i = 0; i < 4; ++i) {
        const size_t start = pos;
        while (pos < 76 && b.u8(pos) >= '0' && b.u8(pos) <= '9') ++pos;
        if (start == pos || pos == 76 || b.u8(pos) != (i == 3 ? 0 : '.')) return nullptr;
        ++pos;
    }
    if (preview) {
        std::wostringstream out;
        out << L"V8 startup snapshot\r\nVersion: " << std::wstring(b.data() + 12, b.data() + pos - 1)
            << L"\r\nContexts: " << b.u32(0) << L"\r\nRehashable: " << (b.u32(4) ? L"yes" : L"no")
            << L"\r\nChecksum: 0x" << std::hex << b.u32(8);
        *preview = out.str();
    }
    return "v8";
}

} // namespace

const char* inspect_web_asset(std::span<const uint8_t> d, std::wstring* preview) {
    if (d.size() < 8) return nullptr;
    const Bytes b(d.data(), d.size());
    if (b.match(34, "LP", 2) && (b.u32(8) == 0x10000 || b.u32(8) == 0x20001 || b.u32(8) == 0x20002))
        return eot_font(b, preview);
    if (b.match(2, "\xda\x27", 2) && b.match(12, "CmnD", 4)) return icu_package(b, preview);
    if (b.u32(0) == 4 || b.u32(0) == 5)
        if (auto type = resource_pack(b, preview)) return type;
    if (b.u32(0) < 64 && b.u32(4) <= 1 && d.size() >= 76) return snapshot(b, preview);
    if (d[1] == 'W' && d[2] == 'S' && d[3] != 0) {
        const wchar_t* compression = d[0] == 'F' ? L"none" : d[0] == 'C' ? L"zlib" :
                                     d[0] == 'Z' ? L"LZMA" : nullptr;
        const uint32_t length = d[4] | (d[5] << 8) | (d[6] << 16) | (uint32_t(d[7]) << 24);
        if (!compression || length < 8 || (d[0] == 'F' && length > d.size())) return nullptr;
        if (preview) {
            *preview = L"Flash movie (SWF)\r\nVersion: " + std::to_wstring(d[3]) +
                       L"\r\nCompression: " + compression +
                       L"\r\nUncompressed bytes: " + std::to_wstring(length);
        }
        return "swf";
    }

    const bool woff = std::memcmp(d.data(), "wOFF", 4) == 0;
    if (!woff && std::memcmp(d.data(), "\0\1\0\0", 4) && std::memcmp(d.data(), "true", 4))
        return nullptr;
    const size_t header = woff ? 44 : 12;
    const size_t stride = woff ? 20 : 16;
    if (d.size() < header) return nullptr;
    auto be16 = [&](size_t i) -> uint16_t { return (d[i] << 8) | d[i + 1]; };
    auto be32 = [&](size_t i) { return (uint32_t(be16(i)) << 16) | be16(i + 2); };
    const size_t count = be16(woff ? 12 : 4);
    const size_t end = header + count * stride;
    const size_t size = woff ? be32(8) : d.size();
    if (!count || end > size || size > d.size()) return nullptr;

    // The TrueType signature is common in unrelated binary data. Check every
    // directory entry before accepting it, without inflating any WOFF tables.
    std::wstring tables;
    for (size_t i = header; i < end; i += stride) {
        const size_t offset = be32(i + (woff ? 4 : 8));
        const size_t length = be32(i + (woff ? 8 : 12));
        if (offset < end || offset > size || length > size - offset) return nullptr;
        for (uint8_t ch : d.subspan(i, 4))
            if (ch < 32 || ch > 126) return nullptr;
        if (preview) {
            tables += L"\r\n";
            tables.append(d.data() + i, d.data() + i + 4);
            tables += L"    " + std::to_wstring(length) + L" bytes";
        }
    }
    if (preview) {
        *preview = woff ? L"Web Open Font Format (WOFF)" : L"TrueType font (TTF)";
        *preview += L"\r\nTables: " + std::to_wstring(count) + tables;
    }
    return woff ? "woff" : "ttf";
}

} // namespace castlemist::core

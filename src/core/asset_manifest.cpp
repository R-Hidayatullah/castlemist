#include "castlemist/core/asset_manifest.h"
#include "castlemist/core/packfile.h"
#include "castlemist/native/packfile_wire.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <unordered_set>

namespace castlemist::core {
AssetManifest parse_manifest(const std::vector<uint8_t>& bytes) {
    PackfileHeader header;
    if (!is_packfile(bytes, "ARMF") || !read_header(bytes, header))
        throw std::runtime_error("Expected an ARMF packfile");
    auto parts = chunks(bytes);
    if (parts.size() != 1 || !pfwire::is_single_payload_chunk(bytes, pfwire::u32(bytes, parts[0].offset)))
        throw std::runtime_error("Invalid manifest chunk framing");
    const auto& part = parts[0];
    AssetManifest result;
    result.directory = !std::memcmp(part.name, "ARMF", 4) && part.version == 1;
    if (!result.directory && (std::memcmp(part.name, "MFST", 4) || part.version != 6))
        throw std::runtime_error("Expected ARMF v1 or MFST v6");
    const PackfileReader r(bytes, header.pointer_size);
    const size_t width = r.array_ptr_size(), root = part.root;
    const size_t minimum = result.directory ? 4 + 2 * width : 12 + 4 * width;
    if (part.payload_size() < minimum) throw std::runtime_error("Truncated manifest header");
    auto array = [&](size_t field, size_t stride, size_t& first) {
        const auto count = r.array(field, first);
        if (count != r.u32(field) || (count && (first < root + minimum || first >= part.end ||
                                               count > (part.end - first) / stride)))
            throw std::runtime_error("Invalid manifest array");
        return count;
    };
    result.build = r.u32(root);
    size_t at;
    if (result.directory) {
        const size_t stride = 16 + r.pointer_size();
        auto count = array(root + 4, stride, at);
        for (uint32_t i = 0; i < count; ++i, at += stride) {
            const auto name_at = r.deref(at + 16);
            if (name_at < root + minimum || name_at >= part.end)
                throw std::runtime_error("Invalid manifest name");
            auto name = r.wstring(at + 16, std::min<size_t>(8000, (part.end - name_at) / 2));
            const auto end = name_at + 2 * name.size();
            if (name.empty() || end + 2 > part.end || r.u16(end))
                throw std::runtime_error("Empty or unterminated manifest name");
            result.groups.push_back({r.u32(at), r.u32(at + 4), r.u32(at + 8), r.u32(at + 12), std::move(name)});
        }
        count = array(root + 4 + width, 16, at);
        for (uint32_t i = 0; i < count; ++i, at += 16)
            result.extras.push_back({r.u32(at), r.u32(at + 4), r.u32(at + 8), r.u32(at + 12)});
        return result;
    }

    result.total_size = r.bytes().u64(root + 4);
    const size_t fields = root + 12;
    auto count = array(fields, 16, at);
    result.records.reserve(count);
    for (uint32_t i = 0; i < count; ++i, at += 16)
        result.records.push_back({r.u32(at), r.u32(at + 4), r.u32(at + 8), r.u32(at + 12)});
    count = array(fields + width, 8, at);
    result.streams.reserve(count);
    for (uint32_t i = 0; i < count; ++i, at += 8)
        result.streams.push_back({r.u32(at), r.u32(at + 4)});

    // MultiArchive looks up type 0 by parent ID and accepts a four-byte
    // remapped ID. Retail MFST usually repeats this edge in streams[].
    const size_t property_stride = 1 + width;
    result.property_count = array(fields + 2 * width, property_stride, at);
    const size_t properties = at;
    for (uint32_t i = 0; i < result.property_count; ++i, at += property_stride) {
        size_t data;
        array(at + 1, 1, data);
    }
    result.property_refs = array(fields + 3 * width, 8, at);
    std::unordered_set<uint64_t> seen;
    auto key = [](uint32_t parent, uint32_t stream) { return (uint64_t(parent) << 32) | stream; };
    for (auto link : result.streams) seen.insert(key(link.parent, link.stream));
    for (uint32_t i = 0; i < result.property_refs; ++i, at += 8) {
        const auto index = r.u32(at + 4);
        if (index >= result.property_count)
            throw std::runtime_error("Invalid manifest property index");
        const size_t prop = properties + index * property_stride;
        if (r.u8(prop) != 0 || r.u32(prop + 1) != 4) continue;
        const auto parent = r.u32(at), stream = r.u32(r.deref(prop + 5));
        if (stream && seen.insert(key(parent, stream)).second)
            result.streams.push_back({parent, stream});
    }
    return result;
}

std::wstring manifest_summary(const AssetManifest& m) {
    using std::to_wstring;
    std::wstring text = m.directory ? L"ARMF v1   Asset manifest directory" : L"MFST v6   Asset manifest";
    text += L"\r\nBuild " + to_wstring(m.build) + L"\r\n\r\n";
    if (m.directory) {
        text += to_wstring(m.groups.size()) + L" manifests, " + to_wstring(m.extras.size()) +
                (m.extras.size() == 1 ? L" extra file\r\n" : L" extra files\r\n");
        for (const auto& e : m.extras)
            text += L"Extra file " + to_wstring(e.file_id) + L"   asset " + to_wstring(e.asset_id) +
                    L"   fileType " + to_wstring(e.file_type) + (e.file_type == 0 ? L" (CRC manifest)" : L"") +
                    L"   " + to_wstring(e.size) + L" bytes\r\n";
    } else {
        text += to_wstring(m.records.size()) + L" records, " + to_wstring(m.streams.size()) + L" stream links\r\n" +
                to_wstring(m.property_count) + L" properties, " + to_wstring(m.property_refs) + L" references\r\n" +
                L"Reported totalRecordSize   " + to_wstring(m.total_size) + L" bytes\r\n";
    }
    return text + L"\r\nChoose a manifest or record on the left.\r\n"
                  L"Open Gw2.dat for asset previews. Asset IDs identify logical assets.\r\n"
                  L"File IDs resolve to physical Base IDs in the open archive.";
}

} // namespace castlemist::core

#include "castlemist/format/content_map.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include "castlemist/core/content_pack.h"
#include <unordered_map>

#include "castlemist/native/cmp_decompress_method0.hpp"

namespace castlemist::cmap {
namespace {

// key = (contentType << 32) | numericId -> all in-object asset fileIds (capped).
std::unordered_map<uint64_t, std::vector<uint32_t>> g_map;
const std::vector<uint32_t> g_empty;


inline uint64_t key(uint32_t type, uint32_t id) { return (static_cast<uint64_t>(type) << 32) | id; }

// Decompress one MFT entry to its raw file bytes (mirrors decompress_by_index in
// entry_extractor.cpp). Own file handle inside read_entry_bytes -> thread-safe.
std::vector<uint8_t> decompress(const std::string& dat_path, const MftData& e) {
    std::vector<uint8_t> raw = read_entry_bytes(dat_path, e);

    return castlemist::cmp::decode_archive_payload(raw, e.extra_bytes());
}

// The main cntc pack owns the shared fileRefs vector. All packs store zero-based
// indices into it, so resolve those indices only after visiting every pack.
void parse_cntc(const std::vector<uint8_t>& d, std::vector<uint32_t>& files,
                decltype(g_map)& pending) {
    auto pack = core::read_content_pack(d);
    if (!pack.files.empty()) files = std::move(pack.files);
    for (auto& obj : pack.records) {
        if (obj.file_indices.empty()) continue;
        const bool public_id = obj.type == CONTENT_TYPE_ITEM || obj.type == CONTENT_TYPE_SKIN ||
                               obj.type == CONTENT_TYPE_OUTFIT;
        const uint32_t id = public_id ? obj.data_id : obj.uid;
        if (id) pending[key(obj.type, id)] = std::move(obj.file_indices);
    }
}

} // namespace

bool built() { return !g_map.empty(); }
size_t size() { return g_map.size(); }
void clear() { g_map.clear(); }

size_t build(const std::string& dat_path, const std::vector<MftData>& cntc_entries,
             const std::function<void(size_t, size_t)>& progress) {
    decltype(g_map) pending;
    std::vector<uint32_t> files;
    size_t total = cntc_entries.size();
    for (size_t i = 0; i < total; ++i) {
        std::vector<uint8_t> bytes = decompress(dat_path, cntc_entries[i]);
        if (!bytes.empty()) parse_cntc(bytes, files, pending);
        if (progress) progress(i + 1, total);
    }
    for (auto& [key_id, refs] : pending) {
        for (auto& index : refs) index = index < files.size() ? files[index] : 0;
        refs.erase(std::remove(refs.begin(), refs.end(), 0), refs.end());
        if (!refs.empty()) g_map[key_id] = std::move(refs);
    }
    return g_map.size();
}

uint32_t content_type_for_header(uint8_t header) {
    switch (header) {
    case 0x02: return CONTENT_TYPE_ITEM;    // item link
    case 0x0A: return CONTENT_TYPE_SKIN;    // wardrobe skin link
    case 0x0B: return CONTENT_TYPE_OUTFIT;  // outfit link
    default: return 0;
    }
}

const std::vector<uint32_t>& resolve_all(uint32_t content_type, uint32_t id) {
    auto it = g_map.find(key(content_type, id));
    return it == g_map.end() ? g_empty : it->second;
}

const std::vector<uint32_t>& skin_assets_for_model(uint32_t file) {
    const std::vector<uint32_t>* result = nullptr;
    for (const auto& [id, assets] : g_map) {
        if (uint32_t(id >> 32) != CONTENT_TYPE_SKIN ||
            std::find(assets.begin(), assets.end(), file) == assets.end()) continue;
        if (result && *result != assets) return g_empty;
        result = &assets;
    }
    return result ? *result : g_empty;
}

uint32_t resolve(uint32_t content_type, uint32_t id) {
    const std::vector<uint32_t>& v = resolve_all(content_type, id);
    return v.empty() ? 0 : v.front();
}

// ---- binary cache: "GC3N" magic, u32 count, then count * {u64 key, u8 n, n*u32 fileId}.
bool save(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    uint32_t magic = 0x4E334347;  // 'GC3N'
    uint32_t count = static_cast<uint32_t>(g_map.size());
    std::fwrite(&magic, 4, 1, f);
    std::fwrite(&count, 4, 1, f);
    for (const auto& [k, v] : g_map) {
        uint8_t n = static_cast<uint8_t>(std::min<size_t>(v.size(), 255));
        std::fwrite(&k, 8, 1, f);
        std::fwrite(&n, 1, 1, f);
        std::fwrite(v.data(), 4, n, f);
    }
    std::fclose(f);
    return true;
}

bool load(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    uint32_t magic = 0, count = 0;
    if (std::fread(&magic, 4, 1, f) != 1 || magic != 0x4E334347) { std::fclose(f); return false; }
    if (std::fread(&count, 4, 1, f) != 1) { std::fclose(f); return false; }
    g_map.reserve(count + 16);
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t k; uint8_t n;
        if (std::fread(&k, 8, 1, f) != 1 || std::fread(&n, 1, 1, f) != 1) break;
        std::vector<uint32_t> v(n);
        if (n && std::fread(v.data(), 4, n, f) != n) break;
        g_map[k] = std::move(v);
    }
    std::fclose(f);
    return !g_map.empty();
}

} // namespace castlemist::cmap

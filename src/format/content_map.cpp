#include "castlemist/format/content_map.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <span>
#include <unordered_map>

#include "castlemist/native/cmp_decompress_method0.hpp"

namespace castlemist::cmap {
namespace {

// key = (contentType << 32) | numericId -> all in-object asset fileIds (capped).
std::unordered_map<uint64_t, std::vector<uint32_t>> g_map;
const std::vector<uint32_t> g_empty;

constexpr size_t kMaxRefsPerObject = 16;

inline uint64_t key(uint32_t type, uint32_t id) { return (static_cast<uint64_t>(type) << 32) | id; }

// Decompress one MFT entry to its raw file bytes (mirrors decompress_by_index in
// entry_extractor.cpp). Own file handle inside read_entry_bytes -> thread-safe.
std::vector<uint8_t> decompress(const std::string& dat_path, const MftData& e) {
    std::vector<uint8_t> raw = read_entry_bytes(dat_path, e);
    if (e.compression_flag != 0 && raw.size() < 12) return {};
    return castlemist::cmp::decode_entry(raw, e.compression_flag != 0);
}

// The main cntc pack owns the shared fileRefs vector. All packs store zero-based
// indices into it, so resolve those indices only after visiting every pack.
void parse_cntc(const std::vector<uint8_t>& d, std::vector<uint32_t>& files,
                decltype(g_map)& pending) {
    const size_t n = d.size();
    if (n < 16 || d[0] != 'P' || d[1] != 'F' || std::memcmp(d.data() + 8, "cntc", 4) != 0) return;
    auto u16 = [&](size_t p) -> uint32_t { return (p + 2 <= n) ? (d[p] | (d[p + 1] << 8)) : 0; };
    auto u32 = [&](size_t p) -> uint32_t {
        return (p + 4 <= n) ? (d[p] | (d[p + 1] << 8) | (d[p + 2] << 16) | ((uint32_t)d[p + 3] << 24)) : 0;
    };
    auto i64 = [&](size_t p) -> int64_t { if (p + 8 > n) return 0; int64_t v; std::memcpy(&v, d.data() + p, 8); return v; };

    size_t pos = u16(6);
    while (pos + 8 <= n && std::memcmp(d.data() + pos, "Main", 4) != 0) {
        size_t next = pos + 8 + u32(pos + 4);
        if (next <= pos) return;
        pos = next;
    }
    if (pos + 16 > n) return;
    size_t base = pos + 16;
    auto arr = [&](int i, size_t& off) -> uint32_t {
        size_t p = base + 4 + (size_t)i * 12;
        off = (size_t)((p + 4) + i64(p + 4));
        return u32(p);
    };
    if (base > n || n - base < 136) return;
    size_t refOff;
    const uint32_t refCnt = arr(2, refOff);
    if (refCnt && refOff <= n && refCnt <= (n - refOff) / 8) {
        files.assign(refCnt, 0);
        for (size_t i = 0; i < refCnt; ++i) {
            const size_t field = refOff + i * 8;
            const int64_t rel = i64(field);
            if (!rel || rel < -int64_t(field) || rel > int64_t(n - field) - 6) continue;
            const size_t p = size_t(int64_t(field) + rel);
            const uint32_t lo = u16(p), hi = u16(p + 2);
            if (lo >= 256 && hi >= 256)
                files[i] = (hi - 256) * 0xFF00u + lo - 255;
        }
    }

    size_t ieOff, fiOff, cOff;
    uint32_t ieCnt = arr(3, ieOff);
    uint32_t fiCnt = arr(6, fiOff);
    uint32_t cCnt = arr(10, cOff);
    if (!ieCnt || !cCnt || cOff > n || cCnt > n - cOff ||
        ieOff > n || ieCnt > (n - ieOff) / 16 || fiOff > n || fiCnt > (n - fiOff) / 4) return;

    // Index entries carry the type. The object header's +20 is a private ID.
    std::vector<std::pair<uint32_t, uint32_t>> objects;
    objects.reserve(ieCnt);
    for (size_t i = 0; i < ieCnt; ++i) {
        const size_t p = ieOff + i * 16;
        objects.emplace_back(u32(p + 4), u32(p));
    }
    std::sort(objects.begin(), objects.end());

    // fileIndices relocs, sorted for range queries.
    std::vector<uint32_t> fi;
    fi.reserve(fiCnt);
    for (uint32_t i = 0; i < fiCnt; ++i) fi.push_back(u32(fiOff + (size_t)i * 4));
    std::sort(fi.begin(), fi.end());

    for (size_t k = 0; k < objects.size(); ++k) {
        const auto [o, type] = objects[k];
        const uint32_t end = k + 1 < objects.size() ? objects[k + 1].first : cCnt;
        if (end > cCnt || end - o < 24) continue;
        const bool public_id = type == CONTENT_TYPE_ITEM || type == CONTENT_TYPE_SKIN ||
                               type == CONTENT_TYPE_OUTFIT;
        if (public_id && end - o < 44) continue;
        const uint32_t id = u32(cOff + o + (public_id ? 40 : 20));
        if (!id) continue;
        std::vector<uint32_t> refs;
        for (auto f = std::lower_bound(fi.begin(), fi.end(), o);
             f != fi.end() && *f <= end - 4 && refs.size() < kMaxRefsPerObject; ++f)
            refs.push_back(u32(cOff + *f));
        if (!refs.empty()) pending[key(type, id)] = std::move(refs);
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

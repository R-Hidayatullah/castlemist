/// @file
/// @brief AMSP sound scripts resolved into playable clips.

#include "internal.h"
#include "castlemist/core/packfile.h"

#include <cstring>
#include <unordered_map>

#include "castlemist/native/gw2_audio.hpp"

#include <set>
#include "castlemist/native/cmp_decompress_method0.hpp"

namespace castlemist::extract {

// ---- AMSP (sound bank) ----------------------------------------------------
// An AMSP packfile is a sound SCRIPT/bank (PF v5, 64-bit pointers): its metaSound
// array references the actual audio in EXTERNAL ASND entries by fileId. We collect
// those fileIds, load each ASND, and present them as a playable multi-sound bank.
// Layout (chunk AMSP v33): metaSound array_ptr @chunk+60 {u32 count, i64 selfRelPtr};
// MetaSoundDataV31 stride 326, fileName array_ptr @elem+60; FileNameDataV31 stride 36,
// fileName field @fe+24 = a 64-bit self-relative ptr to a {u16 lo, u16 hi} fileref
// (fileId = 0xFF00*hi + lo - 0xFF00FF, same decode as PIMG/model filenames).
std::vector<uint32_t> parse_amsp_sound_ids(const std::vector<uint8_t>& d) {
    std::vector<uint32_t> ids;
    if (d.size() < 12 || d[0] != 'P' || d[1] != 'F' || std::memcmp(d.data() + 8, "AMSP", 4) != 0) return ids;
    auto rd16 = [&](size_t p) -> uint32_t { return (p + 2 <= d.size()) ? (uint32_t)(d[p] | (d[p + 1] << 8)) : 0; };
    auto rd32 = [&](size_t p) -> uint32_t {
        return (p + 4 <= d.size()) ? (d[p] | (d[p + 1] << 8) | (d[p + 2] << 16) | ((uint32_t)d[p + 3] << 24)) : 0;
    };
    auto rd64 = [&](size_t p) -> int64_t {
        if (p + 8 > d.size()) return 0;
        int64_t v = 0; std::memcpy(&v, d.data() + p, 8); return v;
    };
    size_t pos = rd16(6);
    while (pos + 16 <= d.size() && std::memcmp(d.data() + pos, "AMSP", 4) != 0) {
        uint32_t csz = rd32(pos + 4); size_t next = pos + 8 + csz; if (next <= pos) return ids; pos = next;
    }
    if (pos + 72 > d.size() || std::memcmp(d.data() + pos, "AMSP", 4) != 0) return ids;

    uint32_t msCount = rd32(pos + 60);
    int64_t  msRel   = rd64(pos + 64);
    if (msRel == 0 || msCount == 0 || msCount > 500000) return ids;
    size_t ms0 = (pos + 64) + (size_t)msRel;

    const size_t MS_STRIDE = 326, FN_STRIDE = 36;
    const size_t kMaxSounds = 512;
    std::set<uint32_t> seen;
    for (uint32_t i = 0; i < msCount && ids.size() < kMaxSounds; ++i) {
        size_t elem = ms0 + (size_t)i * MS_STRIDE;
        if (elem + 72 > d.size()) break;
        uint32_t fnCount = rd32(elem + 60);
        int64_t  fnRel   = rd64(elem + 64);
        if (fnRel == 0 || fnCount == 0 || fnCount > 4096) continue;
        size_t fn0 = (elem + 64) + (size_t)fnRel;
        for (uint32_t j = 0; j < fnCount && ids.size() < kMaxSounds; ++j) {
            size_t fe = fn0 + (size_t)j * FN_STRIDE;
            if (fe + 32 > d.size()) break;
            int64_t rel = rd64(fe + 24);
            if (rel == 0) continue;
            size_t rec = (fe + 24) + (size_t)rel;
            uint32_t lo = rd16(rec), hi = rd16(rec + 2);
            if (lo < 0x100 || hi < 0x100) continue;
            uint32_t fid = (uint32_t)(0xFF00L * hi + lo - 0xFF00FF);
            if (fid && seen.insert(fid).second) ids.push_back(fid);
        }
    }
    return ids;
}

// Collect links only. A single model may reference hundreds of cues, and the
// preview only needs to decode the one the user chooses. Scripts can refer to
// shared banks (ScriptRefDataV31) or form cycles.
std::vector<uint32_t> model_sound_files(Gw2Dat& dat, uint32_t script) {
    std::vector<uint32_t> pending{script}, sounds;
    std::set<uint32_t> visited{script}, seen;
    auto add = [&](uint32_t id) {
        if (id && get_by_base_id(dat, id) && seen.insert(id).second) sounds.push_back(id);
    };
    for (size_t i = 0; i < pending.size() && sounds.size() < 512; ++i) {
        auto base = get_by_base_id(dat, pending[i]);
        if (!base || base > dat.mft_data_list.size()) continue;
        try {
            auto bytes = decompress_by_index(dat, base - 1);
            if (core::is_packfile(bytes, "ASND") || core::is_packfile(bytes, "ABNK") ||
                starts_with_magic(bytes, "asnd")) {
                add(pending[i]);
                continue;
            }
            core::PackfileReader r;
            size_t root;
            if (!core::is_packfile(bytes, "AMSP") || !core::open_chunk(bytes, "AMSP", r, root) ||
                r.pointer_size() != 8 || root < 16 || r.u16(root - 8) != 33) continue;
            for (auto id : parse_amsp_sound_ids(bytes)) {
                add(id);
                if (sounds.size() == 512) break;
            }
            size_t refs = 0;
            auto n = r.array(root + 56, refs);
            if (!refs || n > 4096 || !r.bytes().has(refs, size_t(n) * 16)) continue;
            for (uint32_t k = 0; k < n && pending.size() < 16; ++k) {
                auto id = r.fileref(refs + k * 16 + 8);
                if (id && visited.insert(id).second) pending.push_back(id);
            }
        } catch (const std::exception&) { /* optional script unavailable */ }
    }
    return sounds;
}

// Load the AMSP's referenced ASND sounds into result.audio_clips. Returns true if any
// playable sound was found. Builds a fileId->baseId map once (O(1) lookups).
bool build_amsp_audio(const std::vector<uint8_t>& amsp, const std::string& dat_path, ExtractedEntry& result) {
    std::vector<uint32_t> ids = parse_amsp_sound_ids(amsp);
    if (ids.empty() || dat_path.empty()) return false;
    Gw2Dat dat;
    try { load_dat_file(dat, dat_path); } catch (const std::exception&) { return false; }
    std::unordered_map<uint32_t, uint32_t> fid2base;
    fid2base.reserve(dat.mft_file_id_data_list.size() * 2);
    for (const auto& e : dat.mft_file_id_data_list) fid2base[e.file_id] = e.base_id;

    for (uint32_t fid : ids) {
        auto it = fid2base.find(fid);
        if (it == fid2base.end()) continue;
        uint32_t base = it->second;
        if (base == 0 || base - 1 >= dat.mft_data_list.size()) continue;
        std::vector<uint8_t> bytes;
        try {
            const MftData& e = dat.mft_data_list[base - 1];
            std::vector<uint8_t> raw = read_entry_bytes(dat.file_info.file_path, e);
            bytes = castlemist::cmp::decode_archive_bytes(raw, e.compression_flag != 0);
        } catch (const std::exception&) { continue; }
        if (bytes.empty()) continue;
        for (auto& c : castlemist::audio::extract(bytes.data(), bytes.size())) {
            AudioClipCPU cc; cc.codec = castlemist::audio::codecName(c.codec); cc.data = std::move(c.data);
            result.audio_clips.push_back(std::move(cc));
        }
    }
    return !result.audio_clips.empty();
}

} // namespace castlemist::extract

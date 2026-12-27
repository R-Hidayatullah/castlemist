/// @file
/// @brief AMSP sound scripts resolved into playable clips.

#include "internal.h"
#include "asset_layout.h"
#include "castlemist/format/struct_template.h"
#include "castlemist/native/packfile_schema.hpp"
#include "castlemist/core/packfile.h"

#include <cstring>
#include <unordered_map>

#include "castlemist/native/gw2_audio.hpp"

#include <set>
#include "castlemist/native/cmp_decompress_method0.hpp"

namespace castlemist::extract {

// The script owns links, not audio bytes. Use the chunk version and PF
// pointer width for both the sample list and references to shared scripts.
std::vector<uint32_t> parse_amsp_sound_ids(const std::vector<uint8_t>& bytes,
                                            const nlohmann::json* doc, std::vector<uint32_t>* refs) {
    using namespace asset;
    core::PackfileHeader header;
    if (!core::is_packfile(bytes, "AMSP") || !core::read_header(bytes, header)) return {};
    std::vector<uint32_t> ids;
    std::set<uint32_t> seen;
    try {
        for (const auto& c : core::chunks(bytes)) {
            if (std::memcmp(c.name, "AMSP", 4)) continue;
            auto type = doc ? schema::chunk_type(*doc, "AMSP", "AMSP", std::to_string(c.version)) : "";
            if (type.empty() && (c.version != 33 || header.pointer_size != 8)) continue;
            Chunk chunk(bytes, header.pointer_size, c, type.empty() ? nullptr : doc);
            const Record root{chunk, chunk.layout(type.empty() ? Name("AMSP") : Name(type)), chunk.root};
            if (refs && root.has("scriptRef")) {
                const auto scripts = root.rows("scriptRef");
                for (size_t i = 0; i < scripts.count && i < 4096; ++i)
                    if (auto id = scripts.record(i).file("fileName")) refs->push_back(id);
            }
            const auto sounds = root.rows("metaSound");
            size_t budget = 500000;
            for (size_t i = 0; i < sounds.count && budget && ids.size() < 512; ++i) {
                --budget;
                const auto files = sounds.record(i).rows("fileName");
                for (size_t j = 0; j < files.count && budget && ids.size() < 512; ++j, --budget) {
                    const auto id = files.record(j).file("fileName");
                    if (id && seen.insert(id).second) ids.push_back(id);
                }
            }
        }
    } catch (const InvalidChunk&) { return {}; }
      catch (const InvalidLayout&) { return {}; }
      catch (const nlohmann::json::exception&) { return {}; }
    return ids;
}

// Collect links only. A single model may reference hundreds of cues, and the
// preview only needs to decode the one the user chooses. Scripts can refer to
// shared banks (ScriptRefDataV31) or form cycles.
std::vector<uint32_t> model_sound_files(Gw2Dat& dat, uint32_t script, const nlohmann::json& tpl) {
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
            std::vector<uint32_t> refs;
            for (auto id : parse_amsp_sound_ids(bytes, &tpl, &refs)) {
                add(id);
                if (sounds.size() == 512) break;
            }
            for (auto id : refs)
                if (pending.size() < 16 && visited.insert(id).second) pending.push_back(id);
        } catch (const std::exception&) { /* optional script unavailable */ }
    }
    return sounds;
}

// Load the AMSP's referenced ASND sounds into result.audio_clips. Returns true if any
// playable sound was found. Builds a fileId->baseId map once (O(1) lookups).
bool build_amsp_audio(const std::vector<uint8_t>& amsp, const std::string& dat_path, ExtractedEntry& result) {
    std::vector<uint32_t> ids = parse_amsp_sound_ids(amsp, tpl::get_or_auto_load().get());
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
            bytes = castlemist::cmp::decode_archive_payload_with_policy(raw, e.extra_bytes());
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

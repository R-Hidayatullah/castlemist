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
            for (size_t i = 0; i < sounds.count && budget; ++i) {
                --budget;
                const auto files = sounds.record(i).rows("fileName");
                for (size_t j = 0; j < files.count && budget; ++j, --budget) {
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

bool build_amsp_audio(const std::vector<uint8_t>& amsp, const std::string& dat_path, ExtractedEntry& result) {
    auto doc = tpl::get_or_auto_load();
    std::vector<uint32_t> scripts;
    auto ids = parse_amsp_sound_ids(amsp, doc.get(), &scripts);
    std::set<uint32_t> seen(ids.begin(), ids.end()), visited;
    std::wstring summary = L"AMSP sound script\r\n";
    if (!dat_path.empty() && !scripts.empty()) {
        try {
            Gw2Dat dat;
            load_dat_file(dat, dat_path);
            for (size_t i = 0; i < scripts.size() && visited.size() < 32 && ids.size() < 50000; ++i) {
                if (!visited.insert(scripts[i]).second) continue;
                const auto base = get_by_base_id(dat, scripts[i]);
                if (!base || base > dat.mft_data_list.size()) continue;
                try {
                    auto bytes = decompress_by_index(dat, base - 1);
                    std::vector<uint32_t> refs;
                    for (auto id : parse_amsp_sound_ids(bytes, doc.get(), &refs))
                        if (seen.insert(id).second) ids.push_back(id);
                    for (auto id : refs) if (scripts.size() < 4096) scripts.push_back(id);
                } catch (const std::exception&) { /* Keep the direct sounds. */ }
            }
        } catch (const std::exception&) {}
    }
    summary += std::to_wstring(ids.size()) + L" sample files\r\n";
    if (!scripts.empty()) {
        summary += L"\r\nShared scripts\r\n";
        std::set<uint32_t> listed;
        for (auto id : scripts) if (listed.insert(id).second)
            summary += L"    File ID " + std::to_wstring(id) + L"\r\n";
    }
    if (!ids.empty()) {
        summary += L"\r\nSamples\r\n";
        for (auto id : ids) summary += L"    File ID " + std::to_wstring(id) + L"\r\n";
    } else {
        summary += L"No sample links resolved. Check the script version and shared references.\r\n";
    }
    result.text_preview = std::move(summary) + L"\r\n" + core::chunk_listing(amsp);
    if (dat_path.empty() || ids.empty()) return false;
    result.audio_sources = std::move(ids);
    return true;
}

} // namespace castlemist::extract

std::vector<AudioClipCPU> load_audio_source(Gw2Dat& dat, uint32_t file_id) {
    std::vector<AudioClipCPU> clips;
    auto base = get_by_base_id(dat, file_id);
    if (!base || base > dat.mft_data_list.size()) return clips;
    try {
        auto bytes = castlemist::extract::decompress_by_index(dat, base-1);
        for (auto& clip : castlemist::audio::extract(bytes.data(), bytes.size()))
            clips.push_back({castlemist::audio::codecName(clip.codec), std::move(clip.data)});
    } catch (const std::exception&) {}
    return clips;
}

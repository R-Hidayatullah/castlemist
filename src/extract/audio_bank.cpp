/// @file
/// @brief AMSP sound scripts resolved into playable clips.

#include "internal.h"
#include "asset_layout.h"
#include "sound_script.h"
#include "castlemist/extract/audio_bank.h"
#include "castlemist/format/struct_template.h"
#include "castlemist/native/packfile_schema.hpp"
#include "castlemist/core/packfile.h"

#include <cmath>
#include <cstring>

#include "castlemist/native/gw2_audio.hpp"

#include <set>
#include "castlemist/native/cmp_decompress_method0.hpp"

namespace castlemist::extract {

static void read_events(const asset::Record& root, SoundScript& script) {
    if (root.has("triggerKey")) {
        const auto keys = root.rows("triggerKey");
        size_t budget = 65536;
        for (size_t i = 0; i < keys.count && budget; ++i, --budget) {
            const auto key = keys.record(i);
            const auto name = key.token("name");
            if (!name || script.markers.contains(name)) continue;
            const auto markers = key.rows("triggerMarker");
            auto& events = script.markers[name];
            for (size_t j = 0; j < markers.count && budget > 1; ++j, --budget) {
                const auto marker = markers.record(j);
                if (marker.has("type") && marker.number("type") != 0) continue;
                const float time = marker.real("time");
                const auto cue = marker.token("cue");
                if (cue && std::isfinite(time) && time >= 0) events.push_back({time, cue});
            }
        }
    }
    if (root.has("property")) {
        const auto props = root.rows("property");
        for (size_t i = 0; i < props.count && i < 4096; ++i) {
            const auto p = props.record(i);
            if (p.has("tokenValue")) script.properties.try_emplace(p.token("name"), p.token("tokenValue"));
        }
    }
    if (!root.has("handler")) return;
    const auto handlers = root.rows("handler");
    size_t budget = 1024 * 1024;
    const auto& chunk = root.chunk;
    for (size_t i = 0; i < handlers.count && i < 16384; ++i) {
        const auto h = handlers.record(i);
        const auto name = h.token("name");
        if (!name || script.handlers.contains(name)) continue;
        auto& sample = script.handlers[name];
        const auto code = h.rows("byteCode", "byte");
        if (code.count > budget) continue;
        budget -= code.count;
        // Literal token (04 02 + u64) passed to a play operation, or
        // assigned to nextguttural for the shared creature voice mixer.
        // Do not play unrelated tokens used in conditions or stop calls.
        const size_t end = code.first + code.count;
        for (size_t p = code.first; p + 13 <= end; ++p) {
            if (chunk.u8(p) != 4 || chunk.u8(p+1) != 2) continue;
            const auto token = chunk.bytes().u64(p+2);
            const bool play = chunk.u8(p+10) == 0x12 && chunk.u8(p+12) == 0 &&
                              (chunk.u8(p+11) == 1 || chunk.u8(p+11) == 14);
            const bool voice = p+23 <= end && chunk.u8(p+10) == 4 && chunk.u8(p+11) == 2 &&
                chunk.bytes().u64(p+12) == model::tokenizeBoneName("nextguttural") &&
                chunk.u8(p+20) == 0x12 && chunk.u8(p+21) == 6 && chunk.u8(p+22) == 0;
            if (!play && !voice) continue;
            if (sample && sample != token) { sample = 0; break; }
            sample = token;
        }
    }
}

// The script owns links, not audio bytes. Use the chunk version and PF
// pointer width for both the sample list and references to shared scripts.
std::vector<uint32_t> parse_amsp_sound_ids(const std::vector<uint8_t>& bytes,
                                            const nlohmann::json* doc, std::vector<uint32_t>* refs,
                                            SoundScript* script) {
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
                const auto sound = sounds.record(i);
                const auto files = sound.rows("fileName");
                const auto name = script && sound.has("name") ? sound.token("name") : 0;
                std::vector<uint32_t> group;
                for (size_t j = 0; j < files.count && budget; ++j, --budget) {
                    const auto id = files.record(j).file("fileName");
                    if (id && seen.insert(id).second) ids.push_back(id);
                    if (name && id) group.push_back(id);
                }
                if (!group.empty()) script->samples.try_emplace(name, std::move(group));
            }
            if (script) read_events(root, *script);
        }
    } catch (const InvalidChunk&) { return {}; }
      catch (const InvalidLayout&) { return {}; }
      catch (const nlohmann::json::exception&) { return {}; }
    return ids;
}

// Collect links and timing. Decode sample bytes only at playback.
// Scripts can refer to shared banks (ScriptRefDataV31) or form cycles.
void build_model_sounds(Gw2Dat& dat, ModelPreview& model, const nlohmann::json& tpl) {
    const bool contacts = std::any_of(model.soundTracks.begin(), model.soundTracks.end(),
                                     [](const auto& t) { return !t.contacts.empty(); });
    if (!model.soundScript && !contacts) return;
    SoundScript script;
    std::vector<uint32_t> pending;
    if (model.soundScript) pending.push_back(model.soundScript);
    std::set<uint32_t> visited{model.soundScript}, seen;
    auto& sounds = model.soundFiles;
    auto add = [&](uint32_t id) {
        if (sounds.size() < 512 && id && get_by_base_id(dat, id) && seen.insert(id).second) sounds.push_back(id);
    };
    // Only the manual menu is capped. A shared movement/weapon bank can
    // contain thousands of files before the one a later marker needs.
    for (size_t i = 0; i < pending.size(); ++i) {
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
            for (auto id : parse_amsp_sound_ids(bytes, &tpl, &refs, &script)) add(id);
            for (auto id : refs)
                if (pending.size() < 16 && visited.insert(id).second) pending.push_back(id);
        } catch (const std::exception&) { /* optional script unavailable */ }
    }
    // Playable rigs often carry foot contacts without any sound script.
    // The shared footstep bank supplies their neutral grass preview.
    if (contacts && !visited.contains(13211)) {
        const auto base = get_by_base_id(dat, 13211);
        if (base && base <= dat.mft_data_list.size()) {
            try { parse_amsp_sound_ids(decompress_by_index(dat, base-1), &tpl, nullptr, &script); }
            catch (const std::exception&) { /* Optional bank missing. */ }
        }
    }
    script.bind(model, dat);
}

void apply_skin_sounds(Gw2Dat& dat, ModelPreview& model, uint32_t script) {
    if (!script || model.soundScript || !get_by_base_id(dat, script)) return;
    if (auto doc = tpl::get_or_auto_load()) {
        model.soundScript = script;
        build_model_sounds(dat, model, *doc);
    }
}

static std::vector<uint32_t> collect_sources(const std::vector<uint8_t>& amsp, Gw2Dat* archive,
                                              const std::string& path, std::vector<uint32_t>& scripts) {
    auto doc = tpl::get_or_auto_load();
    auto ids = parse_amsp_sound_ids(amsp, doc.get(), &scripts);
    std::set<uint32_t> seen(ids.begin(), ids.end()), visited;
    if ((archive || !path.empty()) && !scripts.empty()) {
        try {
            Gw2Dat local;
            if (!archive) load_dat_file(local, path);
            auto& dat = archive ? *archive : local;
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
    return ids;
}

std::vector<uint32_t> amsp_sources(Gw2Dat& dat, const std::vector<uint8_t>& script) {
    std::vector<uint32_t> refs;
    return collect_sources(script, &dat, {}, refs);
}

bool build_amsp_audio(const std::vector<uint8_t>& amsp, const std::string& dat_path, ExtractedEntry& result) {
    std::vector<uint32_t> scripts;
    auto ids = collect_sources(amsp, nullptr, dat_path, scripts);
    std::wstring summary = L"AMSP sound script\r\n";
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

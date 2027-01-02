/// Read-only routes over the same file directory and optional index as the list view.
#include "browser.h"
#include "common.h"

#include "castlemist/core/asset_type.h"
#include "castlemist/core/text.h"
#include "castlemist/extract/audio_bank.h"
#include "castlemist/extract/pimg.h"
#include "castlemist/format/strs_view.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/gw2_audio.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <windows.h>

namespace castlemist::web {
namespace {
using nlohmann::json;
constexpr size_t page_size = 50;
constexpr size_t max_bytes = 256u << 20;

std::string serialize(const json& value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);
}
} // namespace

std::string utf8(const std::wstring& value) {
    const auto size = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()),
                                          nullptr, 0, nullptr, nullptr);
    std::string text(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), text.data(), size,
                        nullptr, nullptr);
    return text;
}

uint32_t number(std::string_view text) {
    uint32_t value;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    return result.ptr == end && result.ec == std::errc{} ? value : 0;
}

std::string_view label(const std::vector<std::string>& values, uint16_t id) {
    if (id < values.size()) return values[id];
    return {};
}

namespace {
bool contains_text(const std::wstring& text, const std::wstring& needle) {
    return needle.empty() || (!text.empty() &&
        FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
                        text.data(), int(text.size()), needle.data(), int(needle.size()),
                        nullptr, nullptr, nullptr, 0) >= 0);
}

audio::Codec raw_codec(std::string_view type) {
    if (type == "mp3") return audio::CODEC_MP3;
    if (type == "ogg") return audio::CODEC_OGG;
    if (type == "wav") return audio::CODEC_WAV;
    if (type == "flac") return audio::CODEC_FLAC;
    return audio::CODEC_UNKNOWN;
}

} // namespace

bool is_sound(std::string_view type, std::string_view container) {
    return type == "asnd" || raw_codec(type) != audio::CODEC_UNKNOWN ||
           container == "ASND" || container == "ABNK" || container == "AMSP";
}

namespace {
Response play_clip(audio::Codec codec, std::vector<uint8_t> data) {
    switch (codec) {
    case audio::CODEC_MP3: return {"audio/mpeg", std::move(data)};
    case audio::CODEC_OGG: return {"audio/ogg", std::move(data)};
    case audio::CODEC_WAV: return {"audio/wav", std::move(data)};
    case audio::CODEC_FLAC: return {"audio/flac", std::move(data)};
    default: return Response::error(415, "Unsupported audio format");
    }
}

Response strings(const std::vector<uint8_t>& data, Query& query) {
    constexpr size_t per_page = 25;
    const auto page = query.contains("page") ? number(query.at("page")) : 1;
    const auto& q = query["q"];
    if (!page || q.size() > 512) return Response::error(400, "Invalid search or page");
    const auto needle = core::bytes_to_wide({q.begin(), q.end()});
    const bool readable = query["readable"] == "1";
    const auto records = strs::records(data.data(), data.size());
    const size_t first = (page - 1) * per_page;
    size_t matches = 0, empty = 0, locked = 0;
    auto items = json::array();
    for (const auto& record : records) {
        if (record.locked) ++locked;
        else if (record.text.empty()) ++empty;
        if (readable && (record.locked || record.text.empty())) continue;
        if (!contains_text(record.text, needle) && std::to_string(record.index) != q) continue;
        if (matches++ < first || items.size() == per_page) continue;
        items.push_back({{"index", record.index}, {"text", utf8(record.text)},
                         {"locked", record.locked}, {"length", record.recLen}});
    }
    return Response::text("application/json", serialize({{"items", items}, {"total", matches},
        {"count", records.size()}, {"empty", empty}, {"locked", locked}, {"pageSize", per_page}}));
}
} // namespace

Browser::Browser(std::wstring archive, const std::wstring& index, WikiOptions options) {
    wiki.options = std::move(options);
    if (!index.empty()) {
        std::string error;
        if (!db::open(index, error)) throw std::runtime_error("Cannot open index: " + error);
    } else {
        db::open_default_index();
    }
    if (archive.empty()) archive = db::dat_path();
    if (archive.empty()) throw std::runtime_error("Pass a Gw2.dat path or a matching --index.");
    load_dat_file(dat, core::to_ansi(archive));
    if (db::matches_archive(archive, dat.file_info.file_size, dat.mft_data_list.size())) {
        auto data = db::read_browser_data(db::index_path());
        metadata = std::move(data.index);
        names = std::move(data.api.labels);
        if (wiki.options.supplement) {
            wiki.supplement.names = std::move(data.api.names);
            wiki.supplement.icons = std::move(data.api.icons);
        }
    } else {
        db::close();
        if (!index.empty()) throw std::runtime_error("This index does not match the archive.");
    }

    std::map<std::string, size_t> counts;
    size_t named = 0, sounds = 0, model_count = 0, pimgs = 0;
    for (const auto& file : dat.mft_base_id_data_list) {
        const auto row = metadata.lookup(file.base_id);
        if (row.type < metadata.types.size()) ++counts[metadata.types[row.type]];
        if (is_sound(label(metadata.types, row.type), label(metadata.containers, row.container)))
            ++sounds;
        if (label(metadata.containers, row.container) == "MODL") ++model_count;
        if (label(metadata.containers, row.container) == "PIMG") ++pimgs;
        if (names.contains(file.base_id)) ++named;
    }
    summary = serialize({{"archive", utf8(std::filesystem::path(archive).filename().wstring())},
                         {"bytes", dat.file_info.file_size}, {"named", named},
                         {"total", dat.mft_base_id_data_list.size()}, {"types", counts}, {"sounds", sounds},
                         {"models", model_count}, {"pimgs", pimgs}, {"containers", metadata.containers},
                         {"indexed", db::is_open()}});
}

Response Browser::files(Query query) {
    const auto page = query.contains("page") ? number(query.at("page")) : 1;
    query.erase("page");
    const auto& text = query["q"];
    const auto& type = query["type"];
    const auto& container = query["container"];
    const auto& sort = query["sort"];
    const auto& order = query["order"];
    const bool named = query["named"] == "1";
    if (!page || text.size() > 512 ||
        (!sort.empty() && sort != "base" && sort != "file" && sort != "size") ||
        (!order.empty() && order != "asc" && order != "desc"))
        return Response::error(400, "Invalid filter or page");

    const auto& files = dat.mft_base_id_data_list;
    if (query != previous) {
        const bool base = _strnicmp(text.c_str(), "base:", 5) == 0;
        const bool file = _strnicmp(text.c_str(), "file:", 5) == 0;
        const bool by_id = base || file || text.find_first_not_of("0123456789") == text.npos;
        auto digits = std::string_view(text).substr(base || file ? 5 : 0);
        while (digits.starts_with(' ')) digits.remove_prefix(1);
        const auto id = number(digits);
        const auto needle = core::bytes_to_wide({text.begin(), text.end()});
        std::vector<std::pair<uint32_t, uint32_t>> matches;
        for (size_t i = 0; i < files.size(); ++i) {
            const auto& item = files[i];
            const auto b = item.base_id;
            const auto row = metadata.lookup(b);
            if (type == "audio") {
                if (!is_sound(label(metadata.types, row.type), label(metadata.containers, row.container)))
                    continue;
            } else if (type == "model") {
                if (label(metadata.containers, row.container) != "MODL") continue;
            } else if (type == "pimg") {
                if (label(metadata.containers, row.container) != "PIMG") continue;
            } else if (!type.empty() && label(metadata.types, row.type) != type) continue;
            if (!container.empty() && label(metadata.containers, row.container) != container) continue;
            if (!text.empty() && by_id) {
                const bool match_base = !file && b == id;
                if (!match_base && (base || !std::binary_search(item.file_id.begin(),
                                                                item.file_id.end(), id))) continue;
            }
            if (named || !by_id) {
                auto name = names.find(b);
                if (name == names.end()) continue;
                if (!by_id && !contains_text(name->second, needle)) continue;
            }
            uint32_t key = b;
            if (sort == "size") key = dat.mft_data_list[b - 1].size;
            if (sort == "file") key = item.file_id.front();
            matches.emplace_back(key, uint32_t(i));
        }
        // The native directory already has stable ascending base IDs.
        if (sort == "file" || sort == "size") std::sort(matches.begin(), matches.end());
        if (order == "desc") std::reverse(matches.begin(), matches.end());
        results = std::move(matches);
        previous = std::move(query);
    }

    auto items = json::array();
    const size_t first = (page - 1) * page_size;
    for (size_t i = first; i < std::min(results.size(), first + page_size); ++i) {
        const auto& item = files[results[i].second];
        const auto id = item.base_id;
        const auto row = metadata.lookup(id);
        auto name = names.find(id);
        items.push_back({{"id", id}, {"file", item.file_id.front()},
                         {"aliases", item.file_id.size() - 1}, {"size", dat.mft_data_list[id - 1].size},
                         {"type", label(metadata.types, row.type)},
                         {"container", label(metadata.containers, row.container)},
                         {"name", name == names.end() ? "" : utf8(name->second)}});
    }
    return Response::text("application/json", serialize({{"items", items}, {"total", results.size()},
                                                         {"pageSize", page_size}}));
}

Response Browser::entry(const std::string& path, uint32_t id, Query& query) {
    auto ids = get_by_file_id(dat, id);
    if (ids.empty()) return Response::error(404, "File not found");
    const auto& mft = dat.mft_data_list.at(id - 1);
    if (mft.size > max_bytes) return Response::error(413, "File exceeds the 256 MiB web limit");
    const auto& source = dat.file_info.file_path;
    try {
        if (path == "/api/pimg" || path == "/api/pimg/tiles")
            return pimg(id, path == "/api/pimg/tiles", query);
        const bool frame = path == "/api/model/frame";
        const bool model = frame || path == "/api/model";
        if (model && models.loaded(id)) return models.request(dat, id, frame, query);
        if (path == "/api/texture") {
            auto image = extract::decode_pimg_page(source, mft, 768);
            // Two little-endian dimensions, followed by packed RGBA for ImageData.
            std::vector<uint8_t> data(8);
            std::memcpy(data.data(), &image.width, 4);
            std::memcpy(data.data() + 4, &image.height, 4);
            data.insert(data.end(), image.rgba.begin(), image.rgba.end());
            return {"application/octet-stream", std::move(data)};
        }
        auto bytes = read_entry_bytes(source, mft);
        auto info = cmp::inspect_archive_payload(bytes, mft.extra_bytes());
        if (path != "/api/entry" && info.decoded_size > max_bytes)
            return Response::error(413, "Decoded file exceeds the 256 MiB web limit");
        const bool full = path == "/api/image" || path == "/api/download";
        auto data = cmp::decode_archive_payload_with_policy(bytes, mft.extra_bytes(), full ? max_bytes : 4096);
        const auto type = core::asset_type(data);
        const auto container = type == "packfile" ? std::string(data.begin() + 8, data.begin() + 12) : "";
        if (model) {
            if (container != "MODL") return Response::error(415, "Expected a MODL packfile");
            if (data.size() < 28) return Response::error(422, "Incomplete MODL packfile");
            return models.request(dat, id, frame, query);
        }
        const auto load_full = [&] {
            if (data.size() < info.decoded_size)
                data = cmp::decode_archive_payload_with_policy(bytes, mft.extra_bytes(), max_bytes);
        };
        if (path == "/api/strings") {
            if (type != "strs") return Response::error(415, "Expected a STRS table");
            // Bound record allocation even for a table made entirely of empty strings.
            if (info.decoded_size > (4u << 20)) return Response::error(413, "String table exceeds 4 MiB");
            load_full();
            return strings(data, query);
        }
        if (path == "/api/audio") {
            if (!is_sound(type, container) || container == "AMSP")
                return Response::error(415, "Expected a sound file or bank");
            const auto clip = query.contains("clip") ? number(query.at("clip")) : 1;
            if (!clip) return Response::error(400, "Expected a positive clip number");
            load_full();
            if (raw_codec(type) != audio::CODEC_UNKNOWN) {
                if (clip != 1) return Response::error(404, "Clip not found");
                return play_clip(raw_codec(type), std::move(data));
            }
            auto clips = audio::extract(data.data(), data.size());
            if (clip > clips.size()) return Response::error(404, "Clip not found");
            return play_clip(clips[clip - 1].codec, std::move(clips[clip - 1].data));
        }
        const auto filename = std::to_string(id) + "." + core::asset_extension(data);
        if (path == "/api/download") return {"application/octet-stream", std::move(data), filename};
        const bool image = info.decoded_size <= max_bytes && (type == "png" || type == "jpeg" ||
                           type == "webp" || type == "gif" || type == "bmp");
        if (path == "/api/image") {
            if (!image) return Response::error(415, "Unsupported image");
            return {"image/" + std::string(type), std::move(data)};
        }
        auto index = db::lookup(id);
        json detail = {{"filename", filename}, {"files", ids}, {"offset", mft.offset},
                       {"decoded", info.decoded_size}, {"compressed", info.compressed},
                       {"type", type}, {"image", image}, {"chunks", index.chunks},
                       {"downloadable", info.decoded_size <= max_bytes}, {"container", index.container}};
        if (type == "packfile") detail["container"] = container;
        if (is_sound(type, container) && info.decoded_size <= max_bytes) {
            if (container == "AMSP") {
                load_full();
                auto sources = json::array();
                for (auto file : extract::amsp_sources(dat, data)) {
                    if (auto base = get_by_base_id(dat, file))
                        sources.push_back({{"file", file}, {"id", base}});
                }
                detail["sources"] = std::move(sources);
            } else {
                auto clips = json::array();
                if (const auto codec = raw_codec(type); codec != audio::CODEC_UNKNOWN) {
                    clips.push_back({{"codec", audio::codecName(codec)}, {"bytes", info.decoded_size}});
                } else {
                    load_full();
                    for (const auto& clip : audio::extract(data.data(), data.size()))
                        clips.push_back({{"codec", audio::codecName(clip.codec)}, {"bytes", clip.data.size()}});
                }
                detail["clips"] = std::move(clips);
            }
        } else if (core::looks_like_text(data) && !image && type != "binary" && type != "packfile" &&
                   type != "strs")
            detail["text"] = std::string(data.begin(), data.end());
        if (data.size() > 256) data.resize(256);
        detail["bytes"] = data;
        return Response::text("application/json", serialize(detail));
    } catch (const std::exception&) {
        return Response::error(422, "Could not decode this file. Check the archive or try another file.");
    }
}

Response Browser::handle(const std::string& path, Query query) {
    // Serialize archive work to bound memory use, including simultaneous
    // downloads. The listener releases this lock before writing the response.
    std::lock_guard guard(lock);
    if (path == "/api/archive") return Response::text("application/json", summary);
    if (path == "/api/wiki") return wiki.handle(dat, metadata, std::move(query));
    if (path == "/api/files") return files(std::move(query));
    if (path == "/api/world" || path == "/api/world/tiles" || path == "/api/world/icons") {
        const auto id = number(query["id"]);
        if (id != 1 && id != 2) return Response::error(400, "Expected world 1 or 2");
        auto& world = maps[id-1];
        extract::MapSelection selection;
        if (query.contains("map")) {
            selection.map = number(query["map"]);
            if (!selection.map) return Response::error(400,"Invalid map ID");
        }
        if (query.contains("floor")) {
            auto& value = query["floor"];
            auto end = value.data()+value.size();
            int n=0;
            auto parsed = std::from_chars(value.data(),end,n);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end) return Response::error(400,"Invalid floor");
            selection.floor = n;
        }
        if (world.levels.empty() || world.selection!=selection)
            world = extract::load_world(dat, extract::World(id), selection);
        if (world.levels.empty()) return Response::error(404, "Map tiles unavailable in this archive");
        if (path == "/api/world/icons") {
            std::vector<uint8_t> pixels;
            for (const auto& [file, image] : world.icons) {
                if (image.rgba.empty()) continue;
                const uint32_t header[] = {file, image.width, image.height};
                auto bytes = reinterpret_cast<const uint8_t*>(header);
                pixels.insert(pixels.end(), bytes, bytes + sizeof header);
                pixels.insert(pixels.end(), image.rgba.begin(), image.rgba.end());
            }
            return {"application/octet-stream", std::move(pixels)};
        }
        return pimg(id, path == "/api/world/tiles", query, &world);
    }
    if (path == "/api/entry" || path == "/api/download" || path == "/api/strings" || path == "/api/audio" ||
        path == "/api/texture" || path == "/api/image" || path == "/api/model" ||
        path == "/api/model/frame" || path == "/api/pimg" || path == "/api/pimg/tiles") {
        const auto id = number(query["id"]);
        if (!id) return Response::error(400, "Expected a positive base ID");
        return entry(path, id, query);
    }
    return Response::error(404, "Not found");
}

} // namespace castlemist::web

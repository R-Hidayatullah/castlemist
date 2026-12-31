/// Read-only routes over the same file directory and optional index as the list view.
#include "browser.h"

#include "castlemist/core/asset_type.h"
#include "castlemist/core/text.h"
#include "castlemist/extract/pimg.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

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
} // namespace

Browser::Browser(std::wstring archive, const std::wstring& index) {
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
    } else {
        db::close();
        if (!index.empty()) throw std::runtime_error("This index does not match the archive.");
    }

    std::map<std::string, size_t> counts;
    size_t named = 0;
    for (const auto& file : dat.mft_base_id_data_list) {
        const auto row = metadata.lookup(file.base_id);
        if (row.type < metadata.types.size()) ++counts[metadata.types[row.type]];
        if (names.contains(file.base_id)) ++named;
    }
    summary = serialize({{"archive", utf8(std::filesystem::path(archive).filename().wstring())},
                         {"bytes", dat.file_info.file_size}, {"named", named},
                         {"total", dat.mft_base_id_data_list.size()}, {"types", counts},
                         {"containers", metadata.containers}, {"indexed", db::is_open()}});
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
            if (!type.empty() && label(metadata.types, row.type) != type) continue;
            if (!container.empty() && label(metadata.containers, row.container) != container) continue;
            if (!text.empty() && by_id) {
                const bool match_base = !file && b == id;
                if (!match_base && (base || !std::binary_search(item.file_id.begin(),
                                                                item.file_id.end(), id))) continue;
            }
            if (named || !by_id) {
                auto name = names.find(b);
                if (name == names.end()) continue;
                if (!by_id && FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
                        name->second.c_str(), -1, needle.c_str(), -1, nullptr, nullptr, nullptr, 0) < 0)
                    continue;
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

Response Browser::entry(const std::string& path, uint32_t id) {
    auto ids = get_by_file_id(dat, id);
    if (ids.empty()) return Response::error(404, "File not found");
    const auto& mft = dat.mft_data_list.at(id - 1);
    if (mft.size > max_bytes) return Response::error(413, "File exceeds the 256 MiB web limit");
    const auto& source = dat.file_info.file_path;
    try {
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
        auto data = cmp::decode_archive_payload_with_policy(bytes, mft.extra_bytes(),
                                                            path == "/api/entry" ? 4096 : max_bytes);
        const auto type = core::asset_type(data);
        const auto filename = std::to_string(id) + "." + core::asset_extension(data);
        if (path == "/api/download")
            return {"application/octet-stream", std::move(data), filename};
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
        if (type == "packfile") detail["container"] = std::string(data.begin() + 8, data.begin() + 12);
        if (core::looks_like_text(data) && !image && type != "binary" && type != "packfile")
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
    if (path == "/api/files") return files(std::move(query));
    if (path == "/api/entry" || path == "/api/download" ||
        path == "/api/texture" || path == "/api/image") {
        const auto id = number(query["id"]);
        if (!id) return Response::error(400, "Expected a positive base ID");
        return entry(path, id);
    }
    return Response::error(404, "Not found");
}

} // namespace castlemist::web

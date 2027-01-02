/// Offline encyclopedia. All IDs accepted from HTTP are looked up in this
/// archive's directory or in the read-only catalog built below.
#include "wiki.h"
#include "common.h"

#include "castlemist/core/asset_type.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/core/npc_data.h"
#include "castlemist/core/text.h"
#include "castlemist/db/manifest_import.h"
#include "castlemist/format/chat_link.h"
#include "castlemist/format/strs_view.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <filesystem>
#include <future>
#include <numeric>
#include <nlohmann/json.hpp>
#include <windows.h>

namespace castlemist::web {
namespace {
using nlohmann::json;
using core::WikiRecord;
constexpr size_t page_size = 36;

Response reply(const json& data) {
    return Response::text("application/json", data.dump(-1, ' ', false, json::error_handler_t::replace));
}

std::string fold(std::wstring value) {
    if (!value.empty()) CharLowerBuffW(value.data(), DWORD(value.size()));
    return utf8(value);
}

bool placeholder(const std::wstring& value) {
    return value.empty() || value == L"[null]" || (value.starts_with(L"((") && value.ends_with(L"))"));
}

std::wstring display_name(const std::wstring& value) {
    auto name = npc::singular_name(value);
    // Equipment names have affix slots even when no upgrades are equipped.
    for (size_t p = 0; (p = name.find(L"%str", p)) != name.npos;) {
        if (p + 5 < name.size() && name[p+4] >= '0' && name[p+4] <= '9' && name[p+5] == '%')
            name.erase(p, 6);
        else ++p;
    }
    return name;
}

std::vector<uint8_t> read(Gw2Dat& dat, uint32_t base, size_t limit) {
    if (!base || base > dat.mft_data_list.size()) return {};
    const auto& row = dat.mft_data_list[base-1];
    if (row.size > limit) return {};
    try {
        auto bytes = read_entry_bytes(dat.file_info.file_path, row);
        if (cmp::inspect_archive_payload(bytes, row.extra_bytes()).decoded_size > limit) return {};
        return cmp::decode_archive_payload_with_policy(bytes, row.extra_bytes(), limit);
    } catch (const std::runtime_error&) {
        return {};
    }
}

enum class Kind { Other, Image, Audio, Model, Atlas };
constexpr const char* collections[] = {"files", "images", "audio", "models", "atlases"};
constexpr const char* titles[] = {"Files", "Images", "Audio", "Models", "Map & UI atlases"};

Kind classify(std::string_view type, std::string_view container) {
    if (is_sound(type, container)) return Kind::Audio;
    if (container == "MODL") return Kind::Model;
    if (container == "PIMG") return Kind::Atlas;
    if (type == "texture" || type == "dds" || type == "png" || type == "jpeg" ||
        type == "webp" || type == "bmp" || type == "gif") return Kind::Image;
    return Kind::Other;
}

std::string category(uint32_t type) { return "c" + std::to_string(type); }

// Supported links use the public data ID, not the content UID or an MFT row.
constexpr std::pair<uint8_t, uint32_t> chat_types[] = {
    {2,35}, {4,52}, {6,64}, {7,77}, {9,12}, {10,66}, {11,51}, {14,0}
};

struct Text {
    uint32_t id, base, slot;
    std::wstring value;
    std::string search;
};

struct Name {
    std::string title, search;
    bool supplemented = false;
};

struct Group {
    uint32_t id;
    std::string title, search;
    std::vector<core::ManifestRecord> records;
    bool available = false;
};

struct Media {
    Kind kind = Kind::Other;
    uint32_t owner = UINT32_MAX;
};

// Count every match, but materialize only the requested page.
struct Page {
    size_t first, total = 0;
    json items = json::array();
    bool take() { return total++ >= first && items.size() < page_size; }
};

} // namespace

struct Wiki::Catalog {
    Gw2Dat& dat;
    const db::BrowserIndex& index;
    const Wiki& wiki;
    std::vector<Text> texts;
    std::vector<WikiRecord> records;
    std::vector<Name> names;
    std::vector<uint32_t> order;
    std::vector<Media> media;
    std::vector<Group> groups;
    json summary;
    std::atomic<const char*> stage{"Reading game text"};
    // Declared last so destruction joins the worker before releasing its inputs.
    std::future<void> worker;

    Catalog(Gw2Dat& archive, const db::BrowserIndex& db, const Wiki& owner)
        : dat(archive), index(db), wiki(owner), media(archive.mft_data_list.size()+1) {}

    void build();
    void load_text();
    void load_groups();
    const Text* lookup(uint32_t id) const;
    size_t find(uint64_t key) const;
    json object(size_t i) const;
    json asset(uint32_t base) const;
    json article(size_t i) const;
    json group(const Group& g) const;
    Response route(Query& query) const;
};

void Wiki::Catalog::load_text() {
    uint32_t manifest = get_by_base_id(dat, 110865);
    std::vector<uint32_t> tables;
    for (uint32_t base = 1; base < media.size(); ++base) {
        const auto row = index.lookup(base);
        auto type = label(index.types, row.type);
        auto container = label(index.containers, row.container);
        std::vector<uint8_t> bytes;
        // Small standalone archives can be classified directly. Never walk
        // the payloads of a whole unindexed retail installation.
        if (!index.count && media.size() <= 2049) {
            bytes = read(dat, base, 8u << 20);
            type = core::asset_type(bytes);
            if (type == "packfile") container = {reinterpret_cast<const char*>(bytes.data()+8), 4};
        }
        if (type == "strs") tables.push_back(base);
        if (!manifest && container == "txtm") manifest = base;
        media[base].kind = classify(type, container);
    }
    npc::TextManifest directory;
    if (manifest) {
        try { directory = npc::read_manifest(read(dat, manifest, 4u << 20)); }
        catch (const std::runtime_error&) {}
    }
    const bool localized = !directory.languages.empty();
    if (localized) {
        tables.clear();
        for (auto file : directory.languages.front()) tables.push_back(get_by_base_id(dat, file));
    }
    // Fall back to table and slot for a partial archive with no text manifest.
    // Such rows must never be used for global name lookups.
    for (size_t page = 0; page < tables.size(); ++page) {
        auto bytes = read(dat, tables[page], 4u << 20);
        for (auto& row : strs::records(bytes.data(), bytes.size())) {
            if (localized && row.index >= directory.span) break;
            if (row.locked || placeholder(row.text)) continue;
            const auto id = localized ? uint32_t(page * directory.span + row.index) : 0u;
            auto search = fold(row.text);
            texts.push_back({id, tables[page], row.index, std::move(row.text), std::move(search)});
        }
    }
    summary["localized"] = localized;
}

const Text* Wiki::Catalog::lookup(uint32_t id) const {
    if (!id) return nullptr;
    auto it = std::lower_bound(texts.begin(), texts.end(), id, [](const Text& t, uint32_t n) { return t.id < n; });
    return it != texts.end() && it->id == id ? &*it : nullptr;
}

void Wiki::Catalog::load_groups() {
    if (!wiki.options.use_local) return;
    auto path = std::filesystem::path(wiki.options.local);
    if (path.empty()) {
        auto archive = std::filesystem::path(dat.file_info.file_path);
        path = archive.parent_path() / L"Local.dat";
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) && _wcsicmp(archive.filename().c_str(), L"Gw2.dat") == 0) {
            if (auto roaming = _wgetenv(L"APPDATA"))
                path = std::filesystem::path(roaming) / L"Guild Wars 2" / L"Local.dat";
        }
    }
    Gw2Dat local;
    core::AssetManifest root;
    bool imported = false;
    try {
        load_dat_file(local, core::to_ansi(path.wstring()));
        root = db::read_manifest_root(local);
    } catch (const std::exception&) {
        if (!wiki.options.local.empty()) {
            summary["warning"] = "Could not read the requested Local.dat manifest.";
            return;
        }
        root = db::manifest_directory();
        if (root.groups.empty()) return;
        imported = true;
    }
    summary["local"] = imported ? "Imported Local.dat" : "Local.dat";
    summary["build"] = root.build;
    // Retain only public asset references. No Local.dat file is served.
    size_t remaining = 6000000;
    for (const auto& g : root.groups) {
        Group group{g.id, utf8(g.name), fold(g.name), {}};
        try {
            std::optional<core::AssetManifest> child;
            if (imported) child = db::manifest_group(root.build, g);
            else child = db::read_manifest_group(local, root.build, g);
            if (child && child->records.size() <= remaining) {
                remaining -= child->records.size();
                group.records = std::move(child->records);
                group.available = true;
            }
        } catch (const std::exception&) {} // Incomplete group, keep the rest.
        groups.push_back(std::move(group));
    }
    std::sort(groups.begin(), groups.end(), [](auto& a, auto& b) { return a.search < b.search; });
}

void Wiki::Catalog::build() {
    load_text();
    stage = "Linking game records";
    unsigned packs = 0;
    records = core::read_wiki_content([&](uint32_t file) {
        auto bytes = read(dat, get_by_base_id(dat, file), 64u << 20);
        if (!bytes.empty()) ++packs;
        return bytes;
    });
    summary["packs"] = packs;
    names.resize(records.size());
    order.resize(records.size());
    std::iota(order.begin(), order.end(), 0u);
    std::map<uint32_t, size_t> counts;
    size_t named = 0, supplemented = 0;
    for (auto i : order) {
        auto& r = records[i];
        auto& name = names[i];
        ++counts[r.type];
        std::wstring title;
        if (auto t = lookup(r.name)) title = display_name(t->value);
        if (r.data_id && wiki.options.supplement) {
            const auto key = db::ApiCatalog::key(r.type, r.data_id);
            const auto& api = wiki.supplement;
            if (title.empty() && api.names.contains(key) && !placeholder(api.names.at(key))) {
                title = api.names.at(key);
                name.supplemented = true;
                ++supplemented;
            }
            if (!r.icon && api.icons.contains(key)) r.icon = api.icons.at(key);
        }
        if (!title.empty()) {
            name.title = utf8(title);
            name.search = fold(std::move(title));
            ++named;
        }
        auto mark = [&](uint32_t file, Kind hint) {
            if (!file) return;
            auto base = get_by_base_id(dat, file);
            if (!base || base >= media.size()) return;
            auto& item = media[base];
            if (!index.count && item.kind == Kind::Other) item.kind = hint;
            if (item.owner == UINT32_MAX && !name.title.empty()) item.owner = i;
        };
        mark(r.icon, Kind::Image);
        mark(r.model, Kind::Model);
        mark(r.sound, Kind::Audio);
        for (auto file : r.files) mark(file, Kind::Other);
    }
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const auto& x = names[a].search;
        const auto& y = names[b].search;
        if (x.empty() != y.empty()) return y.empty();
        return x == y ? a < b : x < y;
    });
    stage = "Reading asset manifests";
    load_groups();
    auto categories = json::array();
    for (auto [type, total] : counts)
        categories.push_back({{"id", category(type)}, {"label", core::content_fields(type).label}, {"count", total}});
    if (!texts.empty()) categories.push_back({{"id","text"}, {"label","Game text"}, {"count",texts.size()}});
    if (!groups.empty()) categories.push_back({{"id","groups"}, {"label","Asset groups"}, {"count",groups.size()}});
    std::map<Kind, size_t> types;
    for (const auto& f : dat.mft_base_id_data_list) ++types[media[f.base_id].kind];
    for (auto [kind, count] : types) {
        if (kind == Kind::Other) continue;
        categories.push_back({{"id",collections[int(kind)]}, {"label",titles[int(kind)]}, {"count",count}});
    }
    summary["categories"] = std::move(categories);
    summary["indexed"] = index.count != 0;
    summary["named"] = named;
    summary["records"] = records.size();
    summary["supplemented"] = supplemented;
    summary["supplement"] = wiki.options.supplement;
}

size_t Wiki::Catalog::find(uint64_t key) const {
    auto it = std::lower_bound(records.begin(), records.end(), key,
        [](const WikiRecord& row, uint64_t id) { return row.key < id; });
    return it != records.end() && it->key == key ? size_t(it - records.begin()) : records.size();
}

json Wiki::Catalog::object(size_t i) const {
    const auto& row = records[i];
    const auto id = row.data_id ? row.data_id : row.uid;
    const auto& title = names[i].title;
    auto label = core::content_fields(row.type).label;
    return {{"entry", row.key}, {"title", title.empty() ? std::string(label)+" #"+std::to_string(id) : title},
            {"category", category(row.type)}, {"id", id}, {"icon", get_by_base_id(dat, row.icon)}};
}

json Wiki::Catalog::asset(uint32_t base) const {
    const auto& item = media[base];
    const auto row = index.lookup(base);
    auto ids = get_by_file_id(dat, base);
    auto type = label(index.types, row.type), container = label(index.containers, row.container);
    auto title = item.owner == UINT32_MAX ? "" : names[item.owner].title;
    if (title.empty()) {
        title = container.empty() ? std::string(type) : std::string(container);
        if (title.empty()) title = "File";
        title += " #" + std::to_string(ids.empty() ? base : ids.front());
    }
    return {{"asset",base}, {"file",ids.empty() ? 0 : ids.front()}, {"title", title},
            {"type",type}, {"container",container}, {"category",collections[int(item.kind)]}};
}

json Wiki::Catalog::group(const Group& g) const {
    return {{"group", g.id}, {"title", g.title}, {"category","groups"},
            {"count", g.records.size()}, {"available",g.available}};
}

json Wiki::Catalog::article(size_t i) const {
    auto out = object(i);
    const auto& row = records[i];
    out["uid"] = row.uid;
    out["dataId"] = row.data_id;
    out["pack"] = core::content_root_file_id + (row.key >> 32);
    out["nameId"] = row.name;
    out["supplemented"] = names[i].supplemented;
    if (auto t = lookup(row.description)) out["description"] = utf8(t->value);
    if (auto t = lookup(row.note)) out["note"] = utf8(t->value);
    for (auto [header,type] : chat_types)
        if (row.type == type) out["chat"] = chat::encode_basic(header, row.data_id);
    auto files = json::array();
    for (auto file : row.files) {
        auto base = get_by_base_id(dat, file);
        if (!base || base >= media.size()) continue;
        auto entry = asset(base);
        entry["file"] = file;
        files.push_back(std::move(entry));
        if (files.size() == 96) break;
    }
    out["assets"] = std::move(files);
    out["fileCount"] = row.files.size();
    auto related = json::array();
    uint64_t map = UINT64_MAX;
    for (auto key : row.links) {
        auto target = find(key);
        if (target == records.size()) continue;
        if ((row.type == 52 || row.type == 63) && records[target].type == 45) map = key;
        related.push_back(object(target));
        if (related.size() >= 60) break;
    }
    out["links"] = std::move(related);
    auto incoming = json::array(), places = json::array();
    for (auto other : order) {
        const auto& links = records[other].links;
        if (incoming.size() < 60 && std::binary_search(links.begin(), links.end(), row.key))
            incoming.push_back(object(other));
        if (map != UINT64_MAX && other != i && places.size() < 48 && !names[other].title.empty() &&
            (records[other].type == 52 || records[other].type == 63) &&
            std::binary_search(links.begin(), links.end(), map)) places.push_back(object(other));
    }
    out["incoming"] = std::move(incoming);
    out["places"] = std::move(places);
    return out;
}

Response Wiki::Catalog::route(Query& query) const {
    const auto page = query.contains("page") ? number(query["page"]) : 1;
    const auto& q = query["q"];
    auto filter = query["category"];
    if (!page || q.size() > 512 || filter.size() > 32 ||
        (filter.starts_with("c") && filter != category(number(filter.substr(1)))))
        return Response::error(400, "Invalid search or page");
    const auto needle = fold(core::bytes_to_wide({q.begin(), q.end()}));
    const auto id = number(needle);
    const auto file = needle.starts_with("file:") ? number(needle.substr(5)) : id;
    const auto base = needle.starts_with("base:") ? number(needle.substr(5)) : id;
    const auto logical = needle.starts_with("asset:") ? number(needle.substr(6)) : id;
    auto matches = [&](const std::string& value) { return value.find(needle) != value.npos; };
    json result = {{"summary",summary}};
    if (query.contains("entry")) {
        auto& s = query["entry"];
        uint64_t key;
        const auto end = s.data() + s.size();
        auto parsed = std::from_chars(s.data(), end, key);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return Response::error(400, "Invalid entry");
        const auto i = find(key);
        if (i == records.size()) return Response::error(404, "Record not found in this archive");
        result["article"] = article(i);
        return reply(result);
    }
    if (query.contains("asset")) {
        const auto n = number(query["asset"]);
        const auto ids = get_by_file_id(dat, n);
        if (!n || ids.empty()) return Response::error(404, "File not found");
        auto detail = asset(n);
        auto links = json::array();
        for (auto other : order) {
            const auto& row = records[other];
            if (std::any_of(ids.begin(), ids.end(), [&](auto f) {
                return std::binary_search(row.files.begin(), row.files.end(), f);
            })) links.push_back(object(other));
            if (links.size() >= 60) break;
        }
        detail["incoming"] = std::move(links);
        auto refs = json::array();
        for (const auto& g : groups) {
            auto it = std::find_if(g.records.begin(), g.records.end(), [&](const auto& r) {
                return std::binary_search(ids.begin(), ids.end(), r.file_id);
            });
            if (it == g.records.end()) continue;
            auto ref = group(g);
            ref["logical"] = it->asset_id;
            refs.push_back(std::move(ref));
        }
        detail["groups"] = std::move(refs);
        result["article"] = std::move(detail);
        return reply(result);
    }
    Page list{(page-1) * page_size};
    std::optional<uint32_t> chat_id;
    if (q.starts_with("[&") && q.ends_with(']') && query["group"].empty()) {
        const auto decoded = chat::decode(q);
        if (decoded.ok && decoded.primary_id) {
            for (auto [header,type] : chat_types) {
                if (header != decoded.header || (!filter.empty() && filter != category(type))) continue;
                filter = category(type);
                chat_id = decoded.primary_id;
            }
        }
    }
    const auto group_id = number(query["group"]);
    if (!query["group"].empty() && !group_id) return Response::error(400, "Invalid group");
    if (group_id || needle.starts_with("asset:")) {
        if (!group_id && !logical) return Response::error(400, "Expected an asset ID");
        for (const auto& g : groups) {
            if (group_id && g.id != group_id) continue;
            if (group_id) result["group"] = group(g);
            for (const auto& r : g.records) {
                if (!group_id && logical != r.asset_id) continue;
                const auto n = get_by_base_id(dat, r.file_id);
                if (n >= media.size()) continue;
                const auto& m = media[n];
                if (!filter.empty() && filter != collections[int(m.kind)]) continue;
                if (!needle.empty() && logical != r.asset_id && file != r.file_id &&
                    !(base && base == n) && (m.owner == UINT32_MAX || !matches(names[m.owner].search))) continue;
                if (!list.take()) continue;
                auto item = n ? asset(n) : json{{"title","Missing from Gw2.dat"}};
                item["file"] = r.file_id;
                item["logical"] = r.asset_id;
                item["source"] = g.title;
                list.items.push_back(std::move(item));
            }
        }
        if (group_id && !result.contains("group")) return Response::error(404, "Unknown asset group");
    } else if (needle.empty() && filter.empty()) {
        // Feature actual readable records, with no dependency on a particular build.
        auto featured = json::array();
        for (uint32_t type : {386, 14, 23, 30, 68, 77, 35, 66, 52}) {
            for (auto i : order) {
                const auto& r = records[i];
                if (r.type != type || names[i].title.empty() || names[i].title.size() > 45 ||
                    !lookup(r.description) || !get_by_base_id(dat, r.icon)) continue;
                auto item = object(i);
                item["description"] = utf8(lookup(r.description)->value);
                featured.push_back(std::move(item));
                break;
            }
            if (featured.size() >= 4) break;
        }
        result["featured"] = std::move(featured);
        return reply(result);
    } else {
        if (filter.empty() || filter.starts_with("c")) {
            // Prefer exact names to partial names, then mentions in descriptions.
            const auto type = filter.empty() ? 0u : number(filter.substr(1));
            std::vector<uint32_t> partial, mentions;
            auto add = [&](uint32_t i) {
                if (list.take()) {
                    auto entry = object(i);
                    if (auto desc = lookup(records[i].description)) entry["description"] = utf8(desc->value);
                    list.items.push_back(std::move(entry));
                }
            };
            for (auto i : order) {
                const auto& row = records[i];
                if (!filter.empty() && row.type != type) continue;
                if (chat_id) {
                    if (row.data_id == *chat_id) add(i);
                    continue;
                }
                const auto& name = names[i].search;
                if (needle.empty() || name == needle ||
                    (id && (id == row.data_id || id == row.uid || id == row.name))) add(i);
                else if (matches(name)) partial.push_back(i);
                else {
                    auto contains = [&](uint32_t text) {
                        auto t = lookup(text);
                        return t && matches(t->search);
                    };
                    if (contains(row.description) || contains(row.note)) mentions.push_back(i);
                }
            }
            for (auto i : partial) add(i);
            for (auto i : mentions) add(i);
        }
        if (filter.empty() || filter == "groups") {
            for (const auto& g : groups)
                if ((matches(g.search) || g.id == id) && list.take()) list.items.push_back(group(g));
        }
        if (filter.empty() || filter == "text") {
            for (const auto& t : texts) {
                if (!matches(t.search) && !(id && t.id == id)) continue;
                if (list.take()) list.items.push_back({{"category","text"}, {"title",utf8(t.value)},
                    {"textId",t.id}, {"slot",t.slot}, {"table",t.base}});
            }
        }
        if (filter.empty() || (filter != "text" && filter != "groups" && !filter.starts_with("c"))) {
            for (const auto& f : dat.mft_base_id_data_list) {
                const auto& m = media[f.base_id];
                if (!filter.empty() && filter != collections[int(m.kind)]) continue;
                if (!needle.empty() && f.base_id != base &&
                    !(file && std::binary_search(f.file_id.begin(), f.file_id.end(), file)) &&
                    (m.owner == UINT32_MAX || !matches(names[m.owner].search))) continue;
                if (list.take()) list.items.push_back(asset(f.base_id));
            }
        }
    }
    result["items"] = std::move(list.items);
    result["total"] = list.total;
    result["pageSize"] = page_size;
    result["page"] = page;
    return reply(result);
}

Wiki::Wiki() = default;
Wiki::~Wiki() = default;

Response Wiki::handle(Gw2Dat& dat, const db::BrowserIndex& index, Query query) {
    if (!catalog) {
        catalog = std::make_unique<Catalog>(dat, index, *this);
        catalog->worker = std::async(std::launch::async, [this] { catalog->build(); });
    }
    auto& worker = catalog->worker;
    if (worker.valid()) {
        if (worker.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return reply({{"loading", catalog->stage.load()}});
        try { worker.get(); }
        catch (const std::exception&) {
            catalog.reset();
            return Response::error(500, "Could not build the wiki. Check the archive and try again.");
        }
    }
    return catalog->route(query);
}

} // namespace castlemist::web

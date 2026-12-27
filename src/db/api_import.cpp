#include "castlemist/db/api_import.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/gw2dat.h"

#include <sqlite3.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace castlemist::db {
namespace {
namespace fs = std::filesystem;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

Statement prepare(sqlite3* db, const char* sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
    return Statement(st, sqlite3_finalize);
}

bool step(sqlite3_stmt* st) {
    int rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) return true;
    if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(st)));
    sqlite3_reset(st);
    return false;
}

void exec(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
}

using Json = nlohmann::json;

// Only these endpoints have verified numeric cntc data IDs. Other endpoints
// use their path as the type, so e.g. specialization 1 cannot join item 1.
constexpr struct { int type; std::string_view name; } endpoints[] = {
    {66, "skins"}, {35, "items"}, {51, "outfits"}, {302, "mounts/skins"},
    {64, "skills"}, {0, "achievements"}, {45, "maps"}, {9, "colors"},
    {30, "homestead/decorations"}
};

uint32_t render_id(std::string_view url) {
    if (!url.starts_with("https://render.guildwars2.com/file/") &&
        !url.starts_with("http://render.guildwars2.com/file/")) return 0;
    url = url.substr(0, url.find_first_of("?#"));
    url.remove_prefix(url.rfind('/') + 1);
    uint32_t id = 0;
    auto [end, ec] = std::from_chars(url.data(), url.data() + url.size(), id);
    std::string_view ext(end, url.data() + url.size());
    return ec == std::errc{} && (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".dds") ? id : 0;
}

std::string field(const Json& obj, const char* key) {
    auto it = obj.find(key);
    return it != obj.end() && it->is_string() ? it->get<std::string>() : "";
}

// Specializations carry one profession, skills may list several. Keep the
// qualifier separate from the original name and from the asset's role.
std::string name_suffix(const Json& obj, const std::string& name) {
    std::string suffix;
    auto add = [&](const std::string& value) {
        if (value.empty() || value == name) return;
        auto tag = " [" + value + "]";
        if (suffix.find(tag) == std::string::npos) suffix += tag;
    };
    add(field(obj, "profession"));
    auto professions = obj.find("professions");
    if (professions != obj.end() && professions->is_array())
        for (const auto& value : *professions)
            if (value.is_string()) add(value.get_ref<const std::string&>());
    return suffix;
}

// Keep array positions and nested names (e.g. mastery levels). Public IDs
// such as minor_traits[] are not archive file IDs.
void collect_images(const Json& node, const std::string& path, const std::string& name,
                    std::vector<std::pair<uint32_t, std::string>>& images) {
    if (node.is_string()) {
        if (auto id = render_id(node.get_ref<const std::string&>()))
            images.emplace_back(id, name.empty() ? path : path + " - " + name);
    } else if (node.is_structured()) {
        auto nested = path.empty() ? "" : field(node, "name");
        if (nested.empty()) nested = name;
        for (auto& [key, child] : node.items())
            collect_images(child, path.empty() ? key : path + "." + key, nested, images);
    }
}

void bind_text(sqlite3_stmt* st, int index, std::string_view value) {
    if (sqlite3_bind_text(st, index, value.data(), int(value.size()), SQLITE_TRANSIENT) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(st)));
}

// Commerce dumps can be hundreds of MB of prices. Scan unknown endpoints
// with bounded memory before allocating a JSON document.
bool contains_render_url(std::ifstream& stream) {
    constexpr std::string_view host = "render.guildwars2.com";
    std::array<char, 65536> buf;
    size_t overlap = 0;
    while (stream) {
        stream.read(buf.data() + overlap, buf.size() - overlap);
        size_t n = overlap + stream.gcount();
        if (std::string_view(buf.data(), n).find(host) != std::string_view::npos) return true;
        if (!stream) break;
        overlap = std::min(n, host.size() - 1);
        std::copy_n(buf.data() + n - overlap, overlap, buf.data());
    }
    return false;
}

void read_dump(sqlite3* db, fs::path dir) {
    if (fs::is_directory(dir / "gw2_data")) dir /= "gw2_data";
    auto insert = prepare(db, "INSERT OR REPLACE INTO api_objects VALUES(?,?,?,?,?,?,?,?)");
    auto image = prepare(db, "INSERT OR IGNORE INTO images VALUES(?,?,?,?)");
    int total = 0;
    std::vector<fs::path> paths;
    for (const auto& file : fs::recursive_directory_iterator(dir))
        if (file.is_regular_file() && file.path().extension() == ".json" &&
            !file.path().filename().string().starts_with('_')) paths.push_back(file.path());
    std::sort(paths.begin(), paths.end());
    for (const auto& path : paths) {
        auto relative = path.lexically_relative(dir).replace_extension().generic_string();
        if (relative.starts_with("data/")) relative.erase(0, 5);
        if (relative.starts_with("skins/") || relative == "all_skins") relative = "skins";
        for (auto pos = relative.find("__"); pos != std::string::npos; pos = relative.find("__"))
            relative.replace(pos, 2, "/");
        int type = -1;
        for (const auto& ep : endpoints) if (relative == ep.name) type = ep.type;

        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        const auto size = stream.tellg();
        if (size < 0) throw std::runtime_error("Cannot read " + path.string());
        stream.seekg(0);
        if (type < 0) {
            if (!contains_render_url(stream)) {
                if (stream.bad()) throw std::runtime_error("Cannot read " + path.string());
                continue;
            }
            stream.clear();
            stream.seekg(0);
        }
        if (size > 256 * 1024 * 1024) throw std::runtime_error("JSON too large: " + path.string());
        std::string json(size_t(size), '\0');
        if (!stream.read(json.data(), size)) throw std::runtime_error("Cannot read " + path.string());
        // Materialize one object at a time, particularly for items.json.
        auto rows = prepare(db, R"(
            SELECT value FROM json_each(CASE json_type(?1) WHEN 'object' THEN json_array(json(?1)) ELSE ?1 END)
            WHERE type='object'
        )");
        if (sqlite3_bind_text(rows.get(), 1, json.data(), int(json.size()), SQLITE_STATIC) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
        int row = 0;
        while (step(rows.get())) {
            ++row;
            auto obj = Json::parse(reinterpret_cast<const char*>(sqlite3_column_text(rows.get(), 0)));
            const auto id = obj.find("id");
            const bool numeric = id != obj.end() && id->is_number_unsigned() && *id <= UINT32_MAX;
            if (type >= 0 && (!numeric || *id == 0)) continue;
            auto name = field(obj, "name");
            std::vector<std::pair<uint32_t, std::string>> images;
            collect_images(obj, "", "", images);
            if (images.empty() && (type < 0 || name.empty())) continue;
            auto key = field(obj, "id");
            if (key.empty()) key = numeric ? id->dump() : "#" + std::to_string(row);
            if (name.empty()) name = relative + " " + key;
            auto bind_key = [&](sqlite3_stmt* st) {
                if (type >= 0) sqlite3_bind_int(st, 1, type);
                else bind_text(st, 1, relative);
                if (numeric) sqlite3_bind_int64(st, 2, id->get<uint32_t>());
                else bind_text(st, 2, key);
            };
            auto st = insert.get();
            bind_key(st);
            bind_text(st, 3, name);
            auto skin = obj.find("default_skin");
            sqlite3_bind_int64(st, 4, type == 35 && skin != obj.end() && skin->is_number_unsigned() &&
                                        *skin <= UINT32_MAX ? skin->get<uint32_t>() : 0);
            bind_text(st, 5, relative);
            if (type == 9) bind_text(st, 6, obj.dump());
            else if (type == 302 && obj.contains("dye_slots") && obj["dye_slots"].is_array())
                bind_text(st, 6, Json{{"default", obj["dye_slots"]}}.dump());
            else if (type == 66 && obj.contains("details") && obj["details"].contains("dye_slots"))
                bind_text(st, 6, obj["details"]["dye_slots"].dump());
            else sqlite3_bind_null(st, 6);
            // Preserve the equipment class. Model files alone cannot distinguish
            // a back piece from a weapon, or a shield from a sword.
            auto kind = type == 51 ? "Outfit" : field(obj, "type");
            if ((kind == "Armor" || kind == "Weapon") && obj.contains("details"))
                kind += "/" + field(obj["details"], "type");
            if (type == 35 || type == 66 || type == 51) bind_text(st, 7, kind);
            else sqlite3_bind_null(st, 7);
            bind_text(st, 8, name_suffix(obj, name));
            step(st);
            ++total;
            for (const auto& [file, role] : images) {
                bind_key(image.get());
                sqlite3_bind_int64(image.get(), 3, file);
                bind_text(image.get(), 4, role);
                step(image.get());
            }
        }
    }
    if (!total) throw std::runtime_error("No usable API records in the selected folder.");
}

void read_archive(sqlite3* db) {
    auto needed = prepare(db, "SELECT 1 FROM api_objects WHERE typeof(type)='integer' LIMIT 1");
    if (!step(needed.get())) return;
    needed.reset();
    Gw2Dat dat;
    auto meta = prepare(db, "SELECT value FROM meta WHERE key='dat_path'");
    if (!step(meta.get()) || !sqlite3_column_text(meta.get(), 0)) throw std::runtime_error("Missing index archive path");
    load_dat_file(dat, reinterpret_cast<const char*>(sqlite3_column_text(meta.get(), 0)));
    meta.reset();
    auto entries = prepare(db, "SELECT base_id,offset,size,crc,comp_flag FROM entries WHERE container='cntc'");
    std::vector<uint32_t> files;
    auto add = prepare(db, "INSERT OR IGNORE INTO refs VALUES(?,?,?)");
    while (step(entries.get())) {
        auto col = [&](int i) { return uint64_t(sqlite3_column_int64(entries.get(), i)); };
        if (!col(0) || col(0) > dat.mft_data_list.size()) throw std::runtime_error("Invalid cntc index entry");
        const auto& e = dat.mft_data_list[col(0) - 1];
        if (e.offset != col(1) || e.size != col(2) || e.crc != col(3) || e.compression_flag != col(4))
            throw std::runtime_error("Gw2.dat has changed. Update the archive index before importing.");
        auto bytes = cmp::decode_archive_payload(read_entry_bytes(dat.file_info.file_path, e), e.extra_bytes());
        auto pack = core::read_content_pack(bytes);
        if (!pack.valid) throw std::runtime_error("Invalid cntc pack at base ID " + std::to_string(col(0)));
        if (!pack.files.empty()) files = std::move(pack.files);
        for (auto& obj : pack.records) {
            if (!obj.data_id) continue;
            for (auto endpoint : endpoints) {
                if (obj.type != uint32_t(endpoint.type)) continue;
                for (auto index : obj.file_indices) {
                    sqlite3_bind_int(add.get(), 1, endpoint.type);
                    sqlite3_bind_int64(add.get(), 2, obj.data_id);
                    sqlite3_bind_int64(add.get(), 3, index);
                    step(add.get());
                }
            }
        }
    }
    if (files.empty()) throw std::runtime_error("No shared cntc file table. Load a complete Gw2.dat index.");
    auto file = prepare(db, "INSERT INTO shared VALUES(?,?)");
    for (size_t i = 0; i < files.size(); ++i) {
        if (!files[i]) continue;
        sqlite3_bind_int64(file.get(), 1, i);
        sqlite3_bind_int64(file.get(), 2, files[i]);
        step(file.get());
    }
}
} // namespace

bool import_api(const fs::path& index, const fs::path& dump, std::string& report) {
    try {
        sqlite3* raw = nullptr;
        int rc = sqlite3_open_v2(reinterpret_cast<const char*>(index.u8string().c_str()), &raw,
                                 SQLITE_OPEN_READWRITE, nullptr);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection(raw, sqlite3_close);
        if (rc != SQLITE_OK) throw std::runtime_error("Cannot open the existing index for writing");
        sqlite3_busy_timeout(raw, 3000);
        // Closing the connection rolls back the transaction on any exception.
        exec(raw, R"(
            BEGIN IMMEDIATE;
            DROP TABLE IF EXISTS api_assets;
            DROP TABLE IF EXISTS api_objects;
            CREATE TABLE api_objects(type, data_id, name TEXT NOT NULL, skin_id,
                endpoint TEXT NOT NULL, dyes TEXT, equipment_kind TEXT, name_suffix TEXT NOT NULL,
                PRIMARY KEY(type,data_id)) WITHOUT ROWID;
            CREATE TABLE api_assets(type, data_id, file_id INTEGER, role TEXT NOT NULL,
                PRIMARY KEY(type,data_id,file_id,role)) WITHOUT ROWID;
            CREATE TEMP TABLE images(type, data_id, file_id INTEGER, role TEXT,
                PRIMARY KEY(type,data_id,file_id,role)) WITHOUT ROWID;
            CREATE TEMP TABLE refs(type, data_id, idx INTEGER,
                PRIMARY KEY(type,data_id,idx)) WITHOUT ROWID;
            CREATE TEMP TABLE shared(idx INTEGER PRIMARY KEY, file_id INTEGER);
        )");
        read_dump(raw, dump);
        read_archive(raw);
        exec(raw, R"(
            INSERT OR IGNORE INTO api_assets
                SELECT i.* FROM images i JOIN file_ids USING(file_id)
                JOIN entries e USING(base_id) WHERE e.type IN ('texture','dds','png','jpeg');
            INSERT OR IGNORE INTO api_assets
                SELECT type,data_id,file_id,'' FROM api_objects JOIN refs USING(type,data_id)
                JOIN shared USING(idx) JOIN file_ids USING(file_id)
                WHERE NOT EXISTS (SELECT 1 FROM images i WHERE i.type=api_objects.type
                    AND i.data_id=api_objects.data_id AND i.file_id=shared.file_id);
            INSERT OR IGNORE INTO api_assets
                SELECT o.type,o.data_id,f.file_id,'' FROM api_objects o
                CROSS JOIN refs r ON r.type=66 AND r.data_id=o.skin_id
                JOIN shared s USING(idx) JOIN file_ids f USING(file_id)
                JOIN entries e USING(base_id) WHERE o.type=35 AND e.container='MODL';
            CREATE INDEX api_by_file ON api_assets(file_id);
        )");
        auto stats = prepare(raw, R"(
            SELECT (SELECT count(*) FROM api_objects),count(DISTINCT base_id),
                count(DISTINCT CASE WHEN container='MODL' AND EXISTS
                    (SELECT 1 FROM chunks c WHERE c.base_id=e.base_id AND c.fourcc='GEOM') THEN base_id END)
            FROM api_assets JOIN file_ids USING(file_id) JOIN entries e USING(base_id)
        )");
        if (!step(stats.get()) || !sqlite3_column_int(stats.get(), 1))
            throw std::runtime_error("No assets matched this archive");
        auto n = [&](int i) { return std::to_string(sqlite3_column_int(stats.get(), i)); };
        report = n(0) + " API records, " + n(1) + " named MFT entries, " + n(2) + " models with geometry";
        stats.reset();
        exec(raw, "COMMIT");
        return true;
    } catch (const std::exception& e) {
        report = e.what();
        return false;
    }
}
} // namespace castlemist::db

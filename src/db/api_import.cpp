#include "castlemist/db/api_import.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/gw2dat.h"

#include <sqlite3.h>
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

uint32_t icon_id(const unsigned char* text) {
    if (!text) return 0;
    std::string_view url(reinterpret_cast<const char*>(text));
    if (!url.starts_with("https://render.guildwars2.com/file/")) return 0;
    url.remove_prefix(url.rfind('/') + 1);
    uint32_t id = 0;
    auto [end, ec] = std::from_chars(url.data(), url.data() + url.size(), id);
    return ec == std::errc{} && std::string_view(end, url.data() + url.size()) == ".png" ? id : 0;
}

// Keep the endpoint with the numeric ID. The same ID can name many unrelated
// objects. These are the public dataId mappings in upstream content_kind().
constexpr struct { int type; const char* path; } endpoints[] = {
    {66, "skins/all_skins.json"}, {35, "data/items.json"}, {51, "data/outfits.json"},
    {302, "data/mounts__skins.json"}, {64, "data/skills.json"}, {0, "data/achievements.json"},
    {45, "data/maps.json"}
};

void read_dump(sqlite3* db, fs::path dir) {
    if (fs::is_directory(dir / "gw2_data")) dir /= "gw2_data";
    auto insert = prepare(db, "INSERT OR REPLACE INTO api_objects VALUES(?,?,?,?,?)");
    int total = 0;
    for (auto [type, file] : endpoints) {
        fs::path path = dir / file;
        if (type == 66 && !fs::exists(path)) path = dir / "data/skins.json";
        if (!fs::exists(path)) continue;
        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        auto size = stream.tellg();
        if (size <= 0 || size > 256 * 1024 * 1024) throw std::runtime_error(std::string("Invalid size: ") + file);
        std::string json(size_t(size), '\0');
        stream.seekg(0);
        if (!stream.read(json.data(), size)) throw std::runtime_error(std::string("Cannot read ") + file);
        auto rows = prepare(db, R"(
            SELECT json_extract(value,'$.id'), json_extract(value,'$.name'),
                   json_extract(value,'$.default_skin'), json_extract(value,'$.icon')
            FROM json_each(?) WHERE typeof(key)='integer' AND type='object'
        )");
        if (sqlite3_bind_text(rows.get(), 1, json.data(), int(json.size()), SQLITE_STATIC) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
        int count = 0;
        while (step(rows.get())) {
            auto id = sqlite3_column_int64(rows.get(), 0);
            if (sqlite3_column_type(rows.get(), 0) != SQLITE_INTEGER || id <= 0 || id > UINT32_MAX ||
                sqlite3_column_type(rows.get(), 1) != SQLITE_TEXT || !sqlite3_column_bytes(rows.get(), 1)) continue;
            auto st = insert.get();
            sqlite3_bind_int(st, 1, type);
            sqlite3_bind_int64(st, 2, id);
            sqlite3_bind_value(st, 3, sqlite3_column_value(rows.get(), 1));
            sqlite3_bind_int64(st, 4, type == 35 ? sqlite3_column_int64(rows.get(), 2) : 0);
            sqlite3_bind_int64(st, 5, icon_id(sqlite3_column_text(rows.get(), 3)));
            step(st);
            ++count;
        }
        if (!count) throw std::runtime_error(std::string("No named records in ") + file);
        total += count;
    }
    if (!total) throw std::runtime_error("Select gw2_data containing skins/all_skins.json or data/items.json.");
}

void read_archive(sqlite3* db) {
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
        auto bytes = cmp::decode_entry(read_entry_bytes(dat.file_info.file_path, e), e.compression_flag != 0);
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
            CREATE TABLE api_objects(type INTEGER, data_id INTEGER, name TEXT NOT NULL, skin_id INTEGER,
                icon INTEGER, PRIMARY KEY(type,data_id)) WITHOUT ROWID;
            CREATE TABLE api_assets(type INTEGER, data_id INTEGER, file_id INTEGER,
                PRIMARY KEY(type,data_id,file_id)) WITHOUT ROWID;
            CREATE TEMP TABLE refs(type INTEGER, data_id INTEGER, idx INTEGER,
                PRIMARY KEY(type,data_id,idx)) WITHOUT ROWID;
            CREATE TEMP TABLE shared(idx INTEGER PRIMARY KEY, file_id INTEGER);
        )");
        read_dump(raw, dump);
        read_archive(raw);
        exec(raw, R"(
            INSERT OR IGNORE INTO api_assets
                SELECT type,data_id,file_id FROM api_objects JOIN refs USING(type,data_id)
                JOIN shared USING(idx) JOIN file_ids USING(file_id);
            INSERT OR IGNORE INTO api_assets
                SELECT o.type,o.data_id,f.file_id FROM api_objects o
                CROSS JOIN refs r ON r.type=66 AND r.data_id=o.skin_id
                JOIN shared s USING(idx) JOIN file_ids f USING(file_id)
                JOIN entries e USING(base_id) WHERE o.type=35 AND e.container='MODL';
            INSERT OR IGNORE INTO api_assets
                SELECT o.type,o.data_id,o.icon FROM api_objects o JOIN file_ids f ON f.file_id=o.icon
                JOIN entries e USING(base_id) WHERE e.type IN ('texture','dds','png','jpeg');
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

#include "castlemist/db/manifest_import.h"
#include "castlemist/native/gw2dat.h"

#include <sqlite3.h>

#include <initializer_list>
#include <memory>
#include <stdexcept>

namespace castlemist::db {
namespace {

std::vector<uint8_t> read_file(Gw2Dat& dat, uint32_t file_id) {
    const auto slot = get_by_base_id(dat, file_id);
    if (!slot || slot > dat.mft_data_list.size())
        throw std::runtime_error("Missing Local.dat manifest file " + std::to_string(file_id));
    return read_archive_entry(dat.file_info.file_path, dat.mft_data_list[slot - 1]);
}

void exec(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
}

using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
Statement prepare(sqlite3* db, const char* sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
    return Statement(st, sqlite3_finalize);
}

void insert(const Statement& stmt, std::initializer_list<sqlite3_int64> values,
            const wchar_t* name = nullptr) {
    auto* st = stmt.get();
    int i = 1;
    for (auto value : values)
        if (sqlite3_bind_int64(st, i++, value) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(st)));
    if (name && sqlite3_bind_text16(st, i, name, -1, SQLITE_TRANSIENT) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(st)));
    if (sqlite3_step(st) != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(st)));
    sqlite3_reset(st);
}

// IDs from the manifest are logical asset IDs and versioned file IDs. Only
// file_ids can supply the archive-specific base_id that CastleMist displays.
constexpr auto schema = R"(
    DROP VIEW IF EXISTS manifest_assets;
    DROP TABLE IF EXISTS manifest_streams;
    DROP TABLE IF EXISTS manifest_records;
    DROP TABLE IF EXISTS asset_manifests;
    CREATE TABLE asset_manifests(
        manifest_id INTEGER PRIMARY KEY, file_id INTEGER, build_id INTEGER,
        size INTEGER, flags INTEGER, total_record_size INTEGER,
        record_count INTEGER, stream_count INTEGER, name TEXT NOT NULL);
    CREATE TABLE manifest_records(
        manifest_id INTEGER, asset_id INTEGER, file_id INTEGER, size INTEGER, flags INTEGER,
        PRIMARY KEY(manifest_id,asset_id)) WITHOUT ROWID;
    CREATE TABLE manifest_streams(
        manifest_id INTEGER, parent_asset_id INTEGER, stream_asset_id INTEGER,
        PRIMARY KEY(manifest_id,parent_asset_id,stream_asset_id)) WITHOUT ROWID;
    CREATE VIEW manifest_assets AS
        SELECT m.name, m.build_id, r.*, f.base_id
        FROM asset_manifests m JOIN manifest_records r USING(manifest_id)
        LEFT JOIN file_ids f ON f.file_id=r.file_id;
)";

void read_children(sqlite3* db, Gw2Dat& dat, const core::AssetManifest& root) {
    auto manifest = prepare(db, "INSERT INTO asset_manifests VALUES(?,?,?,?,?,?,?,?,?)");
    auto record = prepare(db, "INSERT INTO manifest_records VALUES(?,?,?,?,?)");
    auto stream = prepare(db, "INSERT INTO manifest_streams VALUES(?,?,?)");
    for (const auto& group : root.groups) {
        auto child = read_manifest_group(dat, root.build, group);
        insert(manifest, {group.id, group.file_id, root.build, group.size, group.flags,
                          static_cast<sqlite3_int64>(child.total_size),
                          static_cast<sqlite3_int64>(child.records.size()),
                          static_cast<sqlite3_int64>(child.streams.size())}, group.name.c_str());
        for (const auto& r : child.records)
            insert(record, {group.id, r.asset_id, r.file_id, r.size, r.flags});
        for (const auto& link : child.streams)
            insert(stream, {group.id, link.parent, link.stream});
    }
}

} // namespace

core::AssetManifest read_manifest_root(Gw2Dat& local) {
    auto root = core::parse_manifest(read_file(local, 4101));
    if (!root.directory || !root.build || root.groups.empty())
        throw std::runtime_error("Invalid Local.dat root manifest");
    return root;
}

core::AssetManifest read_manifest_group(Gw2Dat& local, uint32_t build, const core::ManifestGroup& group) {
    if (!group.id || !group.file_id || get_by_base_id(local, group.id) != get_by_base_id(local, group.file_id))
        throw std::runtime_error("Incomplete Local.dat manifest " + std::to_string(group.id));
    auto bytes = read_file(local, group.file_id);
    auto child = core::parse_manifest(bytes);
    if (child.directory || child.build != build || bytes.size() != group.size)
        throw std::runtime_error("Manifest build or size mismatch for " + std::to_string(group.id));
    return child;
}

bool import_manifests(const std::string& index, const std::string& local_dat, std::string& report) {
    try {
        Gw2Dat dat;
        load_dat_file(dat, local_dat);
        auto root = read_manifest_root(dat);
        sqlite3* db = nullptr;
        int rc = sqlite3_open_v2(index.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection(db, sqlite3_close);
        if (rc != SQLITE_OK) throw std::runtime_error("Cannot open the existing index for writing");
        sqlite3_busy_timeout(db, 3000);
        // Close on error rolls back both schema and data, including a previous import.
        exec(db, "BEGIN IMMEDIATE; SELECT e.base_id,f.file_id FROM entries e JOIN file_ids f USING(base_id) LIMIT 1;");
        exec(db, schema);
        read_children(db, dat, root);
        exec(db, "CREATE INDEX ix_manifest_file ON manifest_records(file_id);");
        auto stats = prepare(db, R"(
            SELECT count(*),sum(record_count),sum(stream_count),
                   (SELECT count(*) FROM manifest_records r JOIN file_ids f USING(file_id))
            FROM asset_manifests
        )");
        if (sqlite3_step(stats.get()) != SQLITE_ROW || !sqlite3_column_int64(stats.get(), 3))
            throw std::runtime_error("No manifest files matched this archive index");
        auto n = [&](int col) { return std::to_string(sqlite3_column_int64(stats.get(), col)); };
        report = "Build " + std::to_string(root.build) + ", " + n(0) +
                 " manifests, " + n(3) + " of " + n(1) + " records matched, " + n(2) + " stream links";
        stats.reset();
        exec(db, "COMMIT");
        return true;
    } catch (const std::exception& e) {
        report = e.what();
        return false;
    }
}

} // namespace castlemist::db

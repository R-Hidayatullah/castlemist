#include "castlemist/db/index_db.h"
#include "castlemist/db/browser_index.h"

#include "sqlite3.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <windows.h>

namespace castlemist::db {
namespace {

sqlite3* g_db = nullptr;
std::wstring g_path;
// True when the open DB has the canonical `uncompressed_size` column (added to the
// gw2index schema later); older indexes only have `size_final`, which holds the
// same value, so queries fall back to it rather than failing.
bool g_has_usize_col = false;
bool g_archive_names = false;

// Shared by the list, search and details. The live index supplies API names.
// A snapshot's API import may be older or missing entirely.
constexpr const char* archive_labels = R"(
    SELECT r.base_id, l.name, 'cntc' AS source, r.type, r.data_id, r.text_id, r.file_id,
           CASE r.type WHEN 66 THEN 0 WHEN 302 THEN 1 ELSE 2 END AS priority
    FROM recovered.refs r JOIN recovered.localized l USING(text_id)
    WHERE l.name <> ''
    UNION ALL
    SELECT base_id, mesh_tokens, 'mesh', NULL, NULL, NULL, NULL, 3
    FROM recovered.hints WHERE mesh_tokens <> ''
    UNION ALL
    SELECT base_id, material_names, 'material', NULL, NULL, NULL, NULL, 4
    FROM recovered.hints WHERE material_names <> ''
)";

bool attach_archive_names(sqlite3* connection, const std::filesystem::path& index) {
    auto path = index.parent_path() / L"gw2_names.db";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(connection, "ATTACH DATABASE ? AS recovered", -1, &st, nullptr) != SQLITE_OK)
        return false;
    sqlite3_bind_text16(st, 1, path.c_str(), -1, SQLITE_TRANSIENT);
    bool attached = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    if (!attached) return false;

    // Base IDs belong to one particular archive. Ignore incomplete catalogs
    // and catalogs from another installation or patch.
    const std::string check = std::string(R"(
        SELECT 1 WHERE 3 = (
            SELECT count(DISTINCT m.key) FROM main.meta m JOIN recovered.meta r
              ON m.key=r.key AND m.value=r.value
            WHERE m.key IN ('dat_path','dat_size','mft_entries')
        ) AND EXISTS (SELECT 1 FROM ()") + archive_labels + "))";
    bool ok = sqlite3_prepare_v2(connection, check.c_str(), -1, &st, nullptr) == SQLITE_OK &&
              sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    if (!ok) sqlite3_exec(connection, "DETACH DATABASE recovered", nullptr, nullptr, nullptr);
    return ok;
}

// Name of the decompressed-size column to read for this DB.
const char* usize_col() { return g_has_usize_col ? "uncompressed_size" : "size_final"; }

bool table_has_column(const char* table, const char* column, sqlite3* connection = g_db) {
    if (!connection) return false;
    char sql[128];
    std::snprintf(sql, sizeof sql, "PRAGMA table_info(%s)", table);
    sqlite3_stmt* st = nullptr;
    bool found = false;
    if (sqlite3_prepare_v2(connection, sql, -1, &st, nullptr) == SQLITE_OK) {
        while (!found && sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char* nm = sqlite3_column_text(st, 1); // 1 = column name
            if (nm && std::strcmp(reinterpret_cast<const char*>(nm), column) == 0) found = true;
        }
    }
    sqlite3_finalize(st);
    return found;
}

const char* col_text(sqlite3_stmt* st, int i) {
    const unsigned char* t = sqlite3_column_text(st, i);
    return t ? reinterpret_cast<const char*>(t) : "";
}

// Use one expression for the list, details and searches. Older dumps may
// lack the profession qualifiers, the image roles, or both.
std::string api_label(bool roles, sqlite3* connection = g_db) {
    std::string sql = "o.name";
    if (table_has_column("api_objects", "name_suffix", connection)) sql += " || o.name_suffix";
    if (roles) sql += " || CASE WHEN a.role<>'' THEN ' [' || a.role || ']' ELSE '' END";
    return sql;
}

std::vector<std::string> distinct(const char* col) {
    std::vector<std::string> out;
    if (!g_db) return out;
    char sql[128];
    std::snprintf(sql, sizeof sql,
                  "SELECT DISTINCT %s FROM entries WHERE %s IS NOT NULL AND %s != '' ORDER BY %s",
                  col, col, col, col);
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) out.emplace_back(col_text(st, 0));
    }
    sqlite3_finalize(st);
    return out;
}

} // namespace

bool open(const std::wstring& db_path, std::string& err) {
    close();
    const auto utf8 = std::filesystem::path(db_path).u8string();
    if (sqlite3_open_v2(reinterpret_cast<const char*>(utf8.c_str()), &g_db,
                        SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        err = g_db ? sqlite3_errmsg(g_db) : "sqlite open failed";
        close();
        return false;
    }
    sqlite3_exec(g_db, "PRAGMA query_only=1;", nullptr, nullptr, nullptr);
    // sanity: the entries table must exist
    sqlite3_stmt* st = nullptr;
    bool ok = sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM entries", -1, &st, nullptr) == SQLITE_OK;
    sqlite3_finalize(st);
    if (!ok) { err = "not a gw2index database (no 'entries' table)"; close(); return false; }
    g_path = db_path;
    g_has_usize_col = table_has_column("entries", "uncompressed_size");
    g_archive_names = attach_archive_names(g_db, db_path);
    return true;
}

bool open_default_index() {
    wchar_t exe[32768]{};
    if (GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe))) >= std::size(exe)) return false;
    const auto dir = std::filesystem::path(exe).parent_path();
    const std::filesystem::path name = L"dumps/index/gw2_index.db";
    std::string error;
    for (const auto& path : {dir / L"gw2_index.db", dir / L"../../.." / name,
                             dir / L"../.." / name, dir / L".." / name, dir / name, name}) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec) && open(path.wstring(), error))
            return true;
    }
    return false;
}

bool matches_archive(const std::wstring& path, uint64_t size, size_t mft_entries) {
    std::error_code ec;
    if (!g_db || !std::filesystem::equivalent(path, dat_path(), ec)) return false;
    sqlite3_stmt* st = nullptr;
    const char* sql = "SELECT key, value FROM meta WHERE key IN ('dat_size','mft_entries')";
    if (sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    // Some older indexes recorded only the path.
    int rc;
    bool matches = true;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        const auto expected = std::strcmp(col_text(st, 0), "dat_size") == 0 ? size : mft_entries;
        matches &= uint64_t(sqlite3_column_int64(st, 1)) == expected;
    }
    sqlite3_finalize(st);
    return matches && rc == SQLITE_DONE;
}

void close() {
    if (g_db) { sqlite3_close(g_db); g_db = nullptr; }
    g_path.clear();
    g_has_usize_col = false;
    g_archive_names = false;
}

bool is_open() { return g_db != nullptr; }

std::wstring index_path() { return g_path; }

HomesteadAssets homestead_assets(uint32_t mapId) {
    if (!g_db) throw std::runtime_error("Open the Gw2.dat index before loading a homestead XML.");
    std::string refs;
    if (table_has_column("api_assets", "file_id"))
        refs = R"(SELECT type, data_id, file_id, NULL AS expected_base
                  FROM api_assets WHERE type=30 OR (type=45 AND data_id=?1))";
    if (g_archive_names) {
        if (!refs.empty()) refs += " UNION ALL ";
        refs += R"(SELECT type, data_id, file_id, base_id AS expected_base FROM recovered.refs
                   WHERE type=30 OR (type=45 AND data_id=?1))";
    }
    if (refs.empty())
        throw std::runtime_error("Import the maps and homestead/decorations API data or build gw2_names.db.");

    // Join through the current index even for the matching names catalog.
    // Decoration records also reference icons and sometimes animation files.
    // Different file IDs can alias one entry. Match the offline resolver's
    // deterministic choice of the lowest file ID for each distinct base.
    const auto sql = "WITH assets AS (" + refs + R"()
        SELECT a.type, a.data_id, min(f.file_id), f.base_id
        FROM assets a JOIN file_ids f ON f.file_id=a.file_id
        JOIN entries e ON e.base_id=f.base_id
        WHERE (a.expected_base IS NULL OR a.expected_base=f.base_id)
          AND ((a.type=45 AND e.container='mapc') OR
               (a.type=30 AND e.container='MODL' AND EXISTS
                (SELECT 1 FROM chunks c WHERE c.base_id=f.base_id AND c.fourcc='GEOM')))
        GROUP BY a.type, a.data_id, f.base_id)";
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(g_db, sql.c_str(), -1, &raw, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(g_db));
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
    sqlite3_bind_int64(raw, 1, mapId);
    HomesteadAssets out;
    int rc;
    while ((rc = sqlite3_step(raw)) == SQLITE_ROW) {
        auto id = sqlite3_column_int64(raw, 1);
        auto file = sqlite3_column_int64(raw, 2);
        auto base = sqlite3_column_int64(raw, 3);
        if (id <= 0 || id > UINT32_MAX || file <= 0 || file > UINT32_MAX || base <= 0 || base > UINT32_MAX)
            throw std::runtime_error("Invalid homestead reference in archive index");
        auto& candidates = sqlite3_column_int(raw, 0) == 45 ? out.maps : out.decorations[uint32_t(id)];
        candidates.push_back({uint32_t(file), uint32_t(base)});
    }
    if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(g_db));
    return out;
}

static ApiCatalog read_catalog(sqlite3* connection, bool recovered) {
    ApiCatalog catalog;
    if (!connection) return catalog;
    sqlite3_stmt* st = nullptr;
    // A single pass for all MFT and cntc rows. Prefer a wardrobe name to one
    // of the many items which may share the model or icon.
    const bool roles = table_has_column("api_assets", "role", connection);
    std::string sql = R"(
        SELECT o.type,o.data_id,o.name,f.base_id,f.file_id,
            e.container='MODL' AND EXISTS (SELECT 1 FROM chunks c
                WHERE c.base_id=f.base_id AND c.fourcc='GEOM'),
    )";
    sql += roles ? "a.role" : "''";
    sql += table_has_column("api_objects", "equipment_kind", connection) ? ",o.equipment_kind" : ",''";
    sql += table_has_column("api_objects", "skin_id", connection) ? ",o.skin_id" : ",0";
    sql += "," + api_label(roles, connection);
    sql += R"(
        FROM api_objects o LEFT JOIN api_assets a USING(type,data_id)
        LEFT JOIN file_ids f USING(file_id) LEFT JOIN entries e USING(base_id)
        ORDER BY
    )";
    if (roles) sql += "CASE WHEN a.role LIKE '%.%' THEN 2 WHEN a.role<>'' THEN 0 ELSE 1 END,";
    sql += "o.type=66 DESC,o.type,o.data_id,7";
    if (sqlite3_prepare_v2(connection, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            bool content = sqlite3_column_type(st, 0) == SQLITE_INTEGER;
            auto type = content ? uint32_t(sqlite3_column_int64(st, 0)) : 0;
            // Existing imports store these endpoint names as TEXT. Their
            // public IDs match cntc +40 (verified against the icon slots).
            if (!content) {
                const std::string_view endpoint = col_text(st, 0);
                if (endpoint == "minis") type = 48;
                if (endpoint == "novelties") type = 410;
                content = type != 0;
            }
            auto id = content ? uint32_t(sqlite3_column_int64(st, 1)) : 0;
            auto name = static_cast<const wchar_t*>(sqlite3_column_text16(st, 2));
            if (!name || !*name) continue;
            if (content) catalog.names.try_emplace(ApiCatalog::key(type, id), name);
            if (type == 35 && sqlite3_column_int64(st, 8) > 0)
                catalog.item_skins.try_emplace(id, uint32_t(sqlite3_column_int64(st, 8)));
            auto base = uint32_t(sqlite3_column_int64(st, 3));
            if (base) {
                auto label = static_cast<const wchar_t*>(sqlite3_column_text16(st, 9));
                if (label) catalog.labels.try_emplace(base, label);
            }
            const auto file = uint32_t(sqlite3_column_int64(st, 4));
            if (type == 35 || type == 51 || type == 66 || type == 302) {
                if (std::strcmp(col_text(st, 6), "icon") == 0)
                    catalog.icons.try_emplace(ApiCatalog::key(type, id), file);
                if (type != 302 && sqlite3_column_int(st, 5)) {
                    auto skin = type == 66 ? id : uint32_t(sqlite3_column_int64(st, 8));
                    catalog.equipment.push_back({type, id, skin, file, base, col_text(st, 7)});
                    if (type == 35) catalog.item_models[id].push_back(file);
                }
            }
        }
    }
    sqlite3_finalize(st);
    if (recovered) {
        sql = std::string("SELECT base_id,name,source,type,data_id FROM (") + archive_labels +
              ") ORDER BY priority,type,data_id,name";
        if (sqlite3_prepare_v2(connection, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
            while (sqlite3_step(st) == SQLITE_ROW) {
                auto base = uint32_t(sqlite3_column_int64(st, 0));
                auto name = static_cast<const wchar_t*>(sqlite3_column_text16(st, 1));
                if (!base || !name || !*name) continue;
                auto id = uint32_t(sqlite3_column_int64(st, 4));
                if (id) catalog.names.try_emplace(ApiCatalog::key(sqlite3_column_int(st, 3), id), name);
                auto [it, added] = catalog.labels.try_emplace(base, name);
                if (added) {
                    auto source = static_cast<const wchar_t*>(sqlite3_column_text16(st, 2));
                    it->second.append(L" [").append(source).append(L"]");
                }
            }
        }
        sqlite3_finalize(st);
    }
    return catalog;
}

ApiCatalog load_api_catalog() {
    return read_catalog(g_db, g_archive_names);
}

std::unordered_map<uint32_t, std::wstring> content_names(const std::vector<uint32_t>& text_ids) {
    std::unordered_map<uint32_t, std::wstring> names;
    if (!g_db || !g_archive_names || text_ids.empty()) return names;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_db, "SELECT name FROM recovered.localized WHERE text_id=?",
                           -1, &st, nullptr) != SQLITE_OK) return names;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(st, sqlite3_finalize);
    for (auto id : text_ids) {
        if (!id || names.contains(id)) continue;
        sqlite3_bind_int64(st, 1, id);
        if (sqlite3_step(st) == SQLITE_ROW) {
            auto text = static_cast<const wchar_t*>(sqlite3_column_text16(st, 0));
            if (text && *text) names.emplace(id, text);
        }
        sqlite3_reset(st);
    }
    return names;
}

BrowserData read_browser_data(const std::wstring& path) {
    const auto utf8 = std::filesystem::path(path).u8string();
    sqlite3* connection = nullptr;
    const int rc = sqlite3_open_v2(reinterpret_cast<const char*>(utf8.c_str()), &connection,
                                   SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(connection, sqlite3_close);
    if (rc != SQLITE_OK) throw std::runtime_error("Unable to read browser index");
    sqlite3_exec(connection, "PRAGMA query_only=1; PRAGMA temp_store=MEMORY; PRAGMA cache_size=-32768;",
                 nullptr, nullptr, nullptr);
    const bool recovered = attach_archive_names(connection, path);
    auto prepare = [&](const char* sql) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(connection, sql, -1, &st, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(connection));
        return std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>(st, sqlite3_finalize);
    };
    BrowserData data;
    auto& index = data.index;
    {
        auto count = prepare("SELECT count(*) FROM entries");
        if (sqlite3_step(count.get()) != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(connection));
        index.rows.resize(size_t(sqlite3_column_int64(count.get(), 0)) + 1);
    }
    // One scan supplies both list columns, the byte count and the available
    // filter choices. Sorting the choices later leaves their row IDs stable.
    const char* size = table_has_column("entries", "uncompressed_size", connection) ? "uncompressed_size" :
                       table_has_column("entries", "size_final", connection) ? "size_final" : "0";
    const std::string query = std::string("SELECT base_id,type,container,") + size + " FROM entries";
    auto statement = prepare(query.c_str());
    std::unordered_map<std::string, uint16_t> types, containers;
    auto intern = [](auto& ids, auto& names, const char* name) -> uint16_t {
        if (!*name) return UINT16_MAX;
        if (auto it = ids.find(name); it != ids.end()) return it->second;
        if (names.size() >= UINT16_MAX) return UINT16_MAX;
        const auto id = uint16_t(names.size());
        names.emplace_back(name);
        ids.emplace(names.back(), id);
        return id;
    };
    auto* st = statement.get();
    int result;
    while ((result = sqlite3_step(st)) == SQLITE_ROW) {
        const auto base = uint32_t(sqlite3_column_int64(st, 0));
        auto& row = base < index.rows.size() ? index.rows[base] : index.extra[base];
        row.type = intern(types, index.types, col_text(st, 1));
        row.container = intern(containers, index.containers, col_text(st, 2));
        const auto bytes = sqlite3_column_int64(st, 3);
        if (bytes > 0) row.size = uint64_t(bytes);
        ++index.count;
    }
    if (result != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(connection));
    data.api = read_catalog(connection, recovered);
    return data;
}

static std::wstring references(uint32_t base_id, const char* sql) {
    std::wstring result;
    sqlite3_stmt* st = nullptr;
    if (g_db && sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, base_id);
        while (sqlite3_step(st) == SQLITE_ROW) {
            if (auto text = static_cast<const wchar_t*>(sqlite3_column_text16(st, 0)))
                result.append(text).append(L"\r\n");
        }
    }
    sqlite3_finalize(st);
    return result;
}

std::wstring api_references(uint32_t base_id) {
    auto sql = "SELECT DISTINCT " + api_label(table_has_column("api_assets", "role")) + R"(
            || ' (' || o.endpoint || ' ' || o.data_id || ', file ' || a.file_id || ')'
        FROM file_ids f JOIN api_assets a USING(file_id) JOIN api_objects o USING(type,data_id)
        WHERE f.base_id=? ORDER BY 1
    )";
    return references(base_id, sql.c_str());
}

std::wstring archive_references(uint32_t base_id) {
    if (!g_archive_names) return {};
    std::string sql = std::string(R"(
        SELECT DISTINCT name || ' [' || source || ']' ||
            CASE WHEN text_id IS NULL THEN '' ELSE
                ' (type ' || type || ', ID ' || data_id || ', text ' || text_id || ', file ' || file_id || ')' END
        FROM ()") + archive_labels + ") WHERE base_id=? ORDER BY 1";
    return references(base_id, sql.c_str());
}

bool has_manifests() {
    return table_has_column("asset_manifests", "name") && table_has_column("manifest_records", "file_id");
}

core::AssetManifest manifest_directory() {
    core::AssetManifest result;
    result.directory = true;
    sqlite3_stmt* st = nullptr;
    if (!g_db || sqlite3_prepare_v2(g_db, R"(
        SELECT manifest_id,file_id,size,flags,name,build_id FROM asset_manifests ORDER BY name
    )", -1, &st, nullptr) != SQLITE_OK) return result;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(st, sqlite3_finalize);
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        auto u = [st](int col) { return uint32_t(sqlite3_column_int64(st, col)); };
        auto name = static_cast<const wchar_t*>(sqlite3_column_text16(st, 4));
        if (!name || !u(5) || (result.build && result.build != u(5))) return {};
        result.build = u(5);
        result.groups.push_back({u(0), u(1), u(2), u(3), name});
    }
    if (rc != SQLITE_DONE) return {};
    return result;
}

std::optional<core::AssetManifest> manifest_group(uint32_t build, const core::ManifestGroup& group) {
    if (!g_db) return std::nullopt;
    core::AssetManifest result;
    result.build = build;
    auto rows = [&](const char* sql, auto add) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(st, sqlite3_finalize);
        sqlite3_bind_int64(st, 1, group.id);
        int rc;
        while ((rc = sqlite3_step(st)) == SQLITE_ROW)
            add([st](int col) { return sqlite3_column_int64(st, col); });
        return rc == SQLITE_DONE;
    };
    sqlite3_int64 records = -1, streams = -1;
    if (!rows("SELECT build_id,file_id,total_record_size,record_count,stream_count "
              "FROM asset_manifests WHERE manifest_id=?", [&](auto value) {
            if (value(0) != build || value(1) != group.file_id) return;
            result.total_size = uint64_t(value(2));
            records = value(3);
            streams = value(4);
        }) || records < 0 || streams < 0) return std::nullopt;
    if (!rows("SELECT asset_id,file_id,size,flags FROM manifest_records WHERE manifest_id=? ORDER BY asset_id",
              [&](auto value) {
                  result.records.push_back({uint32_t(value(0)), uint32_t(value(1)),
                                            uint32_t(value(2)), uint32_t(value(3))});
              }) ||
        !rows("SELECT parent_asset_id,stream_asset_id FROM manifest_streams WHERE manifest_id=?",
              [&](auto value) { result.streams.push_back({uint32_t(value(0)), uint32_t(value(1))}); }) ||
        result.records.size() != size_t(records) || result.streams.size() != size_t(streams))
        return std::nullopt;
    return result;
}

std::wstring manifest_references(uint32_t base_id) {
    // Use the reverse file index. A sound shared across maps can have hundreds
    // of memberships. Show each group once, without replacing the asset label.
    return references(base_id, R"(
        SELECT DISTINCT m.name || '    Asset ID ' || r.asset_id || '    File ID ' || r.file_id
        FROM file_ids f JOIN manifest_records r USING(file_id)
        JOIN asset_manifests m USING(manifest_id) WHERE f.base_id=? ORDER BY 1
    )");
}

DyeSlots default_dyes(uint32_t model_base, const std::wstring& race, uint32_t skin_id, const DyeIds& colors) {
    DyeSlots slots{};
    // Use the same first skin as the list. A race override replaces the
    // entire array, including null slots. Never combine two skins' palettes.
    const char* sql = R"(
        WITH skin AS (
            SELECT o.dyes, a.data_id FROM file_ids f CROSS JOIN api_assets a USING(file_id)
            JOIN api_objects o USING(type,data_id)
            WHERE f.base_id=?1 AND a.type IN (66,302) AND o.dyes IS NOT NULL AND ?3=0
            UNION ALL
            SELECT dyes, data_id FROM api_objects WHERE type=66 AND data_id=?3 AND ?3<>0
            ORDER BY 2 LIMIT 1
        ), shifts AS (
            SELECT s.key AS slot, json_extract(c.dyes, '$.' || json_extract(s.value,'$.material')) AS dye
            FROM skin, json_each(coalesce(json_extract(skin.dyes,'$.overrides.' || ?2),
                                         json_extract(skin.dyes,'$.default'))) s
            CROSS JOIN api_objects c ON c.type=9 AND c.data_id=coalesce(
                nullif(CASE s.key WHEN 0 THEN ?4 WHEN 1 THEN ?5 WHEN 2 THEN ?6 WHEN 3 THEN ?7 END, 0),
                json_extract(s.value,'$.color_id'))
            WHERE s.type='object' AND s.key BETWEEN 0 AND 3
        )
        SELECT slot, json_extract(dye,'$.brightness'), json_extract(dye,'$.contrast'),
            json_extract(dye,'$.hue'), json_extract(dye,'$.saturation'), json_extract(dye,'$.lightness')
        FROM shifts
    )";
    sqlite3_stmt* st = nullptr;
    if (g_db && sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, model_base);
        sqlite3_bind_text16(st, 2, race.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 3, skin_id);
        for (int i = 0; i < 4; ++i) sqlite3_bind_int64(st, 4 + i, colors[i]);
        while (sqlite3_step(st) == SQLITE_ROW) {
            bool valid = true;
            for (int i = 1; i <= 5; ++i) {
                int type = sqlite3_column_type(st, i);
                valid &= type == SQLITE_FLOAT || type == SQLITE_INTEGER;
            }
            auto v = [&](int i) { return float(sqlite3_column_double(st, i)); };
            if (valid) slots[sqlite3_column_int(st, 0)] = DyeShift{v(1), v(2), v(3), v(4), v(5)};
        }
    }
    sqlite3_finalize(st);
    return slots;
}

std::wstring dat_path() {
    std::wstring out;
    if (!g_db) return out;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_db, "SELECT value FROM meta WHERE key='dat_path'", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        const void* w = sqlite3_column_text16(st, 0);
        if (w) out.assign(reinterpret_cast<const wchar_t*>(w));
    }
    sqlite3_finalize(st);
    return out;
}

size_t entry_count() {
    if (!g_db) return 0;
    sqlite3_stmt* st = nullptr; size_t n = 0;
    if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM entries", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        n = static_cast<size_t>(sqlite3_column_int64(st, 0));
    sqlite3_finalize(st);
    return n;
}

std::vector<std::string> types()      { return distinct("type"); }
std::vector<std::string> containers() { return distinct("container"); }

void load_meta_map(const std::function<void(uint32_t, const char*, const char*)>& cb) {
    if (!g_db) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_db, "SELECT base_id,type,container FROM entries", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW)
            cb(static_cast<uint32_t>(sqlite3_column_int64(st, 0)), col_text(st, 1), col_text(st, 2));
    }
    sqlite3_finalize(st);
}

void load_size_map(const std::function<void(uint32_t, long long)>& cb) {
    if (!g_db) return;
    char sql[96];
    std::snprintf(sql, sizeof sql, "SELECT base_id,%s FROM entries", usize_col());
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW)
            cb(static_cast<uint32_t>(sqlite3_column_int64(st, 0)), sqlite3_column_int64(st, 1));
    }
    sqlite3_finalize(st);
}

std::vector<uint32_t> query_base_ids(const std::string& type, const std::string& container,
                                     const ContentFilter& content,
                                     uint32_t id_value, bool id_by_fileid, bool id_active, int limit) {
    std::vector<uint32_t> out;
    if (!g_db) return out;
    std::string sql = "SELECT base_id FROM entries WHERE 1=1";
    if (!type.empty())      sql += " AND type=?";
    if (!container.empty()) sql += " AND container=?";
    if (!content.magics.empty()) {
        sql += " AND magic IN (";
        for (size_t i = 0; i < content.magics.size(); ++i) sql += (i ? ",?" : "?");
        sql += ")";
    }
    if (!content.require_chunk.empty())
        sql += " AND base_id IN (SELECT base_id FROM chunks WHERE fourcc=?)";
    if (!content.exclude_chunk.empty())
        sql += " AND base_id NOT IN (SELECT base_id FROM chunks WHERE fourcc=?)";
    if (content.named_models) sql += " AND container='MODL' AND base_id IN (SELECT base_id FROM chunks WHERE fourcc='GEOM')";
    if (content.named_models || !content.api_name.empty()) {
        const bool api = table_has_column("api_objects", "name") && table_has_column("api_assets", "file_id");
        if (!api && !g_archive_names) return out;
        sql += " AND base_id IN (SELECT base_id FROM (";
        if (api) {
            const bool roles = table_has_column("api_assets", "role");
            sql += "SELECT f.base_id, o.name";
            if (roles) sql += " || ' ' || a.role";
            if (!content.api_name.empty()) {
                // Keep "Dueling background" searchable along with the full
                // displayed label and its unbracketed form.
                const auto label = api_label(roles);
                sql += " || char(10) || " + label +
                       " || char(10) || replace(replace(" + label + ",'[',''),']','')";
            }
            sql += " AS label FROM api_objects o JOIN api_assets a USING(type,data_id)"
                   " JOIN file_ids f USING(file_id) WHERE o.name<>''";
        }
        if (g_archive_names) {
            if (api) sql += " UNION ALL ";
            sql += "SELECT base_id, name AS label FROM (";
            sql += archive_labels;
            sql += ")";
        }
        sql += ")";
        if (!content.api_name.empty()) sql += " WHERE instr(lower(label),lower(?))>0";
        sql += ")";
    }
    if (!content.manifest_name.empty() || content.manifest_asset) {
        // Drive the (manifest_id, asset_id) primary key from the small directory.
        // An asset can occur in many groups. Only its versioned file resolves a row.
        sql += R"( AND base_id IN (
            SELECT f.base_id FROM asset_manifests m
            CROSS JOIN manifest_records r ON r.manifest_id=m.manifest_id
            JOIN file_ids f ON f.file_id=r.file_id WHERE 1=1)";
        if (!content.manifest_name.empty()) sql += " AND instr(lower(m.name),lower(?))>0";
        if (content.manifest_asset) sql += " AND r.asset_id=?";
        sql += ")";
    }
    if (id_active) {
        if (id_by_fileid) sql += " AND base_id IN (SELECT base_id FROM file_ids WHERE file_id=?)";
        else              sql += " AND base_id=?";
    }
    sql += " ORDER BY base_id LIMIT ?";

    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;
    int p = 1;
    if (!type.empty())      sqlite3_bind_text(st, p++, type.c_str(), -1, SQLITE_TRANSIENT);
    if (!container.empty()) sqlite3_bind_text(st, p++, container.c_str(), -1, SQLITE_TRANSIENT);
    for (const std::string& m : content.magics)
        sqlite3_bind_text(st, p++, m.c_str(), -1, SQLITE_TRANSIENT);
    if (!content.require_chunk.empty())
        sqlite3_bind_text(st, p++, content.require_chunk.c_str(), -1, SQLITE_TRANSIENT);
    if (!content.exclude_chunk.empty())
        sqlite3_bind_text(st, p++, content.exclude_chunk.c_str(), -1, SQLITE_TRANSIENT);
    if (!content.api_name.empty())
        sqlite3_bind_text16(st, p++, content.api_name.c_str(), -1, SQLITE_TRANSIENT);
    if (!content.manifest_name.empty())
        sqlite3_bind_text16(st, p++, content.manifest_name.c_str(), -1, SQLITE_TRANSIENT);
    if (content.manifest_asset) sqlite3_bind_int64(st, p++, content.manifest_asset);
    if (id_active)          sqlite3_bind_int64(st, p++, id_value);
    sqlite3_bind_int(st, p++, limit);
    while (sqlite3_step(st) == SQLITE_ROW)
        out.push_back(static_cast<uint32_t>(sqlite3_column_int64(st, 0)));
    sqlite3_finalize(st);
    return out;
}

std::vector<uint32_t> query_base_ids(const std::string& type, const std::string& container,
                                     uint32_t id_value, bool id_by_fileid, bool id_active, int limit) {
    return query_base_ids(type, container, ContentFilter{}, id_value, id_by_fileid, id_active, limit);
}

TextureMetadata lookup_texture(uint32_t base_id) {
    TextureMetadata t;
    if (!g_db) return t;
    sqlite3_stmt* st = nullptr;
    const char* sql =
        "SELECT t.fourcc,coalesce(t.format_id,-1),t.width,t.height,t.mip_count,"
        "t.surface_bytes,t.complete,t.error,m.level,m.width,m.height,m.flags,m.surface_bytes "
        "FROM texture_metadata t LEFT JOIN texture_mips m ON m.base_id=t.base_id "
        "WHERE t.base_id=? ORDER BY m.level";
    if (sqlite3_prepare_v2(g_db, sql, -1, &st, nullptr) != SQLITE_OK) return t;
    sqlite3_bind_int64(st, 1, base_id);
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (!t.found) {
            t.found = true;
            t.fourcc = col_text(st, 0);
            t.format_id = sqlite3_column_int(st, 1);
            t.width = sqlite3_column_int(st, 2);
            t.height = sqlite3_column_int(st, 3);
            t.mip_count = sqlite3_column_int(st, 4);
            t.surface_bytes = sqlite3_column_int64(st, 5);
            t.complete = sqlite3_column_int(st, 6) != 0;
            t.error = col_text(st, 7);
        }
        if (sqlite3_column_type(st, 8) != SQLITE_NULL)
            t.mips.push_back({sqlite3_column_int(st, 8), sqlite3_column_int(st, 9),
                              sqlite3_column_int(st, 10), static_cast<uint32_t>(sqlite3_column_int64(st, 11)),
                              sqlite3_column_int64(st, 12)});
    }
    sqlite3_finalize(st);
    return t;
}

EntryInfo lookup(uint32_t base_id) {
    EntryInfo e;
    if (!g_db) return e;
    sqlite3_stmt* st = nullptr;
    char lsql[256];
    std::snprintf(lsql, sizeof lsql,
                  "SELECT type,container,error,magic,size,size_stripped,%s,comp_flag,actually_compressed "
                  "FROM entries WHERE base_id=?", usize_col());
    if (sqlite3_prepare_v2(g_db, lsql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, base_id);
        if (sqlite3_step(st) == SQLITE_ROW) {
            e.found = true;
            e.type = col_text(st, 0); e.container = col_text(st, 1);
            e.error = col_text(st, 2); e.magic = col_text(st, 3);
            e.size = sqlite3_column_int64(st, 4);
            e.size_stripped = sqlite3_column_int64(st, 5);
            e.size_final = sqlite3_column_int64(st, 6);
            e.comp_flag = sqlite3_column_int(st, 7);
            e.actually_compressed = sqlite3_column_int(st, 8);
        }
    }
    sqlite3_finalize(st);
    if (!e.found) return e;

    if (sqlite3_prepare_v2(g_db,
            "SELECT fourcc,version,struct_variant FROM chunks WHERE base_id=? ORDER BY seq",
            -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, base_id);
        while (sqlite3_step(st) == SQLITE_ROW) {
            char line[96];
            const char* var = col_text(st, 2);
            std::snprintf(line, sizeof line, "%s v%d%s%s", col_text(st, 0),
                          sqlite3_column_int(st, 1), var[0] ? " " : "", var);
            e.chunks.emplace_back(line);
        }
    }
    sqlite3_finalize(st);
    return e;
}

} // namespace castlemist::db

// gw2names <index.db> <new names.db> [--no-models]
#include "model.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/format/strs_view.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/gw2dat.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace {
using namespace castlemist;
using Id = uint32_t;

void check(sqlite3* db, int rc) {
    if (rc != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db));
}

void exec(sqlite3* db, const char* sql) {
    check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}

struct Query {
    sqlite3_stmt* st = nullptr;
    Query(sqlite3* db, const char* sql) {
        check(db, sqlite3_prepare_v2(db, sql, -1, &st, nullptr));
    }
    Query(const Query&) = delete;
    ~Query() { sqlite3_finalize(st); }
    bool next() {
        int rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) return true;
        if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(st)));
        sqlite3_reset(st);
        return false;
    }
    uint64_t number(int col) const { return sqlite3_column_int64(st, col); }
    std::string text(int col) const {
        auto p = sqlite3_column_text(st, col);
        return p ? reinterpret_cast<const char*>(p) : "";
    }
    void bind(int i, Id v) { check(sqlite3_db_handle(st), sqlite3_bind_int64(st, i, v)); }
    void bind(int i, const std::string& s) {
        check(sqlite3_db_handle(st), sqlite3_bind_text(st, i, s.c_str(), -1, SQLITE_TRANSIENT));
    }
    void bind(int i, const std::wstring& s) {
        check(sqlite3_db_handle(st), sqlite3_bind_text16(st, i, s.c_str(), -1, SQLITE_TRANSIENT));
    }
    void run(const auto&... args) {
        int i = 0;
        (bind(++i, args), ...);
        next();
    }
};

struct Archive {
    Gw2Dat dat;
    std::vector<Id> models, packs;
    Id manifest = 0;

    explicit Archive(sqlite3* db) {
        Query path(db, "SELECT value FROM src.meta WHERE key='dat_path'");
        if (!path.next()) throw std::runtime_error("Missing archive path");
        load_dat_file(dat, path.text(0));
        Query rows(db, "SELECT base_id,container,offset,size,crc,comp_flag,actually_compressed FROM src.entries");
        size_t count = 0;
        while (rows.next()) {
            Id base = rows.number(0);
            if (!base || base > dat.mft_data_list.size()) throw std::runtime_error("Invalid index base ID");
            const auto& e = dat.mft_data_list[base - 1];
            if (e.offset != rows.number(2) || e.size != rows.number(3) ||
                e.crc != rows.number(4) || e.compression_flag != rows.number(5))
                throw std::runtime_error("Gw2.dat changed at base " + std::to_string(base) + ". Update the index.");
            ++count;
            auto tag = rows.text(1);
            if (tag == "MODL") models.push_back(base);
            if (tag == "cntc") packs.push_back(base);
            if (tag == "txtm") manifest = base;
        }
        if (count != dat.mft_data_list.size() || !manifest || packs.empty())
            throw std::runtime_error("Expected a complete Gw2.dat index with txtm and cntc");
        std::sort(models.begin(), models.end(), [&](Id a, Id b) {
            return dat.mft_data_list[a - 1].offset < dat.mft_data_list[b - 1].offset;
        });
    }

    std::vector<uint8_t> read(Id base, std::ifstream& in) const {
        const auto& e = dat.mft_data_list.at(base - 1);
        std::vector<uint8_t> raw(e.size);
        if (!in.seekg(e.offset).read(reinterpret_cast<char*>(raw.data()), e.size))
            throw std::runtime_error("Could not read base " + std::to_string(base));
        return cmp::decode_archive_payload(raw, e.extra_bytes());
    }
};

void content(sqlite3* db, Archive& archive) {
    auto& dat = archive.dat;
    std::ifstream in(dat.file_info.file_path, std::ios::binary);
    // Read the root first. fileIndices in every shard address this shared table.
    Id root = get_by_base_id(dat, core::content_root_file_id);
    if (!root) throw std::runtime_error("Missing root content pack");
    auto files = core::content_files(archive.read(root, in));
    if (files.empty()) throw std::runtime_error("Missing shared content file table");
    Query ref(db, "INSERT INTO refs VALUES(?,?,?,?,?,?,?,?)");
    std::unordered_set<Id> wanted;
    for (auto base : archive.packs) {
        auto pack = core::read_content_pack(archive.read(base, in));
        if (!pack.valid) throw std::runtime_error("Invalid cntc at base " + std::to_string(base));
        for (const auto& obj : pack.records) {
            if (obj.name_text_id) wanted.insert(obj.name_text_id);
            std::set<Id> seen;
            for (Id index : obj.file_indices) {
                if (index >= files.size() || !files[index] || !seen.insert(files[index]).second) continue;
                Id target = get_by_base_id(dat, files[index]);
                if (!target) continue;
                std::string role;
                if (index == obj.icon_index) role = "icon";
                else if (index == obj.model_index) role = "model";
                else if (std::find(obj.additional_model_indices.begin(), obj.additional_model_indices.end(),
                                   index) != obj.additional_model_indices.end()) role = "additional model";
                ref.run(target, files[index], base, obj.type, obj.uid, obj.data_id, obj.name_text_id, role);
            }
        }
    }

    auto manifest = archive.read(archive.manifest, in);
    core::PackfileReader r;
    size_t p, languages, table;
    if (!core::open_chunk(manifest, "txtm", r, p) || !r.u32(p) ||
        !r.array(p + 4, languages) || !r.deref(p + 8) || !r.deref(languages + 4))
        throw std::runtime_error("Invalid English text manifest");
    const size_t n = r.array(languages, table), w = r.pointer_size();
    if (!n || !r.bytes().has(table, n * w)) throw std::runtime_error("Invalid strs file table");
    const Id span = r.u32(p);
    Query insert(db, "INSERT INTO localized VALUES(?,?,?,?)");
    for (size_t i = 0; i < n; ++i) {
        Id file = r.fileref(table + i * w);
        Id base = get_by_base_id(dat, file);
        if (!base) continue;
        auto data = archive.read(base, in);
        for (const auto& row : strs::records(data.data(), data.size())) {
            Id id = i * span + row.index;
            if (row.index < span && wanted.contains(id) && !row.locked && !row.text.empty())
                insert.run(id, file, row.index, row.text);
        }
    }
}

std::string join(const std::set<std::string>& values) {
    std::string out;
    for (const auto& s : values) {
        if (!out.empty()) out += " | ";
        out += s;
    }
    return out;
}

void models(sqlite3* db, Archive& archive) {
    Query hint(db, "INSERT INTO hints VALUES(?,?,?)");
    Query usage(db, "INSERT INTO model_uses VALUES(?,?,?,?)");
    // Decode contiguous runs in parallel. Only the calling thread writes SQL.
    constexpr size_t batch = 1024;
    const auto& ids = archive.models;
    const size_t threads = std::clamp(std::thread::hardware_concurrency(), 1u, 6u);
    for (size_t first = 0; first < ids.size(); first += batch) {
        size_t count = std::min(batch, ids.size() - first);
        std::vector<gw2names::ModelHints> rows(count);
        std::vector<std::future<void>> jobs;
        for (size_t j = 0; j < threads; ++j) {
            jobs.push_back(std::async(std::launch::async, [&, j] {
                std::ifstream in(archive.dat.file_info.file_path, std::ios::binary);
                for (size_t i = count * j / threads; i < count * (j + 1) / threads; ++i)
                    rows[i] = gw2names::model_hints(archive.read(ids[first + i], in));
            }));
        }
        for (auto& job : jobs) job.get();
        for (size_t i = 0; i < count; ++i) {
            Id base = ids[first + i];
            const auto& row = rows[i];
            if (!row.meshes.empty() || !row.materials.empty())
                hint.run(base, join(row.meshes), join(row.materials));
            for (const auto& [file, role] : row.uses) {
                if (Id target = get_by_base_id(archive.dat, file))
                    usage.run(target, file, base, role);
            }
        }
        if (first % (batch * 20) == 0) std::fprintf(stderr, "Models %zu / %zu\n", first + count, ids.size());
    }
}

void build(sqlite3* db, const std::filesystem::path& index, bool scan_models) {
    {
        Query attach(db, "ATTACH DATABASE ? AS src");
        auto path = std::filesystem::absolute(index).generic_string();
        for (auto pos = path.find_first_of("%#"); pos != std::string::npos; pos = path.find_first_of("%#", pos + 3))
            path.replace(pos, 1, path[pos] == '%' ? "%25" : "%23");
        attach.run("file:" + path + "?mode=ro");
    }
    exec(db, "BEGIN");
    Archive archive(db);
    exec(db, R"(
        CREATE TABLE meta AS SELECT * FROM src.meta;
        CREATE TABLE files(base_id INTEGER PRIMARY KEY, type TEXT, container TEXT);
        INSERT INTO files SELECT base_id,type,container FROM src.entries;
        CREATE TABLE file_ids(file_id INTEGER PRIMARY KEY, base_id INTEGER);
        INSERT INTO file_ids SELECT file_id,base_id FROM src.file_ids;
        CREATE INDEX by_base ON file_ids(base_id);
        CREATE TABLE api(base_id INTEGER, file_id INTEGER, type, data_id, name TEXT);
        CREATE TABLE refs(base_id INTEGER, file_id INTEGER, pack_base INTEGER,
                          type INTEGER, uid INTEGER, data_id INTEGER, text_id INTEGER, role TEXT NOT NULL);
        CREATE TABLE localized(text_id INTEGER PRIMARY KEY, strs_file_id INTEGER, slot INTEGER, name TEXT);
        CREATE TABLE hints(base_id INTEGER PRIMARY KEY, mesh_tokens TEXT, material_names TEXT);
        CREATE TABLE model_uses(base_id INTEGER, file_id INTEGER, model_base INTEGER, role TEXT);
    )");
    Query has_api(db, "SELECT count(*) FROM src.sqlite_master WHERE type='table' AND name IN ('api_assets','api_objects')");
    if (has_api.next() && has_api.number(0) == 2)
        exec(db, R"(
            INSERT INTO api SELECT f.base_id, a.file_id, a.type, a.data_id, o.name
            FROM src.api_assets a JOIN src.api_objects o USING(type,data_id)
            JOIN file_ids f USING(file_id) WHERE o.name<>'';
        )");
    content(db, archive);
    if (scan_models) models(db, archive);
    exec(db, R"(
        CREATE INDEX api_base ON api(base_id);
        CREATE INDEX refs_base ON refs(base_id);
        CREATE INDEX uses_base ON model_uses(base_id);
        CREATE INDEX uses_model ON model_uses(model_base);
        CREATE VIEW names AS
        SELECT f.*,
            (SELECT group_concat(file_id) FROM file_ids i WHERE i.base_id=f.base_id) AS file_ids,
            (SELECT group_concat(DISTINCT name) FROM api a WHERE a.base_id=f.base_id) AS api_names,
            (SELECT group_concat(DISTINCT name) FROM refs r JOIN localized USING(text_id)
             WHERE r.base_id=f.base_id) AS content_names,
            h.mesh_tokens, h.material_names
        FROM files f LEFT JOIN hints h USING(base_id);
        COMMIT;
    )");
}
} // namespace

int main(int argc, char** argv) {
    if ((argc != 3 && argc != 4) || (argc == 4 && std::string_view(argv[3]) != "--no-models")) {
        std::fprintf(stderr, "Usage: gw2names <index.db> <new names.db> [--no-models]\n");
        return 2;
    }
    try {
        if (!std::filesystem::is_regular_file(argv[1])) throw std::runtime_error("Missing input index");
        if (std::filesystem::exists(argv[2]) && std::filesystem::file_size(argv[2]) != 0)
            throw std::runtime_error("Choose a new output file");
        sqlite3* raw = nullptr;
        int rc = sqlite3_open_v2(argv[2], &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_URI, nullptr);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
        check(raw, rc);
        build(raw, argv[1], argc == 3);
        std::fprintf(stderr, "Wrote %s\n", argv[2]);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "gw2names: %s\n", e.what());
        return 1;
    }
}

/// @file
/// @brief Tests for the read-only gw2index SQLite accessor.
///
/// The fixture is a real SQLite file built here with the same schema
/// `gw2index` writes, so the queries under test run against real SQL rather
/// than a stub. Two schema variants are exercised: the current one with an
/// `uncompressed_size` column, and the older one that only has `size_final` --
/// the accessor has to work with both, because indexes built months apart are
/// still on disk.

#include "test_framework.h"

#include "castlemist/db/index_db.h"
#include "castlemist/db/browser_index.h"
#include "castlemist/db/api_import.h"

#include "sqlite3.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

/// @brief A SQLite file that deletes itself when the test ends.
class TempDb {
public:
    explicit TempDb(const char* tag) {
        char buf[MAX_PATH_LEN];
        std::snprintf(buf, sizeof buf, "gw2b_test_index_%s.db", tag);
        path_ = buf;
        std::remove(path_.c_str());
    }
    explicit TempDb(const std::filesystem::path& path) : path_(path.string()) {}
    ~TempDb() {
        castlemist::db::close();
        std::remove(path_.c_str());
    }

    const std::string& path() const { return path_; }
    std::wstring wpath() const { return std::wstring(path_.begin(), path_.end()); }

    /// @brief Run a batch of statements, failing the test if SQLite rejects any.
    void exec(const char* sql) {
        sqlite3* db = nullptr;
        if (sqlite3_open(path_.c_str(), &db) != SQLITE_OK) {
            sqlite3_close(db);
            ::castlemist::test::fail(__FILE__, __LINE__, "could not create " + path_);
        }
        char* err = nullptr;
        int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
        std::string message = err ? err : "";
        sqlite3_free(err);
        sqlite3_close(db);
        if (rc != SQLITE_OK) ::castlemist::test::fail(__FILE__, __LINE__, "sqlite: " + message);
    }

private:
    static constexpr size_t MAX_PATH_LEN = 260;
    std::string path_;
};

/// The schema `gw2index` writes, minus the columns nothing here reads.
const char* kSchema = R"(
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE entries (
    base_id INTEGER PRIMARY KEY, type TEXT, container TEXT, error TEXT, magic TEXT,
    size INTEGER, size_stripped INTEGER, size_final INTEGER,
    uncompressed_size INTEGER, comp_flag INTEGER, actually_compressed INTEGER);
CREATE TABLE file_ids (file_id INTEGER, base_id INTEGER);
CREATE TABLE chunks (base_id INTEGER, seq INTEGER, fourcc TEXT, version INTEGER, struct_variant TEXT);

INSERT INTO meta VALUES ('dat_path', 'C:\Games\Gw2.dat');
INSERT INTO entries VALUES (100,'packfile','MODL','','PF',  1000, 990, 4000, 4000, 8, 1);
INSERT INTO entries VALUES (101,'texture', 'ATEX','','ATEX', 2000,1990, 8000, 8000, 8, 1);
INSERT INTO entries VALUES (102,'packfile','cntc','','PF',  3000,2990,12000,12000, 0, 0);
INSERT INTO entries VALUES (103,'texture', '',    '','ATEX', 500, 490, 1000, 1000, 8, 1);

INSERT INTO file_ids VALUES (2440959, 100);
INSERT INTO chunks VALUES (100, 0, 'GEOM', 3, 'ModelFileGeometryV3');
INSERT INTO chunks VALUES (100, 1, 'MODL', 65, 'ModelFileDataV65');
)";

} // namespace

CM_TEST(index_db, starts_closed) {
    castlemist::db::close();
    CHECK_FALSE(castlemist::db::is_open());
    CHECK_EQ(castlemist::db::entry_count(), size_t{0});
    CHECK(castlemist::db::types().empty());
}

CM_TEST(index_db, manifest_filter_uses_versioned_ids_and_deduplicates_shared_assets) {
    using namespace castlemist::db;
    TempDb index("mfst");
    index.exec(kSchema);
    std::string err;
    CHECK(open(index.wpath(), err));
    CHECK_FALSE(has_manifests());
    CHECK(manifest_references(100).empty());
    close();
    index.exec(R"(
        CREATE TABLE asset_manifests(manifest_id INTEGER PRIMARY KEY,name TEXT);
        CREATE TABLE manifest_records(manifest_id INTEGER,asset_id INTEGER,file_id INTEGER);
        INSERT INTO asset_manifests VALUES(1,'MapTestA'),(2,'MapTestB');
        INSERT INTO file_ids VALUES(8000,101);
        INSERT INTO manifest_records VALUES(1,555,2440959),(2,555,2440959),(2,100,8000),(1,102,7000);
    )");
    CHECK(open(index.wpath(), err));
    CHECK(has_manifests());
    CHECK(manifest_references(100) == L"MapTestA    Asset ID 555    File ID 2440959\r\n"
                                      L"MapTestB    Asset ID 555    File ID 2440959\r\n");
    ContentFilter filter;
    filter.manifest_name = L"TEST";
    CHECK_FALSE(filter.empty());
    CHECK(query_base_ids("", "", filter, 0, false, false, 10) == std::vector<uint32_t>({100,101}));
    CHECK(query_base_ids("", "MODL", filter, 0, false, false, 10) == std::vector<uint32_t>{100});
    filter.manifest_name = L"testa";
    CHECK(query_base_ids("", "", filter, 8000, true, true, 10).empty());
    filter.manifest_asset = 100;
    CHECK(query_base_ids("", "", filter, 0, false, false, 10).empty());
    filter.manifest_name.clear();
    CHECK_FALSE(filter.empty());
    // Asset 100 resolves to archive Base ID 101. Base ID 100 belongs to asset 555.
    CHECK(query_base_ids("", "", filter, 0, false, false, 10) == std::vector<uint32_t>{101});
    filter.manifest_asset = 555;
    CHECK(query_base_ids("", "", filter, 0, false, false, 10) == std::vector<uint32_t>{100});
    filter.manifest_asset = 102;
    CHECK(query_base_ids("", "", filter, 0, false, false, 10).empty());
}

CM_TEST(index_db, manifest_browser_selects_one_complete_version_with_streams) {
    using namespace castlemist::db;
    TempDb index("mfst_browser");
    index.exec(kSchema);
    index.exec(R"(
        CREATE TABLE asset_manifests(manifest_id INTEGER PRIMARY KEY,file_id,build_id,size,flags,
                                     total_record_size,record_count,stream_count,name TEXT);
        CREATE TABLE manifest_records(manifest_id,asset_id,file_id,size,flags);
        CREATE TABLE manifest_streams(manifest_id,parent_asset_id,stream_asset_id);
        INSERT INTO asset_manifests VALUES(1,2900,77,240,4,10000000000,2,1,'MapTest'),
                                          (2,2901,77,180,1,700,1,0,'Audio');
        INSERT INTO manifest_records VALUES(1,33,2440959,4000,0),(1,66,9000,450,1);
        INSERT INTO manifest_streams VALUES(1,33,66);
    )");
    std::string err;
    CHECK(open(index.wpath(), err));
    auto root = manifest_directory();
    CHECK(root.directory && root.build == 77 && root.groups.size() == 2);
    CHECK(root.groups.front().name == L"Audio");
    CHECK_FALSE(manifest_group(77, root.groups.front())); // incomplete
    auto group = root.groups.back();
    auto child = manifest_group(root.build, group);
    CHECK(child && child->total_size == 10000000000ULL);
    CHECK(child->records.size() == 2 && child->records[1].file_id == 9000);
    CHECK(child->streams.size() == 1 && child->streams[0].parent == 33 && child->streams[0].stream == 66);
    CHECK_FALSE(manifest_group(78, group));
    ++group.file_id;
    CHECK_FALSE(manifest_group(77, group));
}

CM_TEST(index_db, homestead_selects_map_and_keeps_only_distinct_geometry_candidates) {
    using namespace castlemist::db;
    TempDb index("homestead");
    index.exec(kSchema);
    index.exec(R"(
        CREATE TABLE api_assets(type,data_id,file_id);
        INSERT INTO entries(base_id,container) VALUES(104,'mapc'),(105,'MODL'),(106,'mapc'),(107,'MODL');
        INSERT INTO file_ids VALUES(4,104),(5,105),(6,106),(7,107),(8,101),(2440960,100);
        INSERT INTO chunks VALUES(107,0,'GEOM',3,'Geometry');
        INSERT INTO api_assets VALUES(45,1596,4),(45,1596,8),(45,1597,6),
            (30,15,2440960),(30,15,2440959),(30,15,2440959),(30,15,5),(30,15,8),(30,15,9999),
            (30,16,2440959),(30,16,7),(35,17,7);
    )");
    std::string err;
    CHECK(open(index.wpath(), err));
    auto assets = homestead_assets(1596);
    CHECK_EQ(assets.maps.size(), 1u);
    CHECK_EQ(assets.maps.front().baseId, 104u);
    CHECK_EQ(assets.decorations.size(), 2u);
    CHECK_EQ(assets.decorations.at(15).size(), 1u);
    CHECK_EQ(assets.decorations.at(15).front().fileId, 2440959u);
    CHECK_EQ(assets.decorations.at(16).size(), 2u);
}

CM_TEST(index_db, archive_names_show_in_the_list_and_search_without_overriding_the_api) {
    using namespace castlemist::db;
    const std::filesystem::path dir = "gw2b_test_recovered_names";
    CHECK(std::filesystem::create_directory(dir));
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); }
    } cleanup{dir};
    TempDb index(dir / "gw2_index.db"), names(dir / "gw2_names.db");
    index.exec(kSchema);
    index.exec("INSERT INTO meta VALUES ('dat_size','123'),('mft_entries','4');");
    names.exec(R"(
        CREATE TABLE meta(key,value);
        INSERT INTO meta VALUES ('dat_path','C:\Games\Gw2.dat'),('dat_size','123'),('mft_entries','4');
        CREATE TABLE refs(base_id,type,data_id,text_id,file_id);
        INSERT INTO refs VALUES (100,66,12,42,2440959),(100,35,9,43,2440959);
        INSERT INTO refs VALUES (100,30,15,0,2440959),(101,30,16,0,2440959);
        CREATE TABLE localized(text_id, name);
        INSERT INTO localized VALUES (42,'Grove'),(43,'Other alias'),(44,'Title without assets');
        CREATE TABLE hints(base_id,mesh_tokens,material_names);
        INSERT INTO hints VALUES (100,'leaf','bark'),(101,'','shimmer');
    )");
    std::string err;
    CHECK(open(index.wpath(), err));
    auto homestead = homestead_assets(1596);
    CHECK_EQ(homestead.decorations.size(), 1u);
    CHECK_EQ(homestead.decorations.at(15).front().baseId, 100u);
    auto catalog = load_api_catalog();
    CHECK(read_browser_data(index.wpath()).api.labels == catalog.labels);
    CHECK(catalog.labels.at(100) == L"Grove [cntc]");
    CHECK(catalog.labels.at(101) == L"shimmer [material]");
    CHECK(catalog.names.at(ApiCatalog::key(66, 12)) == L"Grove");
    auto by_text = content_names({0, 44, 44, 99});
    CHECK_EQ(by_text.size(), size_t{1});
    CHECK(by_text.at(44) == L"Title without assets");
    CHECK(archive_references(100).find(L"leaf [mesh]") != std::wstring::npos);
    ContentFilter filter;
    auto results = [&]() { return query_base_ids("", "", filter, 0, false, false, 10); };
    filter.api_name = L"ALIAS";
    CHECK(results() == std::vector<uint32_t>{100});
    filter.named_models = true;
    filter.api_name.clear();
    CHECK(results() == std::vector<uint32_t>{100});
    close();
    index.exec(R"(
        CREATE TABLE api_objects(type,data_id,name);
        CREATE TABLE api_assets(type,data_id,file_id);
        INSERT INTO api_objects VALUES (66,12,'Live name');
        INSERT INTO api_assets VALUES (66,12,2440959);
    )");
    CHECK(open(index.wpath(), err));
    CHECK(load_api_catalog().labels.at(100) == L"Live name");
    CHECK(read_browser_data(index.wpath()).api.labels.at(100) == L"Live name");
    filter.api_name = L"leaf";
    CHECK(results() == std::vector<uint32_t>{100});
    filter.api_name = L"Live";
    CHECK(results() == std::vector<uint32_t>{100});
    close();
    names.exec("UPDATE meta SET value='456' WHERE key='dat_size'");
    CHECK(open(index.wpath(), err));
    CHECK(archive_references(100).empty());
    CHECK(content_names({44}).empty());
    CHECK_EQ(load_api_catalog().labels.size(), size_t{1});
}

CM_TEST(index_db, dump_links_keep_roles_string_ids_and_shared_names) {
    using namespace castlemist::db;
    TempDb fixture("api_roles");
    fixture.exec(kSchema);
    fixture.exec("INSERT INTO file_ids VALUES(1012003,101),(1012057,103),(706,102);");
    const std::filesystem::path folder = fixture.path() + ".dump";
    std::filesystem::create_directories(folder / "data");
    std::ofstream(folder / "data/specializations.json") << R"([
        {"id":1,"name":"Dueling","profession":"Mesmer","major_traits":[706],
         "icon":"https://render.guildwars2.com/file/A/1012003.png",
         "background":"https://render.guildwars2.com/file/B/1012057.png"}
    ])";
    std::ofstream(folder / "data/pvp__heroes.json") << R"([
        {"id":"hero","name":"Another name","skins":[{"name":"Gold",
         "icon":"https://render.guildwars2.com/file/A/1012003.png"}]}
    ])";
    std::ofstream(folder / "data/files.json") << R"(["map_icon"])";
    std::string report;
    bool ok = import_api(fixture.path(), folder, report);
    std::filesystem::remove(folder / "data/specializations.json");
    std::filesystem::remove(folder / "data/pvp__heroes.json");
    std::filesystem::remove(folder / "data/files.json");
    std::filesystem::remove(folder / "data");
    std::filesystem::remove(folder);
    CHECK(ok);
    CHECK(open(fixture.wpath(), report));
    auto catalog = load_api_catalog();
    CHECK(catalog.names.empty());
    CHECK_EQ(catalog.labels.size(), size_t{2});
    CHECK(catalog.labels.at(101) == L"Dueling [Mesmer] [icon]");
    CHECK(catalog.labels.at(103) == L"Dueling [Mesmer] [background]");
    CHECK(api_references(101).find(L"Dueling [Mesmer] [icon]") != std::wstring::npos);
    CHECK(api_references(101).find(L"Another name [skins.0.icon - Gold]") != std::wstring::npos);
    ContentFilter filter;
    auto results = [&]() { return query_base_ids("", "", filter, 0, false, false, 10); };
    filter.api_name = L"Dueling";
    CHECK(results() == (std::vector<uint32_t>{101,103}));
    filter.api_name = L"Another name";
    CHECK(results() == std::vector<uint32_t>{101});
    filter.api_name = L"Dueling background";
    CHECK(results() == std::vector<uint32_t>{103});
    filter.api_name = L"mesmer";
    CHECK(results() == (std::vector<uint32_t>{101,103}));
    filter.api_name = L"Dueling [Mesmer] [icon]";
    CHECK(results() == std::vector<uint32_t>{101});
    filter.api_name = L"Dueling Mesmer background";
    CHECK(results() == std::vector<uint32_t>{103});
}

CM_TEST(index_db, armor_dyes_preserve_slot_order_and_race_overrides) {
    using namespace castlemist::db;
    TempDb fixture("dye_slots");
    fixture.exec(kSchema);
    fixture.exec(R"(
        CREATE TABLE api_objects(type, data_id, dyes TEXT);
        CREATE TABLE api_assets(type, data_id, file_id INTEGER);
        INSERT INTO api_assets VALUES(66,11018,2440959);
        INSERT INTO api_objects VALUES(66,11018,
          '{"default":[null,null,null,{"color_id":385,"material":"cloth"}],
            "overrides":{"HumanMale":[{"color_id":385,"material":"metal"}]}}'),
          (9,385,'{"cloth":{"brightness":7,"contrast":1,"hue":210,"saturation":0.0625,"lightness":1.28906},
                   "metal":{"brightness":5,"contrast":1.25,"hue":210,"saturation":0.0625,"lightness":1.5625}}'),
          (9,500,'{"metal":{"brightness":12,"contrast":1,"hue":42,"saturation":1,"lightness":1}}');
    )");
    std::string err;
    CHECK(open(fixture.wpath(), err));
    auto slots = default_dyes(100, L"HumanFemale");
    CHECK(!slots[0] && slots[3] && slots[3]->brightness == 7);
    slots = default_dyes(100, L"HumanMale");
    CHECK(slots[0] && slots[0]->brightness == 5 && !slots[3]);
    CHECK(!default_dyes(999, L"HumanMale")[0]);
    slots = default_dyes(999, L"HumanMale", 11018);
    CHECK(slots[0] && slots[0]->brightness == 5);
    slots = default_dyes(999, L"HumanMale", 11018, {500, 385, 0, 385});
    CHECK(slots[0] && slots[0]->brightness == 12 && !slots[1] && !slots[3]);
    slots = default_dyes(999, L"HumanFemale", 11018, {500, 0, 0, 0});
    CHECK(!slots[0] && slots[3] && slots[3]->brightness == 7);
}

CM_TEST(index_db, mount_fur_and_wardrobe_icon_roles) {
    using namespace castlemist::db;
    TempDb fixture("mount_dyes");
    fixture.exec(kSchema);
    fixture.exec(R"(
        CREATE TABLE api_objects(type, data_id, name, skin_id, dyes, equipment_kind);
        CREATE TABLE api_assets(type, data_id, file_id, role);
        INSERT INTO file_ids VALUES(10001,101),(10002,103);
        INSERT INTO api_assets VALUES(302,15,2440959,''),(66,2,2440959,''),
            (66,2,10001,'icon'),(66,2,10002,'details.icon');
        INSERT INTO api_objects VALUES(66,2,'Chainmail Chestpiece',0,NULL,'Armor/Coat'),
            ('minis',15,'Mini Cat',0,NULL,NULL),
            ('novelties',15,'Toy',0,NULL,NULL),
            (302,15,'Spooky Springer',0,'{"default":[null,{"color_id":15,"material":"fur"}]}',NULL),
            (9,15,'Charcoal',0,'{"fur":{"brightness":3,"contrast":1,"hue":50,"saturation":0,"lightness":1}}',NULL);
    )");
    std::string err;
    CHECK(open(fixture.wpath(), err));
    auto slots = default_dyes(100, L"");
    CHECK(!slots[0] && slots[1] && slots[1]->brightness == 3);
    auto api = load_api_catalog();
    CHECK_EQ(api.equipment.size(), size_t{1});
    CHECK_EQ(api.equipment[0].kind, std::string("Armor/Coat"));
    CHECK_EQ(api.icons.at(ApiCatalog::key(66, 2)), 10001u);
    CHECK(api.names.at(ApiCatalog::key(302,15))==L"Spooky Springer");
    CHECK(api.names.at(ApiCatalog::key(48,15))==L"Mini Cat");
    CHECK(api.names.at(ApiCatalog::key(410,15))==L"Toy");
}

CM_TEST(index_db, opening_a_missing_file_reports_an_error) {
    std::string err;
    CHECK_FALSE(castlemist::db::open(L"no_such_index_file_12345.db", err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(castlemist::db::is_open());
}

CM_TEST(index_db, reads_metadata_and_counts) {
    TempDb db("meta");
    db.exec(kSchema);

    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));
    CHECK(castlemist::db::is_open());
    CHECK_EQ(castlemist::db::entry_count(), size_t{4});
    CHECK_EQ(castlemist::db::dat_path(), std::wstring(L"C:\\Games\\Gw2.dat"));
}

CM_TEST(index_db, lists_distinct_types_and_containers) {
    TempDb db("distinct");
    db.exec(kSchema);
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));

    auto types = castlemist::db::types();
    CHECK_EQ(types.size(), size_t{2});
    CHECK_EQ(types[0], std::string("packfile")); // sorted
    CHECK_EQ(types[1], std::string("texture"));

    // The empty container of base 103 must not become a blank filter entry.
    auto containers = castlemist::db::containers();
    CHECK_EQ(containers.size(), size_t{3});
    CHECK_EQ(containers[0], std::string("ATEX"));
}

CM_TEST(index_db, filters_by_type_and_container) {
    TempDb db("filter");
    db.exec(kSchema);
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));

    auto all = castlemist::db::query_base_ids("", "", 0, false, false, 100);
    CHECK_EQ(all.size(), size_t{4});

    auto packfiles = castlemist::db::query_base_ids("packfile", "", 0, false, false, 100);
    CHECK_EQ(packfiles.size(), size_t{2});

    auto modl = castlemist::db::query_base_ids("packfile", "MODL", 0, false, false, 100);
    CHECK_EQ(modl.size(), size_t{1});
    CHECK_EQ(modl[0], 100u);

    auto none = castlemist::db::query_base_ids("texture", "MODL", 0, false, false, 100);
    CHECK(none.empty());
}

CM_TEST(index_db, respects_the_row_limit) {
    TempDb db("limit");
    db.exec(kSchema);
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));
    CHECK_EQ(castlemist::db::query_base_ids("", "", 0, false, false, 2).size(), size_t{2});
}

// A fileId is not a baseId: it has to be resolved through the file_ids table.
CM_TEST(index_db, looks_up_by_base_id_and_by_file_id) {
    TempDb db("byid");
    db.exec(kSchema);
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));

    auto by_base = castlemist::db::query_base_ids("", "", 101, false, true, 10);
    CHECK_EQ(by_base.size(), size_t{1});
    CHECK_EQ(by_base[0], 101u);

    auto by_file = castlemist::db::query_base_ids("", "", 2440959, true, true, 10);
    CHECK_EQ(by_file.size(), size_t{1});
    CHECK_EQ(by_file[0], 100u);

    CHECK(castlemist::db::query_base_ids("", "", 999999, true, true, 10).empty());
}

CM_TEST(index_db, lookup_returns_sizes_flags_and_chunks) {
    TempDb db("lookup");
    db.exec(kSchema);
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));

    castlemist::db::EntryInfo info = castlemist::db::lookup(100);
    CHECK(info.found);
    CHECK_EQ(info.type, std::string("packfile"));
    CHECK_EQ(info.container, std::string("MODL"));
    CHECK_EQ(info.size, 1000LL);
    CHECK_EQ(info.size_final, 4000LL);
    CHECK_EQ(info.comp_flag, 8);
    CHECK_EQ(info.actually_compressed, 1);
    CHECK_EQ(info.chunks.size(), size_t{2});
    CHECK(info.chunks[0].find("GEOM") != std::string::npos);

    CHECK_FALSE(castlemist::db::lookup(4242).found);
}

CM_TEST(index_db, browser_data_handles_dense_and_sparse_ids_without_changing_the_open_index) {
    using namespace castlemist::db;
    TempDb primary("primary"), other("browser");
    primary.exec(kSchema);
    other.exec(kSchema);
    other.exec("UPDATE entries SET base_id=1 WHERE base_id=100;"
               "UPDATE entries SET base_id=4000000000,uncompressed_size=5000000000 WHERE base_id=103;");
    std::string err;
    CHECK(open(primary.wpath(), err));
    const auto data = read_browser_data(other.wpath());
    const auto& index = data.index;
    CHECK_EQ(index.count, size_t{4});
    CHECK_EQ(index.types.size(), size_t{2});
    CHECK_EQ(index.containers.size(), size_t{3});
    CHECK_EQ(index.lookup(1).size, 4000ull);
    CHECK(index.containers.at(index.lookup(1).container) == "MODL");
    CHECK_EQ(index.lookup(4000000000u).size, 5000000000ull);
    CHECK(index.types.at(index.lookup(4000000000u).type) == "texture");
    CHECK(index.lookup(4000000000u).container == UINT16_MAX);
    CHECK(index.lookup(100).type == UINT16_MAX);
    CHECK(lookup(100).found);
    CHECK_FALSE(lookup(1).found);
}

CM_TEST(index_db, streams_the_metadata_and_size_maps) {
    TempDb db("maps");
    db.exec(kSchema);
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));

    int rows = 0;
    castlemist::db::load_meta_map([&](uint32_t, const char*, const char*) { ++rows; });
    CHECK_EQ(rows, 4);

    long long total = 0;
    castlemist::db::load_size_map([&](uint32_t, long long size) { total += size; });
    CHECK_EQ(total, 25000LL);
}

// Older indexes have no `uncompressed_size` column; the accessor must fall back
// to `size_final` rather than failing every size query.
CM_TEST(index_db, works_on_an_index_without_the_uncompressed_size_column) {
    TempDb db("legacy");
    db.exec(R"(
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE entries (
    base_id INTEGER PRIMARY KEY, type TEXT, container TEXT, error TEXT, magic TEXT,
    size INTEGER, size_stripped INTEGER, size_final INTEGER,
    comp_flag INTEGER, actually_compressed INTEGER);
CREATE TABLE file_ids (file_id INTEGER, base_id INTEGER);
CREATE TABLE chunks (base_id INTEGER, seq INTEGER, fourcc TEXT, version INTEGER, struct_variant TEXT);
INSERT INTO meta VALUES ('dat_path','D:\old.dat');
INSERT INTO entries VALUES (7,'texture','ATEX','','ATEX',10,9,777,8,1);
)");
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));
    CHECK_EQ(castlemist::db::lookup(7).size_final, 777LL);
    CHECK_EQ(castlemist::db::read_browser_data(db.wpath()).index.lookup(7).size, 777ull);

    long long total = 0;
    castlemist::db::load_size_map([&](uint32_t, long long size) { total += size; });
    CHECK_EQ(total, 777LL);
}

// ---------------------------------------------------------------------------
// The real index, when one is present. Everything above proves the SQL is
// self-consistent; this proves it matches what `gw2index` actually writes.
// ---------------------------------------------------------------------------

namespace {

/// @brief Open the workspace's real index, or skip.
/// @see docs/generating-data.md for how gw2_index.db is produced.
void open_real_index() {
    const char* env = std::getenv("GW2_TEST_INDEX_DB");
    std::string err;
    if (env && *env) {
        std::string path(env);
        if (castlemist::db::open(std::wstring(path.begin(), path.end()), err)) return;
        SKIP("GW2_TEST_INDEX_DB did not open: " + err);
    }
    // The test binary runs from build/<preset>/bin/, so three levels up is the
    // repository root and dumps/index/ is where tools/gw2index writes.
    for (const wchar_t* candidate : {
             L"../../../dumps/index/gw2_index.db",
             L"dumps/index/gw2_index.db",
             L"../dumps/index/gw2_index.db",
         }) {
        if (castlemist::db::open(candidate, err)) return;
    }
    SKIP("no gw2_index.db (set GW2_TEST_INDEX_DB)");
}

} // namespace

CM_TEST(real_index, matches_the_schema_the_indexer_writes) {
    open_real_index();
    CHECK(castlemist::db::is_open());

    // A full Gw2.dat index holds hundreds of thousands of entries.
    CHECK(castlemist::db::entry_count() > 100000);
    CHECK_FALSE(castlemist::db::dat_path().empty());

    auto types = castlemist::db::types();
    CHECK_FALSE(types.empty());

    auto containers = castlemist::db::containers();
    CHECK_FALSE(containers.empty());
    bool has_cntc = false;
    for (const std::string& c : containers) has_cntc = has_cntc || c == "cntc";
    CHECK(has_cntc);

    castlemist::db::close();
}

// The cntc entries the extract tests use must actually be indexed as cntc.
CM_TEST(real_index, finds_the_cntc_packfiles) {
    open_real_index();
    auto cntc = castlemist::db::query_base_ids("packfile", "cntc", 0, false, false, 100);
    CHECK_FALSE(cntc.empty());

    castlemist::db::EntryInfo info = castlemist::db::lookup(cntc[0]);
    CHECK(info.found);
    CHECK_EQ(info.container, std::string("cntc"));
    CHECK(info.size_final > info.size);   // a cntc is heavily compressed
    castlemist::db::close();
}

CM_TEST(index_db, close_is_idempotent) {
    TempDb db("close");
    db.exec(kSchema);
    std::string err;
    CHECK(castlemist::db::open(db.wpath(), err));
    castlemist::db::close();
    castlemist::db::close();
    CHECK_FALSE(castlemist::db::is_open());
}

CM_TEST(index_db, api_aliases_are_searchable_and_models_require_geometry) {
    using namespace castlemist::db;
    TempDb fixture("api_names");
    fixture.exec(kSchema);
    std::string err;
    CHECK(open(fixture.wpath(), err));
    CHECK(load_api_catalog().labels.empty());
    close();
    fixture.exec(R"(
        CREATE TABLE api_objects(type INTEGER,data_id INTEGER,name TEXT);
        CREATE TABLE api_assets(type INTEGER,data_id INTEGER,file_id INTEGER);
        INSERT INTO api_objects VALUES (35,7,'Sword 100%'),(66,7,'Snow Garden');
        INSERT INTO entries(base_id,container) VALUES(104,'MODL');
        INSERT INTO file_ids VALUES(123,101),(124,104);
        INSERT INTO api_assets VALUES (35,7,2440959),(66,7,2440959),(35,7,123),(35,7,124);
    )");
    CHECK(open(fixture.wpath(), err));
    auto api = load_api_catalog();
    CHECK(api.labels.at(100) == L"Snow Garden");
    CHECK_EQ(api.item_models.at(7).size(), size_t{1});
    CHECK_EQ(api.item_models.at(7).front(), 2440959u);
    ContentFilter filter;
    filter.api_name = L"sWorD 100%";
    auto results = [&]() { return query_base_ids("", "", filter, 0, false, false, 10); };
    CHECK_EQ(results().size(), size_t{3});
    filter.named_models = true;
    CHECK(results() == std::vector<uint32_t>{100});
    filter.api_name = L"Snow";
    CHECK(results() == std::vector<uint32_t>{100});
    filter.api_name = L"xyz";
    CHECK(results().empty());
}

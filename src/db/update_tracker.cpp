#include "castlemist/db/update_tracker.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/native/gw2dat.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace castlemist::updates {
namespace {
constexpr uint64_t seed = 14695981039346656037ull;
constexpr uint64_t prime = 1099511628211ull;
constexpr uint64_t max_rows = 10000000;
constexpr uint64_t max_refs = 1000000;
constexpr uint64_t max_pack_bytes = 512ull * 1024 * 1024;
constexpr char magic[] = "CMUPD001";

void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void check_cancel(const std::atomic<bool>* cancel) {
    if (cancel && cancel->load()) throw std::runtime_error("Cancelled");
}
void hash_byte(uint64_t& h, uint8_t b) { h = (h ^ b) * prime; }
void hash_number(uint64_t& h, uint64_t value) {
    for (int i = 0; i < 8; ++i) { hash_byte(h, static_cast<uint8_t>(value)); value >>= 8; }
}
template<class T> void unique_sort(std::vector<T>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

using Db = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
Statement query(sqlite3* db, const char* sql) {
    sqlite3_stmt* raw = nullptr;
    int rc = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
    Statement result(raw, sqlite3_finalize);
    if (rc != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db));
    return result;
}
std::string text(sqlite3_stmt* st, int col) {
    auto p = sqlite3_column_text(st, col);
    return p ? reinterpret_cast<const char*>(p) : "";
}

struct Indexed {
    std::string kind;
};
// Never trust a stale index merely because meta.dat_path matches. Verify the
// actual rows in a single SQLite read transaction. Rows from unused/truncated
// old archives are not allowed to supply current cntc candidates.
std::vector<Indexed> validate_index(const Gw2Dat& dat, const std::filesystem::path& path,
                                   std::vector<uint32_t>& packs, uint64_t& unclassified, const Progress& report,
                                   const std::atomic<bool>* cancel) {
    sqlite3* raw = nullptr;
    auto utf8 = path.u8string();
    int rc = sqlite3_open_v2(reinterpret_cast<const char*>(utf8.c_str()), &raw,
                             SQLITE_OPEN_READONLY, nullptr);
    Db db(raw, sqlite3_close);
    if (rc != SQLITE_OK) throw std::runtime_error(raw ? sqlite3_errmsg(raw) : "Cannot open index");
    auto q = query(db.get(), "SELECT base_id,offset,size,crc,comp_flag,type,container,error FROM entries ORDER BY base_id");
    const auto& rows = dat.mft_data_list;
    std::vector<Indexed> info(rows.size());
    size_t i = 0;
    while ((rc = sqlite3_step(q.get())) == SQLITE_ROW) {
        if (i >= rows.size()) break; // trailing rows left by old index; not part of this DAT
        if ((i & 4095) == 0) {
            check_cancel(cancel);
            if (report) report("Validating index", i, rows.size());
        }
        auto num = [&](int col) { return uint64_t(sqlite3_column_int64(q.get(), col)); };
        const auto& e = rows[i];
        if (num(0) != i + 1 || num(1) != e.offset || num(2) != e.size ||
            num(3) != e.crc || num(4) != e.compression_flag)
            throw std::runtime_error("Index does not match DAT at Base ID " + std::to_string(i + 1) +
                                     ". Finish rebuilding the index and reopen it.");
        const auto container = text(q.get(), 6);
        info[i].kind = container.empty() ? text(q.get(), 5) : container;
        if (e.used() && e.size && i + 1 >= ARCHIVE_FIRST_FILE_INDEX) {
            const auto error = text(q.get(), 7);
            if (error.rfind("read:", 0) == 0 || error.rfind("decode:", 0) == 0 || info[i].kind.empty())
                ++unclassified;
            if (container == "cntc") packs.push_back(uint32_t(i + 1));
        }
        ++i;
    }
    require(rc == SQLITE_DONE || (rc == SQLITE_ROW && i == rows.size()), "Failed reading index");
    require(i == rows.size(), "Index is incomplete. Finish building it first.");
    return info;
}

uint64_t asset_fingerprint(const Gw2Dat& dat, uint32_t base) {
    const auto& e = dat.mft_data_list.at(base - 1);
    uint64_t h = seed;
    auto add = [&](const MftData& row) {
        hash_number(h, row.stream_id()); hash_number(h, row.crc);
        hash_number(h, row.size); hash_number(h, row.compression_flag);
    };
    if (!e.next_stream()) add(e);
    else for (auto i : collect_archive_stream_chain(dat, base - 1)) add(dat.mft_data_list[i]);
    return h;
}
std::vector<uint8_t> read_pack(const Gw2Dat& dat, uint32_t base) {
    const auto& e = dat.mft_data_list.at(base - 1);
    require(e.size && e.size < max_pack_bytes, "cntc stored size exceeds tracker limit");
    auto bytes = cmp::decode_archive_payload(read_entry_bytes(dat.file_info.file_path, e),
                                   e.extra_bytes(), size_t(max_pack_bytes));
    require(bytes.size() < max_pack_bytes, "cntc decoded size exceeds tracker limit");
    return bytes;
}
uint64_t object_key(const core::ContentRecord& r) {
    const bool public_id = r.type == 35 || r.type == 51 || r.type == 66;
    const uint32_t id = public_id ? r.data_id : r.uid;
    return id ? (uint64_t(r.type) << 32) | id : 0;
}

// Binary snapshot: little endian integers, length-prefixed strings/vectors,
// checksum of all fields (including the magic), no native struct serialization.
// Bounds are applied before allocation; a truncated input never becomes a
// partial snapshot. This is not a cryptographic authentication format.
struct Writer {
    std::ofstream out;
    uint64_t hash = seed;
    explicit Writer(const std::filesystem::path& path) : out(path, std::ios::binary | std::ios::trunc) {
        require(bool(out), "Cannot create snapshot");
    }
    void bytes(const char* p, size_t n, bool hashing = true) {
        out.write(p, std::streamsize(n));
        require(bool(out), "Failed writing snapshot");
        if (hashing) for (size_t i = 0; i < n; ++i) hash_byte(hash, uint8_t(p[i]));
    }
    void number(uint64_t value, unsigned n = 8, bool hashing = true) {
        char b[8]; for (unsigned i = 0; i < n; ++i) b[i] = char(value >> (8 * i));
        bytes(b, n, hashing);
    }
    void string(const std::string& s) {
        require(s.size() <= 65536, "Snapshot string too long");
        number(s.size(), 4); bytes(s.data(), s.size());
    }
};
struct Reader {
    std::ifstream in;
    uint64_t remaining, hash = seed;
    explicit Reader(const std::filesystem::path& path)
        : in(path, std::ios::binary), remaining(std::filesystem::file_size(path)) {
        require(bool(in), "Cannot open snapshot");
    }
    void bytes(char* p, size_t n, bool hashing = true) {
        require(n <= remaining && bool(in.read(p, std::streamsize(n))), "Truncated snapshot");
        remaining -= n;
        if (hashing) for (size_t i = 0; i < n; ++i) hash_byte(hash, uint8_t(p[i]));
    }
    uint64_t number(unsigned n = 8, bool hashing = true) {
        char b[8]; bytes(b, n, hashing);
        uint64_t value = 0;
        for (unsigned i = 0; i < n; ++i) value |= uint64_t(uint8_t(b[i])) << (8 * i);
        return value;
    }
    std::string string() {
        const auto n = number(4);
        require(n <= 65536 && n <= remaining, "Invalid snapshot string size");
        std::string s(size_t(n), '\0'); bytes(s.data(), s.size()); return s;
    }
    size_t count(uint64_t max, uint64_t minimum_bytes) {
        auto n = number(4);
        require(n <= max && n <= remaining / minimum_bytes, "Invalid snapshot row count");
        return size_t(n);
    }
};
} // namespace

Snapshot capture(const std::string& dat_path, const std::filesystem::path& index_path,
                 const std::string& label, const Progress& report, const std::atomic<bool>* cancel) {
    check_cancel(cancel);
    Snapshot result;
    result.label = label;
    result.captured = uint64_t(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    const auto stamp = std::filesystem::last_write_time(dat_path);
    Gw2Dat dat;
    if (report) report("Reading DAT MFT", 0, 0);
    load_dat_file(dat, dat_path);
    result.archive_size = dat.file_info.file_size;
    std::vector<uint32_t> packs;
    auto info = validate_index(dat, index_path, packs, result.unclassified_rows, report, cancel);
    const auto root = get_by_base_id(dat, core::content_root_file_id);
    require(root && std::find(packs.begin(), packs.end(), root) != packs.end(),
            "Root cntc not indexed; open a complete current Gw2.dat index");
    auto root_pack = core::read_content_pack(read_pack(dat, root), false, true);
    require(root_pack.valid && !root_pack.files.empty(), "Invalid root cntc file table");
    auto files = std::move(root_pack.files);
    const auto& mapped = dat.mft_file_id_data_list;
    result.assets.reserve(mapped.size());
    std::unordered_map<uint32_t, uint64_t> fingerprints;
    for (size_t i = 0; i < mapped.size(); ++i) {
        if ((i & 4095) == 0) { check_cancel(cancel); if (report) report("Capturing assets", i, mapped.size()); }
        const auto [id, base] = mapped[i];
        if (!id || base < ARCHIVE_FIRST_FILE_INDEX || base > dat.mft_data_list.size()) continue;
        const auto& e = dat.mft_data_list[base - 1];
        if (!e.used()) continue;
        if (!result.assets.empty() && result.assets.back().file_id == id) {
            require(result.assets.back().base_id == base, "Ambiguous DAT File ID mapping");
            continue;
        }
        auto [it, inserted] = fingerprints.try_emplace(base, 0);
        if (inserted) it->second = asset_fingerprint(dat, base);
        result.assets.push_back({id, base, it->second, info[base - 1].kind});
    }
    struct Pending { uint64_t key, fingerprint; std::vector<uint32_t> refs; };
    std::vector<Pending> records;
    for (size_t i = 0; i < packs.size(); ++i) {
        check_cancel(cancel);
        if (report) report("Parsing cntc packs", i, packs.size());
        auto pack = packs[i] == root ? std::move(root_pack) : core::read_content_pack(read_pack(dat, packs[i]), false, true);
        if (!pack.valid) throw std::runtime_error("Invalid cntc at Base ID " + std::to_string(packs[i]));
        result.skipped_records += pack.skipped_records;
        for (const auto& r : pack.records) {
            auto key = object_key(r);
            if (!key) { ++result.skipped_records; continue; }
            Pending p{key, r.snapshot_hash, {}};
            // Preserve reference order in the record fingerprint as well as the
            // sorted reverse lookup list: a slot changing roles is a change.
            for (uint32_t index : r.file_indices) {
                uint32_t fid = index < files.size() ? files[index] : 0;
                if (!fid) ++result.unresolved_refs;
                else p.refs.push_back(fid);
                hash_number(p.fingerprint, fid);
            }
            unique_sort(p.refs);
            records.push_back(std::move(p));
        }
    }
    require(!records.empty(), "No identifiable cntc objects found");
    std::sort(records.begin(), records.end(), [](const auto& a, const auto& b) {
        return std::tie(a.key, a.fingerprint, a.refs) < std::tie(b.key, b.fingerprint, b.refs);
    });
    for (auto& p : records) {
        if (result.objects.empty() || result.objects.back().key != p.key)
            result.objects.push_back({p.key, seed, {}});
        auto& o = result.objects.back();
        hash_number(o.fingerprint, p.fingerprint);
        o.files.insert(o.files.end(), p.refs.begin(), p.refs.end());
    }
    for (auto& o : result.objects) unique_sort(o.files);
    check_cancel(cancel);
    require(stamp == std::filesystem::last_write_time(dat_path) &&
            result.archive_size == std::filesystem::file_size(dat_path),
            "DAT changed during capture. Close GW2/launcher and try again.");
    return result;
}

void save(const std::filesystem::path& path, const Snapshot& s, const std::atomic<bool>* cancel) {
    require(!std::filesystem::exists(path), "Snapshot already exists; choose a new file");
    auto temp = path; temp += ".part";
    require(!std::filesystem::exists(temp), "Temporary snapshot already exists; choose a new file");
    try {
        Writer w(temp);
        w.bytes(magic, sizeof(magic) - 1);
        w.string(s.label); w.number(s.captured); w.number(s.archive_size);
        w.number(s.unresolved_refs); w.number(s.skipped_records); w.number(s.unclassified_rows);
        require(s.assets.size() <= max_rows && s.objects.size() <= max_rows, "Too many snapshot rows");
        w.number(s.assets.size(), 4);
        for (const auto& a : s.assets) {
            check_cancel(cancel);
            w.number(a.file_id, 4); w.number(a.base_id, 4); w.number(a.fingerprint); w.string(a.kind);
        }
        w.number(s.objects.size(), 4);
        for (const auto& o : s.objects) {
            check_cancel(cancel);
            w.number(o.key); w.number(o.fingerprint);
            require(o.files.size() <= max_refs, "Too many object references");
            w.number(o.files.size(), 4);
            for (uint32_t id : o.files) w.number(id, 4);
        }
        w.number(w.hash, 8, false);
        w.out.close(); require(bool(w.out), "Failed closing snapshot");
        check_cancel(cancel);
        require(!std::filesystem::exists(path), "Snapshot already exists");
        std::filesystem::rename(temp, path);
    } catch (...) {
        std::error_code ec; std::filesystem::remove(temp, ec); throw;
    }
}

Snapshot load(const std::filesystem::path& path, const std::atomic<bool>* cancel) {
    Reader r(path);
    char sig[sizeof(magic) - 1]; r.bytes(sig, sizeof sig);
    require(std::equal(sig, sig + sizeof sig, magic), "Unsupported snapshot format/version");
    Snapshot s;
    s.label = r.string(); s.captured = r.number(); s.archive_size = r.number();
    s.unresolved_refs = r.number(); s.skipped_records = r.number(); s.unclassified_rows = r.number();
    const auto assets = r.count(max_rows, 20);
    // Do not reserve millions of rows based only on an untrusted header.
    for (size_t i = 0; i < assets; ++i) {
        check_cancel(cancel);
        Asset a{uint32_t(r.number(4)), uint32_t(r.number(4)), r.number(), r.string()};
        require(a.file_id && a.base_id && (s.assets.empty() || a.file_id > s.assets.back().file_id),
                "Invalid or unordered asset IDs");
        s.assets.push_back(std::move(a));
    }
    const auto objects = r.count(max_rows, 20);
    for (size_t i = 0; i < objects; ++i) {
        check_cancel(cancel);
        Object o{r.number(), r.number(), {}};
        require(uint32_t(o.key) && (s.objects.empty() || o.key > s.objects.back().key), "Invalid or unordered objects");
        const auto refs = r.count(max_refs, 4);
        for (size_t j = 0; j < refs; ++j) {
            uint32_t id = uint32_t(r.number(4));
            require(id && (o.files.empty() || id > o.files.back()), "Invalid or unordered references");
            o.files.push_back(id);
        }
        s.objects.push_back(std::move(o));
    }
    const auto hash = r.hash;
    require(r.number(8, false) == hash && r.remaining == 0, "Invalid snapshot checksum or trailing data");
    return s;
}

const Asset* find_asset(const Snapshot& s, uint32_t id) {
    auto it = std::lower_bound(s.assets.begin(), s.assets.end(), id, [](const auto& a, uint32_t i) { return a.file_id < i; });
    return it != s.assets.end() && it->file_id == id ? &*it : nullptr;
}
const Object* find_object(const Snapshot& s, uint64_t key) {
    auto it = std::lower_bound(s.objects.begin(), s.objects.end(), key, [](const auto& o, uint64_t k) { return o.key < k; });
    return it != s.objects.end() && it->key == key ? &*it : nullptr;
}
bool matches_asset(Gw2Dat& dat, const Asset& asset) {
    const auto base = get_by_base_id(dat, asset.file_id);
    if (!base || base > dat.mft_data_list.size() || !dat.mft_data_list[base - 1].used()) return false;
    try { return asset_fingerprint(dat, base) == asset.fingerprint; }
    catch (const std::exception&) { return false; }
}
uint8_t chat_header(uint64_t key) {
    switch (uint32_t(key >> 32)) { case 35: return 0x02; case 66: return 0x0A; case 51: return 0x0B; default: return 0; }
}
const char* status_name(Status s) {
    switch (s) { case Status::Added: return "Added"; case Status::Modified: return "Modified"; case Status::Removed: return "Removed"; }
    return "?";
}

Delta compare(const Snapshot& before, const Snapshot& after, const std::atomic<bool>* cancel) {
    Delta d;
    size_t a = 0, b = 0;
    while (a < before.assets.size() || b < after.assets.size()) {
        check_cancel(cancel);
        if (b == after.assets.size() || (a < before.assets.size() && before.assets[a].file_id < after.assets[b].file_id))
            d.assets.push_back({before.assets[a++].file_id, Status::Removed, {}});
        else if (a == before.assets.size() || after.assets[b].file_id < before.assets[a].file_id)
            d.assets.push_back({after.assets[b++].file_id, Status::Added, {}});
        else {
            if (before.assets[a].fingerprint != after.assets[b].fingerprint)
                d.assets.push_back({after.assets[b].file_id, Status::Modified, {}});
            ++a; ++b;
        }
    }
    std::unordered_map<uint32_t, size_t> changed;
    changed.reserve(d.assets.size());
    for (size_t i = 0; i < d.assets.size(); ++i) changed.emplace(d.assets[i].file_id, i);
    auto mark = [&](const Object* o) {
        bool hit = false;
        if (o) for (auto id : o->files) {
            auto it = changed.find(id);
            if (it != changed.end()) { d.assets[it->second].owners.push_back(o->key); hit = true; }
        }
        return hit;
    };
    a = b = 0;
    while (a < before.objects.size() || b < after.objects.size()) {
        check_cancel(cancel);
        const Object* old = nullptr; const Object* now = nullptr;
        if (b == after.objects.size() || (a < before.objects.size() && before.objects[a].key < after.objects[b].key)) old = &before.objects[a++];
        else if (a == before.objects.size() || after.objects[b].key < before.objects[a].key) now = &after.objects[b++];
        else { old = &before.objects[a++]; now = &after.objects[b++]; }
        bool asset = mark(old); asset = mark(now) || asset;
        if (!old) d.objects.push_back({now->key, Status::Added, false, false, asset});
        else if (!now) d.objects.push_back({old->key, Status::Removed, false, false, asset});
        else {
            bool data = old->fingerprint != now->fingerprint;
            bool refs = old->files != now->files;
            if (data || refs || asset) d.objects.push_back({now->key, Status::Modified, data, refs, asset});
        }
    }
    for (auto& change : d.assets) unique_sort(change.owners);
    return d;
}
} // namespace castlemist::updates

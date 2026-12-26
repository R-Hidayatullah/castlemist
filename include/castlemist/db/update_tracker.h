#pragma once

// Offline, independent of the live content-map cache. File IDs are stable
// comparison keys; Base IDs and physical offsets are only navigation metadata.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct Gw2Dat;

namespace castlemist::updates {

struct Asset {
    uint32_t file_id = 0, base_id = 0;
    uint64_t fingerprint = 0; // CRC/size/codec/stream metadata, NOT a payload hash
    std::string kind;
};
struct Object {
    uint64_t key = 0; // (type << 32) | public ID (item/skin/outfit), otherwise UID
    uint64_t fingerprint = 0; // combined serialized record fingerprints
    std::vector<uint32_t> files; // sorted unique, resolved against the root table
};
struct Snapshot {
    std::string label; // optional user-supplied build label, not an API lookup
    uint64_t captured = 0; // UTC Unix seconds
    uint64_t archive_size = 0;
    uint64_t unresolved_refs = 0;
    uint64_t skipped_records = 0;
    uint64_t unclassified_rows = 0; // used archive rows whose index read/decode failed
    std::vector<Asset> assets; // sorted unique by file_id
    std::vector<Object> objects; // sorted unique by key
};

enum class Status { Added, Modified, Removed };
struct AssetChange {
    uint32_t file_id;
    Status status;
    std::vector<uint64_t> owners; // old OR new direct cntc references
};
struct ObjectChange {
    uint64_t key;
    Status status;
    bool data_changed = false, references_changed = false, asset_changed = false;
};
struct Delta {
    std::vector<AssetChange> assets;
    std::vector<ObjectChange> objects;
};

using Progress = std::function<void(const char*, size_t, size_t)>;

// Requires a complete, matching gw2index DB to enumerate cntc packs and label
// File IDs. Reads a fresh DAT, validates index metadata, parses cntc independently
// (including objects without asset references). Throws on failure/cancellation.
Snapshot capture(const std::string& dat_path, const std::filesystem::path& index_path,
                 const std::string& label, const Progress& progress = {},
                 const std::atomic<bool>* cancel = nullptr);

// Versioned, compact binary snapshots, with bounded reads and a checksum.
// Save refuses to overwrite an existing file. No live archive bytes are copied.
void save(const std::filesystem::path& path, const Snapshot& snapshot,
          const std::atomic<bool>* cancel = nullptr);
Snapshot load(const std::filesystem::path& path, const std::atomic<bool>* cancel = nullptr);
Delta compare(const Snapshot& before, const Snapshot& after, const std::atomic<bool>* cancel = nullptr);

const Asset* find_asset(const Snapshot& snapshot, uint32_t id);
const Object* find_object(const Snapshot& snapshot, uint64_t key);
bool matches_asset(Gw2Dat& dat, const Asset& asset);
uint8_t chat_header(uint64_t key); // 0 for unverified UID types
const char* status_name(Status status);

} // namespace castlemist::updates

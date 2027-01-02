#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace castlemist::core {

// PackContent layout and shared table location from spjinx/castlemist
// (content_map.cpp and content_schema.h). Index zero is a valid file reference.
constexpr uint32_t content_root_file_id = 1282830;

// Byte offsets from the start of a PF64 object. Zero means unmapped.
struct ContentFields {
    const char* label = nullptr;
    uint32_t name = 0, icon = 0, model = 0;
};
ContentFields content_fields(uint32_t type);

struct ContentRecord {
    uint32_t type, uid, data_id;
    std::vector<uint32_t> file_indices;
    std::vector<std::string> strings;
    // Global txtm ID, independent of the pack's local string fixups.
    uint32_t name_text_id = 0;
    // Only file fixups can populate these fields. Slot zero is valid even
    // when the shared table lives in another pack.
    std::optional<uint32_t> icon_index, model_index, sound_index;
    std::vector<uint32_t> additional_model_indices;
    // Opt-in snapshot fingerprint of serialized object bytes (file-index
    // fixups are zeroed; resolved File IDs are compared separately).
    uint64_t snapshot_hash = 0;
    // Serialized GUID bytes (no Windows GUID byte-order conversion).
    std::array<uint8_t, 16> guid{};
};

struct ContentPack {
    bool valid = false;
    std::vector<uint32_t> files; // present only on the root pack
    std::vector<ContentRecord> records;
    size_t skipped_records = 0;
};

ContentPack read_content_pack(const std::vector<uint8_t>& bytes, bool read_strings = false,
                              bool snapshot_records = false, uint32_t only_type = UINT32_MAX);
std::vector<uint32_t> content_files(const std::vector<uint8_t>& bytes);

// A cross-pack reference addresses a pack ordinal and a byte offset, never a
// public ID. Only links to the starts of other recognized objects survive.
struct WikiRecord {
    uint64_t key = 0;
    uint32_t type = 0, uid = 0, data_id = 0, name = 0, description = 0, note = 0;
    uint32_t icon = 0, model = 0, sound = 0;
    std::vector<uint32_t> files;
    std::vector<uint64_t> links;
};
std::vector<WikiRecord> read_wiki_content(const std::function<std::vector<uint8_t>(uint32_t)>& load);

struct ExplorerItem {
    uint32_t type = 0, id = 0, name_text_id = 0, icon = 0;
    uint32_t family = 0; // default skin ID for mounts, slot for novelties
    std::vector<uint32_t> models;
};

struct ExplorerCatalog {
    std::vector<ExplorerItem> items;
    unsigned missing_packs = 0;
};

// The floor number is signed and local to a continent. Several maps may
// share the same rectangle and even the same paged artwork.
struct MapPlacement {
    uint32_t id, flags, type;
    int default_floor;
    std::array<float, 4> rect;
};
struct MapFloor {
    uint32_t width, height;
    int number;
    std::array<uint32_t, 5> detail; // 32, 8, 4, 2, 1 continent units per pixel
    std::vector<MapPlacement> maps;
};
struct MapCatalog {
    std::vector<MapFloor> floors;
    std::vector<std::pair<uint32_t, uint32_t>> insights; // public point ID, icon file
};
MapCatalog read_map_catalog(const std::function<std::vector<uint8_t>(uint32_t)>& load);

// Reads one pack at a time. The callback takes a stable cntc file ID.
ExplorerCatalog read_explorer_catalog(const std::function<std::vector<uint8_t>(uint32_t)>& load);

} // namespace castlemist::core

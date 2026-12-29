#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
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
    std::optional<uint32_t> icon_index, model_index;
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

} // namespace castlemist::core

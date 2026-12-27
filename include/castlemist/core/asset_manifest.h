#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace castlemist::core {

// The client calls asset_id "baseId". It is a logical ID, distinct from
// CastleMist's one-based MFT row. Resolve file_id through the target DAT.
struct ManifestRecord {
    uint32_t asset_id, file_id, size, flags;
};
struct ManifestGroup {
    uint32_t id, file_id, size, flags;
    std::wstring name;
};
struct ManifestExtra {
    uint32_t asset_id, file_id, size, file_type;
};
struct ManifestStream {
    uint32_t parent, stream;
};
struct AssetManifest {
    bool directory = false;
    uint32_t build = 0;
    std::vector<ManifestGroup> groups;
    std::vector<ManifestExtra> extras;
    uint64_t total_size = 0;
    std::vector<ManifestRecord> records;
    std::vector<ManifestStream> streams;
    uint32_t property_count = 0, property_refs = 0;
};

// Throws on malformed or unsupported data.
AssetManifest parse_manifest(const std::vector<uint8_t>& bytes);
std::wstring manifest_summary(const AssetManifest& manifest);

} // namespace castlemist::core

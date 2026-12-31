#ifndef INDEX_DB_H
#define INDEX_DB_H

#include "castlemist/core/asset_manifest.h"

// Read-only accessor for a gw2index / gw2local SQLite index (see gw2index-tool).
// Lets the browser navigate/filter a huge .dat by pre-computed type/container/
// chunk metadata without re-scanning. Preview still extracts from the .dat.

#include <array>
#include <cstdint>
#include <optional>
#include <functional>
#include <string>
#include <vector>
#include <unordered_map>

namespace castlemist::db {

bool open(const std::wstring& db_path, std::string& err);
bool open_default_index(); // shared startup search for the desktop and web browsers
bool matches_archive(const std::wstring& path, uint64_t size, size_t mft_entries);
void close();
bool is_open();

std::wstring dat_path();      // meta.dat_path (the archive this index was built from)
size_t       entry_count();
std::wstring index_path();

// Public map/decoration IDs can have several direct references. Keep all
// distinct renderable candidates so the importer can reject ambiguity.
struct HomesteadAssets {
    struct Asset { uint32_t fileId, baseId; };
    std::vector<Asset> maps;
    std::unordered_map<uint32_t, std::vector<Asset>> decorations;
};
HomesteadAssets homestead_assets(uint32_t mapId);

struct ApiCatalog {
    struct EquipmentModel {
        uint32_t type, id, skin, file, base;
        std::string kind;
    };
    std::vector<EquipmentModel> equipment;
    std::unordered_map<uint64_t, uint32_t> icons; // content key -> archive icon file ID
    std::unordered_map<uint32_t, std::wstring> labels; // base ID -> preferred display name
    std::unordered_map<uint64_t, std::wstring> names;  // content type + public ID
    std::unordered_map<uint32_t, std::vector<uint32_t>> item_models;
    std::unordered_map<uint32_t, uint32_t> item_skins;
    static uint64_t key(uint32_t type, uint32_t id) { return (uint64_t(type) << 32) | id; }
};
ApiCatalog load_api_catalog(); // API first, then local content names and model hints
// Resolve global name IDs for one content selection, including objects without assets.
std::unordered_map<uint32_t, std::wstring> content_names(const std::vector<uint32_t>& text_ids);
std::wstring api_references(uint32_t base_id);
std::wstring archive_references(uint32_t base_id);
bool has_manifests();
std::wstring manifest_references(uint32_t base_id);
core::AssetManifest manifest_directory();
// Only return a complete group from the requested build and file version.
std::optional<core::AssetManifest> manifest_group(uint32_t build, const core::ManifestGroup& group);

struct DyeShift {
    float brightness, contrast, hue, saturation, lightness;
};
using DyeSlots = std::array<std::optional<DyeShift>, 4>;
using DyeIds = std::array<uint32_t, 4>; // zero selects that skin channel's default
DyeSlots default_dyes(uint32_t model_base, const std::wstring& race, uint32_t skin_id = 0,
                      const DyeIds& colors = {});


std::vector<std::string> types();       // distinct entries.type,      sorted
std::vector<std::string> containers();  // distinct non-empty container, sorted

/// Streams every (base_id, type, container) row so the caller can build an
/// in-memory lookup for the list columns (one query, no per-row round trips).
void load_meta_map(const std::function<void(uint32_t base_id, const char* type, const char* container)>& cb);

/// Streams every (base_id, size_final) row -- the REAL decompressed size, which the
/// MFT header does not carry for compressed entries (its uncompressed_size field is
/// unknown when extraBytes != 0). Lets the browser show/sort a true "Uncompressed"
/// column without decompressing anything.
void load_size_map(const std::function<void(uint32_t base_id, long long size_final)>& cb);

/// @brief Narrows a query by what an entry actually *contains*, not just its type.
///
/// The container fourcc is often too coarse to be useful. 198330 entries declare
/// the `MODL` container, but only 183166 carry a `GEOM` chunk -- the other 15164
/// are animation-only files reusing the same container, and they have no mesh to
/// show. Likewise `texture` covers ATEX/ATEU/ATEP/CTEX/DDS, which decode
/// differently and are rarely wanted together.
///
/// Empty fields mean "don't care". Both chunk predicates are backed by
/// `ix_chunks_fourcc` / `ix_chunks_base`, so they stay cheap over ~1.4M rows.
struct ContentFilter {
    /// entries.magic must be one of these, e.g. {"ATEX","ATEU"} or {"DDS "} (note
    /// the trailing pad). A set rather than one value because the ArenaNet texture
    /// magics are a FAMILY -- the decoder accepts ATEX/ATTX/ATEC/ATEP/ATEU/ATET,
    /// and the archive also carries CTEX -- and "any texture" has to span them.
    std::vector<std::string> magics;
    std::string require_chunk;  ///< keep only entries carrying this chunk fourcc, e.g. "GEOM".
    std::string exclude_chunk;  ///< keep only entries NOT carrying this chunk fourcc.
    std::wstring api_name;
    bool named_models = false;
    std::wstring manifest_name; ///< Case-insensitive substring of an ARMF group name.
    uint32_t manifest_asset = 0; ///< Exact logical asset ID, resolved through its MFST file ID.
    bool empty() const {
        return !named_models && api_name.empty() && manifest_name.empty() && !manifest_asset &&
               magics.empty() && require_chunk.empty() && exclude_chunk.empty();
    }
};

/// Filtered base_ids. type/container empty = any. If id_active, restrict to the
/// given id (by base_id, or by file_id when id_by_fileid). Capped at `limit`.
std::vector<uint32_t> query_base_ids(const std::string& type, const std::string& container,
                                     uint32_t id_value, bool id_by_fileid, bool id_active, int limit);

/// As above, additionally narrowed by what the entry contains.
std::vector<uint32_t> query_base_ids(const std::string& type, const std::string& container,
                                     const ContentFilter& content,
                                     uint32_t id_value, bool id_by_fileid, bool id_active, int limit);

/// @brief One indexed entry: type, sizes, verified compression truth and chunk list.
struct EntryInfo {
    bool found = false;
    std::string type, container, error, magic;
    long long size = 0, size_stripped = 0, size_final = 0;
    int comp_flag = 0, actually_compressed = 0; // raw extraBytes; decoded codec state
    std::vector<std::string> chunks;  // "fourcc v# (variant)"
};
EntryInfo lookup(uint32_t base_id);

struct TextureMip {
    int level, width, height;
    uint32_t flags;
    long long surface_bytes;
};

struct TextureMetadata {
    bool found = false, complete = false;
    std::string fourcc, error;
    int format_id = -1, width = 0, height = 0, mip_count = 0;
    long long surface_bytes = 0;
    std::vector<TextureMip> mips;
};

// Older indexes have no texture tables and return found == false.
TextureMetadata lookup_texture(uint32_t base_id);

} // namespace castlemist::db

#endif // INDEX_DB_H

#ifndef GW2DAT_H
#define GW2DAT_H

#include <cstdint>
#include <cstddef>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

constexpr size_t DAT_MAGIC_NUMBER = 3;
constexpr size_t MFT_MAGIC_NUMBER = 4;
constexpr uint32_t ARCHIVE_DIRECTORY_INDEX = 2;
constexpr uint32_t ARCHIVE_MFT_INDEX = 3;
constexpr size_t MFT_ENTRY_INDEX_NUM = ARCHIVE_DIRECTORY_INDEX - 1; // vector index
constexpr size_t CHUNK_SIZE = 0x10000; // retail payload CRC framing, not header block size
// Archive3 indices include the MFT header row; Castlemist's vector does not.
constexpr uint32_t ARCHIVE_FIRST_FILE_INDEX = 16;
constexpr uint8_t ARCHIVE_FLAG_ENTRY_USED = 0x01;
constexpr uint8_t ARCHIVE_FLAG_FIRST_STREAM = 0x02;

#pragma pack(push, 1)
struct DatHeader {
    uint8_t version;
    char identifier[DAT_MAGIC_NUMBER];
    uint32_t header_size;
    uint32_t unknown_field;
    uint32_t chunk_size; // Archive3 allocation block size (legacy member name)
    uint32_t crc;
    uint32_t unknown_field_2;
    uint64_t mft_offset;
    uint32_t mft_size;
    uint32_t flag; // header status bits; bit 1 means modification in progress
    uint32_t block_size() const noexcept { return chunk_size; }
};

struct MftHeader {
    char identifier[MFT_MAGIC_NUMBER];
    uint32_t sequence;
    uint32_t reserved08;
    uint32_t mft_entry_size; // native entry count, not an entry size (legacy name)
    uint32_t reserved10;
    uint32_t reserved14;
};
// Exact disk layout. MftData below is a compatibility/derived host object.
struct ArchiveAllocEntryWire {
    uint64_t offset;
    uint32_t size;
    uint16_t extra_bytes;
    uint8_t flags;
    uint8_t stream;
    uint32_t next_stream;
    uint32_t crc;
};
#pragma pack(pop)
static_assert(sizeof(DatHeader) == 40 && offsetof(DatHeader, mft_offset) == 24);
static_assert(sizeof(MftHeader) == 24 && offsetof(MftHeader, mft_entry_size) == 12);
static_assert(sizeof(ArchiveAllocEntryWire) == 24);
static_assert(offsetof(ArchiveAllocEntryWire, extra_bytes) == 12);
static_assert(offsetof(ArchiveAllocEntryWire, flags) == 14);
static_assert(offsetof(ArchiveAllocEntryWire, stream) == 15);
static_assert(offsetof(ArchiveAllocEntryWire, next_stream) == 16);
static_assert(offsetof(ArchiveAllocEntryWire, crc) == 20);

struct MftData {
    uint64_t original_index = 0;
    uint64_t offset = 0;
    uint32_t size = 0;
    uint16_t compression_flag = 0;
    uint16_t entry_flag = 0;
    uint32_t counter = 0;
    uint32_t crc = 0;
    uint32_t uncompressed_size = 0;

    // Original ArchiveAllocEntry names for the same on-disk fields.
    // Keep the legacy members for existing callers and database compatibility.
    // In particular, +0x0C is still interpreted as a compression indicator
    // by the retail DAT reader; its relationship to extraBytes is unresolved.
    uint16_t extra_bytes() const noexcept { return compression_flag; }
    uint8_t flags() const noexcept { return static_cast<uint8_t>(entry_flag); }
    uint8_t stream_id() const noexcept { return static_cast<uint8_t>(entry_flag >> 8); }
    uint32_t next_stream() const noexcept { return counter; } // native MFT index, 0=end
    bool used() const noexcept { return (flags() & ARCHIVE_FLAG_ENTRY_USED) != 0; }
    bool first_stream() const noexcept { return (flags() & ARCHIVE_FLAG_FIRST_STREAM) != 0; }
};

struct MftFileIdData {
    uint32_t file_id;
    uint32_t base_id;
};

static_assert(sizeof(MftFileIdData) == 8 && offsetof(MftFileIdData, base_id) == 4);

struct MftBaseIdData {
    std::vector<uint32_t> file_id;
    uint32_t base_id;
};

struct FileInfo {
    std::string file_path;
    uint64_t file_size = 0;
};

// Diagnostic only: useful for retail archives and recovery, not a replacement
// for the client's repair path. Do not reject old/minimal synthetic fixtures.
struct ArchiveMetadataChecks {
    uint32_t header_crc_computed = 0;
    uint32_t mft_crc_computed = 0;
    uint32_t mft_crc_stored = 0;
    bool header_crc_matches = false;
    bool mft_crc_available = false;
    bool mft_crc_matches = false;
    bool header_block_size_valid = false;
    bool modification_in_progress = false;
    bool mft_size_matches_count = false;
    bool mft_reserved_count_valid = false;
    bool mft_reserved08_zero = false;
    bool mft_self_row_matches = false;
    bool directory_size_multiple_of_8 = false;
    uint32_t directory_crc_stored = 0;
    uint32_t directory_crc32c_computed = 0;
    uint32_t directory_crc32_computed = 0;
    bool directory_crc_matches = false;
    bool directory_crc_uses_legacy = false;
    size_t directory_record_count = 0;
    size_t directory_unused_slots = 0;
    size_t directory_unused_nonzero_targets = 0;
    size_t directory_targets_out_of_range = 0;
};

struct Gw2Dat {
    std::ifstream dat_file;
    FileInfo file_info;
    DatHeader dat_header{};
    MftHeader mft_header{};
    ArchiveMetadataChecks metadata_checks{};
    std::vector<MftData> mft_data_list;
    std::vector<MftFileIdData> mft_file_id_data_list;
    std::vector<MftBaseIdData> mft_base_id_data_list;
};

template <typename T>
void read_from_file(std::ifstream& file, T& value) {
    if (!file.read(reinterpret_cast<char*>(&value), sizeof(T))) {
        throw std::runtime_error("Failed to read binary data from file.");
    }
}

template <typename T, size_t N>
void read_from_file(std::ifstream& file, T (&array)[N]) {
    if (!file.read(reinterpret_cast<char*>(array), sizeof(T) * N)) {
        throw std::runtime_error("Failed to read binary array from file.");
    }
}

// Parses the whole .dat (header + MFT). Only reads the header/MFT region;
// entry bytes are read on demand via read_entry_bytes() below, each through
// its own independent file handle, so this doesn't keep data_gw2.dat_file
// open (safe to call from multiple threads concurrently on the same archive,
// and safe to reload/replace a Gw2Dat while background reads of the old one
// are still in flight). Throws std::runtime_error on any parse failure.
void load_dat_file(Gw2Dat& data_gw2, const std::string& file_path);

// Reads the raw, still CRC32C-laced bytes for one MFT entry straight off
// disk, via a fresh file handle scoped to this call -- thread-safe to call
// concurrently (including from a background thread) as long as `entry` and
// `file_path` outlive the call, which is easiest to guarantee by copying
// them (both are cheap: a path string and one small POD struct).
std::vector<uint8_t> read_entry_bytes(const std::string& file_path, const MftData& entry);

// Convenience wrapper: looks up data_gw2.mft_data_list[mft_index] and calls
// read_entry_bytes(). Only safe to call from the thread that owns data_gw2
// (no synchronization -- for cross-thread use, copy the MftData entry and
// call read_entry_bytes() directly instead, see entry_extractor.h).
std::vector<uint8_t> extract_compressed_data(Gw2Dat& data_gw2, uint32_t mft_index);

// All public indices here are zero-based indices into mft_data_list. Native
// nextStream values are one-based (the MFT header occupies native index 0).
// A chain is a list of separately addressable streams, NOT a concatenated
// compressed bitstream. The original client's higher-level assembly policy
// has not been established. Ordinary single-entry extraction is unchanged.
std::vector<uint32_t> collect_archive_stream_chain(const Gw2Dat& dat, uint32_t head_index);
uint32_t select_archive_stream(const Gw2Dat& dat, uint32_t head_index, uint8_t stream_id);

// Explicit per-row read modes for testing retail chains. Raw preserves every
// stored byte; the other modes use the existing CRC-framed DAT reader. Never
// subtract extra_bytes() from size speculatively.
enum class ArchiveStreamMode { Raw, Legacy, Stored, Method0 };
std::vector<uint8_t> read_archive_entry(const std::string& file_path, const MftData& entry,
                                        ArchiveStreamMode mode = ArchiveStreamMode::Legacy);
struct ArchiveStreamData {
    uint32_t mft_index = 0;
    std::vector<uint8_t> bytes;
};
ArchiveStreamData read_archive_stream(const Gw2Dat& dat, uint32_t head_index, uint8_t stream_id,
                                      ArchiveStreamMode mode = ArchiveStreamMode::Legacy);

struct ArchiveStreamExample {
    uint32_t head_index = 0;
    std::vector<uint32_t> indices;
    std::string error;
};
struct ArchiveStreamScan {
    size_t used_rows = 0;
    size_t used_rows_with_links = 0;
    size_t used_rows_with_nonzero_stream = 0;
    size_t linked_heads = 0;
    size_t valid_chains = 0;
    size_t invalid_chains = 0;
    size_t unclaimed_linked_rows = 0;
    size_t shared_rows = 0;
    size_t longest_chain = 0;
    std::vector<ArchiveStreamExample> examples;
    std::vector<ArchiveStreamExample> errors;
};
// Metadata-only scan. Does not read or decompress entry payloads. The limit
// caps each example list, not the number of rows scanned.
ArchiveStreamScan scan_archive_streams(const Gw2Dat& dat, size_t example_limit = 20);

std::vector<uint32_t> search_by_base_id(Gw2Dat& data_gw2, uint32_t base_id);
uint32_t get_by_base_id(Gw2Dat& data_gw2, uint32_t file_id);
std::vector<uint32_t> get_by_file_id(Gw2Dat& data_gw2, uint32_t base_id);
std::vector<uint32_t> search_by_file_id(Gw2Dat& data_gw2, uint32_t file_id);

#endif // GW2DAT_H

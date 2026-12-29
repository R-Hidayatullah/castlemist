#include "castlemist/native/gw2dat.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>

#include "castlemist/native/cmp_decompress_method0.hpp"
#include <vector>

namespace {

constexpr uint64_t MFT_ROW_SIZE = sizeof(ArchiveAllocEntryWire);

bool in_file(uint64_t offset, uint64_t size, uint64_t file_size) {
    return offset <= file_size && size <= file_size - offset;
}

void parse_dat_header(Gw2Dat& data_gw2) {
    // Read the packed object as bytes, not references to packed members.
    // The packed disk structs are separate from the derived host objects.
    static_assert(sizeof(DatHeader) == 40);
    read_from_file(data_gw2.dat_file, data_gw2.dat_header);

    const auto& h = data_gw2.dat_header;
    if (std::memcmp(h.identifier, "AN\x1a", 3) != 0)
        throw std::runtime_error("Invalid DAT signature.");
    if (h.header_size < sizeof(DatHeader) || h.header_size > data_gw2.file_info.file_size)
        throw std::runtime_error("Invalid DAT header size.");
    auto& check = data_gw2.metadata_checks;
    check.header_crc_computed = castlemist::cmp::crc32c(reinterpret_cast<const uint8_t*>(&h), 16);
    check.header_crc_matches = check.header_crc_computed == h.crc;
    check.header_block_size_valid = h.chunk_size && h.chunk_size <= 65536 &&
                                    !(h.chunk_size & (h.chunk_size - 1));
    check.modification_in_progress = (h.flag & 2u) != 0;
    if (!in_file(h.mft_offset, h.mft_size, data_gw2.file_info.file_size) ||
        h.mft_size < sizeof(MftHeader))
        throw std::runtime_error("MFT region lies outside DAT.");
    if (!data_gw2.dat_file.seekg(static_cast<std::streamoff>(data_gw2.dat_header.mft_offset), std::ios::beg)) {
        throw std::runtime_error("Failed to seek into MFT offset.");
    }
}

void parse_mft_header(Gw2Dat& data_gw2) {
    static_assert(sizeof(MftHeader) == MFT_ROW_SIZE);
    read_from_file(data_gw2.dat_file, data_gw2.mft_header);
}

void parse_mft_data(Gw2Dat& data_gw2) {
    if (std::memcmp(data_gw2.mft_header.identifier, "Mft\x1a", 4) != 0)
        throw std::runtime_error("Invalid MFT signature.");
    if (data_gw2.mft_header.mft_entry_size == 0) {
        throw std::runtime_error("MFT reports zero entries.");
    }

    const uint64_t entry_count = data_gw2.mft_header.mft_entry_size - 1;
    if (entry_count > (data_gw2.dat_header.mft_size - sizeof(MftHeader)) / MFT_ROW_SIZE)
        throw std::runtime_error("MFT entry count exceeds its region.");
    data_gw2.mft_data_list.resize(static_cast<size_t>(entry_count));

    auto& check = data_gw2.metadata_checks;
    check.mft_size_matches_count = (entry_count + 1) * MFT_ROW_SIZE == data_gw2.dat_header.mft_size;
    check.mft_reserved_count_valid = entry_count + 1 >= ARCHIVE_FIRST_FILE_INDEX;
    check.mft_reserved08_zero = data_gw2.mft_header.reserved08 == 0;
    // CRC32C over native slots [0,3) and [4,count); native slot 3 contains
    // the MFT allocation's own checksum and is deliberately excluded.
    check.mft_crc_computed = castlemist::cmp::crc32c(
        reinterpret_cast<const uint8_t*>(&data_gw2.mft_header), sizeof(MftHeader));
    for (uint64_t i = 0; i < entry_count; i++) {
        ArchiveAllocEntryWire wire{};
        read_from_file(data_gw2.dat_file, wire);
        MftData& entry = data_gw2.mft_data_list[i];
        entry.original_index = i;
        entry.offset = wire.offset;
        entry.size = wire.size;
        entry.compression_flag = wire.extra_bytes; // raw auxiliary-header byte count (legacy member name)
        entry.entry_flag = uint16_t(wire.flags) | (uint16_t(wire.stream) << 8);
        entry.counter = wire.next_stream;
        entry.crc = wire.crc;
        if (i + 1 == ARCHIVE_MFT_INDEX) {
            check.mft_crc_available = true;
            check.mft_crc_stored = wire.crc;
            check.mft_self_row_matches = wire.offset == data_gw2.dat_header.mft_offset &&
                                         wire.size == data_gw2.dat_header.mft_size;
        } else {
            check.mft_crc_computed = castlemist::cmp::crc32c(
                reinterpret_cast<const uint8_t*>(&wire), sizeof(wire), check.mft_crc_computed);
        }
    }
    check.mft_crc_matches = check.mft_crc_available && check.mft_crc_computed == check.mft_crc_stored;

    // Without an auxiliary header, ordinary CRC-framed entries are stored.
    // For nonzero extraBytes the decoded size requires a payload-header read;
    // leave it unknown here rather than turning DAT open into random I/O.
    for (auto& entry : data_gw2.mft_data_list) {
        if (entry.extra_bytes() != 0) {
            continue;
        }

        entry.uncompressed_size = static_cast<uint32_t>(
            castlemist::cmp::crc_stripped_size(entry.size));
    }
}

// Archive3 directory load tries CRC32C first, then IEEE CRC32 for legacy
// archives. This is a checksum over the entire raw directory allocation,
// including unused slots; it is not the payload's per-block CRC framing.
uint32_t directory_legacy_crc32(const uint8_t* bytes, size_t size) {
    static const auto table = [] {
        std::array<uint32_t, 256> result{};
        for (uint32_t i = 0; i < result.size(); ++i) {
            uint32_t crc = i;
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
            result[i] = crc;
        }
        return result;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i)
        crc = (crc >> 8) ^ table[(crc ^ bytes[i]) & 0xFFu];
    return crc ^ 0xFFFFFFFFu;
}

void parse_mft_file_id_data(Gw2Dat& data_gw2) {
    if (MFT_ENTRY_INDEX_NUM >= data_gw2.mft_data_list.size()) {
        throw std::runtime_error("MFT_ENTRY_INDEX_NUM is out of bounds.");
    }

    const MftData& index_entry = data_gw2.mft_data_list[MFT_ENTRY_INDEX_NUM];
    if (!in_file(index_entry.offset, index_entry.size, data_gw2.file_info.file_size))
        throw std::runtime_error("MFT file ID table lies outside DAT.");
    auto& check = data_gw2.metadata_checks;
    check.directory_size_multiple_of_8 = index_entry.size % sizeof(MftFileIdData) == 0;
    check.directory_record_count = index_entry.size / sizeof(MftFileIdData);
    check.directory_crc_stored = index_entry.crc;

    if (!data_gw2.dat_file.seekg(static_cast<std::streamoff>(index_entry.offset), std::ios::beg)) {
        throw std::runtime_error("Failed to seek to MFT file ID data offset.");
    }
    // Checksum raw bytes before discarding unused slots or sorting records.
    // Retain the existing diagnostic-only policy for malformed metadata.
    std::vector<uint8_t> raw(index_entry.size);
    if (!raw.empty() && !data_gw2.dat_file.read(reinterpret_cast<char*>(raw.data()), raw.size()))
        throw std::runtime_error("Failed to read MFT file ID directory.");
    check.directory_crc32c_computed = castlemist::cmp::crc32c(raw.data(), raw.size());
    check.directory_crc32_computed = directory_legacy_crc32(raw.data(), raw.size());
    check.directory_crc_uses_legacy = check.directory_crc32c_computed != check.directory_crc_stored &&
                                      check.directory_crc32_computed == check.directory_crc_stored;
    check.directory_crc_matches = check.directory_crc32c_computed == check.directory_crc_stored ||
                                  check.directory_crc_uses_legacy;

    data_gw2.mft_file_id_data_list.reserve(check.directory_record_count);
    for (size_t i = 0; i < check.directory_record_count; ++i) {
        MftFileIdData entry{};
        std::memcpy(&entry, raw.data() + i * sizeof(entry), sizeof(entry));
        // FILE_ID_UNUSED == 0. Client's two directory-load passes put these
        // slots on a free list and omit them from the active lookup index.
        if (entry.file_id == 0) {
            ++check.directory_unused_slots;
            if (entry.base_id != 0) ++check.directory_unused_nonzero_targets;
            continue;
        }
        // Invalid live mappings must not enter either lookup table. Preserve
        // legacy/minimal fixtures with nonzero reserved targets for now.
        if (entry.base_id == 0 || entry.base_id > data_gw2.mft_data_list.size()) {
            ++check.directory_targets_out_of_range;
            continue;
        }
        data_gw2.mft_file_id_data_list.push_back(entry);
    }

    std::sort(data_gw2.mft_file_id_data_list.begin(), data_gw2.mft_file_id_data_list.end(),
              [](const MftFileIdData& a, const MftFileIdData& b) { return a.file_id < b.file_id; });

    // Base IDs were range checked above. Count aliases first, then reuse the
    // counts as row offsets. This builds both sorted views without a second
    // sort, a hash node per asset or repeated growth of the alias vectors.
    std::vector<uint32_t> rows(data_gw2.mft_data_list.size() + 1);
    size_t distinct = 0;
    for (const auto& entry : data_gw2.mft_file_id_data_list)
        if (rows[entry.base_id]++ == 0) ++distinct;
    auto& bases = data_gw2.mft_base_id_data_list;
    bases.reserve(distinct);
    for (size_t id = 1; id < rows.size(); ++id) {
        const auto count = rows[id];
        if (!count) continue;
        rows[id] = uint32_t(bases.size());
        bases.push_back(MftBaseIdData{{}, uint32_t(id)});
        bases.back().file_id.reserve(count);
    }
    for (const auto& entry : data_gw2.mft_file_id_data_list)
        bases[rows[entry.base_id]].file_id.push_back(entry.file_id);
}

} // namespace

namespace castlemist::cmp {
namespace {
// Packed into a single atomic so readers never observe a mixed configuration.
std::atomic<uint32_t> archive_policy{0}; // Fast + Verify
}
DecodeOptions archive_decode_options() noexcept {
    const auto value = archive_policy.load(std::memory_order_relaxed);
    return {static_cast<Method0Decoder>(value & 0xFFu),
            (value & 0x100u) ? CrcPolicy::Ignore : CrcPolicy::Verify};
}
void set_archive_decode_options(DecodeOptions options) noexcept {
    archive_policy.store(static_cast<uint32_t>(options.decoder) |
                         (options.crc == CrcPolicy::Ignore ? 0x100u : 0u),
                         std::memory_order_relaxed);
}
std::vector<uint8_t> decode_archive_bytes(std::span<const uint8_t> raw, bool compressed, size_t max_output) {
    return decode_entry(raw, compressed, max_output, archive_decode_options());
}
} // namespace castlemist::cmp

void load_dat_file(Gw2Dat& destination, const std::string& file_path) {
    // A failed reload must not replace a previously valid archive or append aliases.
    Gw2Dat data_gw2;
    data_gw2.dat_file.open(file_path, std::ios::binary | std::ios::ate);
    if (!data_gw2.dat_file.is_open()) {
        throw std::runtime_error("Failed to open file: " + file_path);
    }

    data_gw2.file_info.file_path = file_path;
    const auto end = data_gw2.dat_file.tellg();
    if (end < static_cast<std::streamoff>(sizeof(DatHeader)))
        throw std::runtime_error("DAT header is truncated.");
    data_gw2.file_info.file_size = static_cast<uint64_t>(end);
    data_gw2.dat_file.seekg(0, std::ios::beg);

    parse_dat_header(data_gw2);
    parse_mft_header(data_gw2);
    parse_mft_data(data_gw2);
    parse_mft_file_id_data(data_gw2);

    // Entry bytes are read on demand through their own independent handles
    // (see read_entry_bytes) -- nothing needs this open past this point, and
    // leaving a 40+ GB archive's handle open for the app's whole lifetime for
    // no reason is just asking for trouble if it ever needs to be replaced.
    data_gw2.dat_file.close();
    destination = std::move(data_gw2);
}

std::vector<uint8_t> read_entry_bytes(const std::string& file_path, const MftData& entry) {
    if (entry.size == 0) {
        return {};
    }

    std::ifstream file(file_path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file: " + file_path);
    }

    const auto end = file.tellg();
    if (end < 0 || !in_file(entry.offset, entry.size, static_cast<uint64_t>(end)))
        throw std::runtime_error("Entry lies outside DAT: " + std::to_string(entry.offset));
    if (!file.seekg(static_cast<std::streamoff>(entry.offset)))
        throw std::runtime_error("Failed to seek to entry.");
    std::vector<uint8_t> raw_data(entry.size);
    file.read(reinterpret_cast<char*>(raw_data.data()), entry.size);

    if (file.gcount() != static_cast<std::streamsize>(entry.size)) {
        throw std::runtime_error("Failed to read full entry at offset: " + std::to_string(entry.offset));
    }

    return raw_data;
}

std::vector<uint8_t> extract_compressed_data(Gw2Dat& data_gw2, uint32_t mft_index) {
    if (mft_index >= data_gw2.mft_data_list.size()) {
        throw std::out_of_range("MFT index out of range: " + std::to_string(mft_index));
    }
    return read_entry_bytes(data_gw2.file_info.file_path, data_gw2.mft_data_list[mft_index]);
}

std::vector<uint32_t> collect_archive_stream_chain(const Gw2Dat& dat, uint32_t head_index) {
    const auto& rows = dat.mft_data_list;
    if (head_index >= rows.size() || head_index < ARCHIVE_FIRST_FILE_INDEX - 1)
        throw std::out_of_range("Invalid Archive3 file index: " + std::to_string(head_index));

    std::vector<uint32_t> chain;
    std::array<bool, 256> seen_streams{};
    uint32_t index = head_index;
    for (;;) {
        if (std::find(chain.begin(), chain.end(), index) != chain.end())
            throw std::runtime_error("Archive3 stream chain cycle at native index " + std::to_string(index + 1));
        const auto& row = rows[index];
        if (!row.used())
            throw std::runtime_error("Archive3 stream points to an unused row: " + std::to_string(index + 1));
        if (chain.empty() && row.next_stream() && !row.first_stream())
            throw std::runtime_error("Archive3 linked head is missing FIRST_STREAM: " + std::to_string(index + 1));
        if (!chain.empty() && row.first_stream())
            throw std::runtime_error("Archive3 stream chain points to another head: " + std::to_string(index + 1));
        if (!in_file(row.offset, row.size, dat.file_info.file_size))
            throw std::runtime_error("Archive3 stream lies outside DAT: " + std::to_string(index + 1));
        if (row.extra_bytes() > row.size)
            throw std::runtime_error("Archive3 extraBytes exceeds row size: " + std::to_string(index + 1));
        if (seen_streams[row.stream_id()])
            throw std::runtime_error("Duplicate Archive3 stream ID: " + std::to_string(row.stream_id()));
        seen_streams[row.stream_id()] = true;
        chain.push_back(index);

        const uint32_t next = row.next_stream();
        if (next == 0) return chain;
        // Native index 0 is the MFT header, not mft_data_list[0].
        if (next < ARCHIVE_FIRST_FILE_INDEX || next > rows.size())
            throw std::runtime_error("Archive3 nextStream out of range: " + std::to_string(next));
        index = next - 1;
    }
}

uint32_t select_archive_stream(const Gw2Dat& dat, uint32_t head_index, uint8_t stream_id) {
    // Validate the entire chain, even when the requested stream is the head.
    for (uint32_t index : collect_archive_stream_chain(dat, head_index))
        if (dat.mft_data_list[index].stream_id() == stream_id) return index;
    throw std::runtime_error("Archive3 stream ID not found: " + std::to_string(stream_id));
}

std::vector<uint8_t> read_archive_entry(const std::string& file_path, const MftData& entry,
                                        ArchiveStreamMode mode) {
    auto raw = read_entry_bytes(file_path, entry);
    switch (mode) {
    case ArchiveStreamMode::Raw: return raw;
    case ArchiveStreamMode::Native: return castlemist::cmp::decode_archive_payload_with_policy(raw, entry.extra_bytes());
    case ArchiveStreamMode::Legacy: return castlemist::cmp::decode_archive_bytes(raw, entry.compression_flag != 0);
    case ArchiveStreamMode::Stored: return castlemist::cmp::decode_archive_bytes(raw, false);
    case ArchiveStreamMode::Method0: return castlemist::cmp::decode_archive_bytes(raw, true);
    }
    throw std::invalid_argument("Unknown Archive3 stream read mode");
}

ArchiveStreamData read_archive_stream(const Gw2Dat& dat, uint32_t head_index, uint8_t stream_id,
                                      ArchiveStreamMode mode) {
    const uint32_t index = select_archive_stream(dat, head_index, stream_id);
    return {index, read_archive_entry(dat.file_info.file_path, dat.mft_data_list[index], mode)};
}

ArchiveStreamScan scan_archive_streams(const Gw2Dat& dat, size_t example_limit) {
    ArchiveStreamScan result;
    const auto& rows = dat.mft_data_list;
    // One byte per MFT row, independent of asset size. A valid chain cannot
    // exceed 256 entries (the stream ID is one byte and must be unique).
    std::vector<uint8_t> claimed(rows.size(), 0);
    for (size_t i = ARCHIVE_FIRST_FILE_INDEX - 1; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (!row.used()) continue;
        ++result.used_rows;
        if (row.stream_id()) ++result.used_rows_with_nonzero_stream;
        if (!row.next_stream()) continue;
        ++result.used_rows_with_links;
        if (!row.first_stream()) continue;
        ++result.linked_heads;
        const uint32_t index = static_cast<uint32_t>(i);
        try {
            auto chain = collect_archive_stream_chain(dat, index);
            ++result.valid_chains;
            result.longest_chain = std::max(result.longest_chain, chain.size());
            for (uint32_t link : chain) {
                if (claimed[link] == 1) ++result.shared_rows;
                if (claimed[link] < 2) ++claimed[link];
            }
            if (result.examples.size() < example_limit)
                result.examples.push_back({index, std::move(chain), {}});
        } catch (const std::runtime_error& ex) {
            ++result.invalid_chains;
            if (result.errors.size() < example_limit)
                result.errors.push_back({index, {}, ex.what()});
        }
    }
    for (size_t i = ARCHIVE_FIRST_FILE_INDEX - 1; i < rows.size(); ++i)
        if (rows[i].used() && rows[i].next_stream() && !claimed[i])
            ++result.unclaimed_linked_rows;
    return result;
}

std::vector<uint32_t> search_by_base_id(Gw2Dat& data_gw2, uint32_t base_id) {
    std::vector<uint32_t> results;

    uint32_t divisor = 1;
    for (uint32_t temp = base_id; temp > 0; temp /= 10) {
        divisor *= 10;
    }

    for (const auto& entry : data_gw2.mft_base_id_data_list) {
        uint32_t num = entry.base_id;
        while (num >= base_id) {
            if (num % divisor == base_id) {
                results.push_back(entry.base_id);
                break;
            }
            num /= 10;
        }
    }

    std::sort(results.begin(), results.end());
    return results;
}

uint32_t get_by_base_id(Gw2Dat& data_gw2, uint32_t file_id) {
    // parse_mft_file_id_data sorts both indexes. A single preview can
    // resolve dozens of material files, paired levels and atlas sheets.
    const auto& files = data_gw2.mft_file_id_data_list;
    auto it = std::lower_bound(files.begin(), files.end(), file_id,
                               [](const auto& e, uint32_t id) { return e.file_id < id; });
    return it != files.end() && it->file_id == file_id ? it->base_id : 0;
}

std::vector<uint32_t> get_by_file_id(Gw2Dat& data_gw2, uint32_t base_id) {
    const auto& bases = data_gw2.mft_base_id_data_list;
    auto it = std::lower_bound(bases.begin(), bases.end(), base_id,
                               [](const auto& e, uint32_t id) { return e.base_id < id; });
    if (it == bases.end() || it->base_id != base_id) return {};
    return it->file_id; // grouped in ascending file ID order
}

std::vector<uint32_t> search_by_file_id(Gw2Dat& data_gw2, uint32_t file_id) {
    std::vector<uint32_t> results;

    uint32_t divisor = 1;
    for (uint32_t temp = file_id; temp > 0; temp /= 10) {
        divisor *= 10;
    }

    for (const auto& entry : data_gw2.mft_file_id_data_list) {
        uint32_t num = entry.file_id;
        while (num >= file_id) {
            if (num % divisor == file_id) {
                results.push_back(entry.file_id);
                break;
            }
            num /= 10;
        }
    }

    std::sort(results.begin(), results.end());
    return results;
}

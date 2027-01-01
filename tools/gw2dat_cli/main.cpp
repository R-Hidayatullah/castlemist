// gw2dat_cli -- headless command-line front-end over the reverse-engineered
// GW2 archive/decompress/parse code. Emits JSON on stdout so a thin MCP layer
// (see ../server/server.py) can shell out to it. All the heavy lifting stays
// in C++: gw2dat.cpp (MFT), cmp_decompress_method0.hpp (ANet Method0),
// gw2_atex.hpp (ATEX->RGBA), BinaryParser.cpp (packfile template engine).
//
// Commands (every one prints a single JSON object to stdout):
//   info     --dat <path>
//   list     --dat <path> [--limit N] [--offset K]
//   lookup   --dat <path> (--file-id N | --base-id N | --search-file-id N | --search-base-id N)
//   streams  --dat <path> (--index N | --base-id N | --file-id N)
//   scanstreams --dat <path> [--limit N]
//   extract  --dat <path> (--index N | --base-id N | --file-id N) --out <file>
//            [--stream N] [--codec native|legacy|raw|stored|method0]
//   texture  --dat <path> (--index N | --file-id N) --out <png> [--mip L]
//   topo     (--dat <path> --base-id N | --data <mapc>) --out <new folder>
//            [--resolution native|N] [--types all|height,topo,contours,hillshade,slope,raw]
//            [--layers N] [--gap H] [--min H] [--max H] [--interval H] [--models [--template <json>]]
//   parse    (--dat <path> (--index N | --file-id N) | --data <bin>) --template <json>
//                                            [--max-depth D] [--max-nodes N] [--out <json>]
//   sniff    (--dat <path> (--index N | --file-id N) | --data <bin>)
//   gen-template --exe <Gw2-64.exe> --out <gw2_packfile.json>
// Archive decoding and decompress: [--decoder fast|stream|reference|compare]
//                                   [--crc verify|skip] (default verify)
//
// On success exit code is 0 and the JSON has "ok": true; on failure exit code
// is 1 and the JSON is {"ok": false, "error": "..."}.

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "castlemist/native/gw2dat.h"
#include "castlemist/core/asset_type.h"
#include "castlemist/extract/texture_source.h"
#include "castlemist/extract/topography.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/cmp_compress_method0.hpp"
#include "castlemist/native/gw2_atex.hpp"
#include "castlemist/native/gw2_atex_encode.hpp"
#include "castlemist/native/BinaryParser.h"
#include "castlemist/native/gw2model.hpp"
#include "castlemist/native/granny_anim.hpp"
#include "castlemist/format/template_generator.h"
#include "castlemist/format/struct_template.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

using json = nlohmann::json;

// ---------------------------------------------------------------------------
//  small utilities
// ---------------------------------------------------------------------------
namespace {

[[noreturn]] void fail(const std::string& msg) {
    json j;
    j["ok"] = false;
    j["error"] = msg;
    std::fputs(j.dump().c_str(), stdout);
    std::fputc('\n', stdout);
    std::exit(1);
}

void emit(const json& j) {
    std::fputs(j.dump().c_str(), stdout);
    std::fputc('\n', stdout);
}

using Args = std::map<std::string, std::string>;

Args parse_args(int argc, char** argv, int start) {
    Args a;
    for (int i = start; i < argc; ++i) {
        std::string tok = argv[i];
        if (tok.rfind("--", 0) == 0) {
            std::string key = tok.substr(2);
            if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                a[key] = argv[++i];
            } else {
                a[key] = "true"; // bare flag
            }
        }
    }
    return a;
}

std::string need(const Args& a, const std::string& key) {
    auto it = a.find(key);
    if (it == a.end()) fail("missing required argument --" + key);
    return it->second;
}

bool has(const Args& a, const std::string& key) { return a.find(key) != a.end(); }

void configure_decoder(const Args& a) {
    using namespace castlemist::cmp;
    DecodeOptions options;
    if (has(a, "decoder")) {
        const auto& value = a.at("decoder");
        if (value == "fast") options.decoder = Method0Decoder::Fast;
        else if (value == "stream") options.decoder = Method0Decoder::Streaming;
        else if (value == "reference") options.decoder = Method0Decoder::Reference;
        else if (value == "compare") options.decoder = Method0Decoder::Compare;
        else fail("--decoder must be fast, stream, reference, or compare");
    }
    if (has(a, "crc")) {
        const auto& value = a.at("crc");
        if (value == "verify") options.crc = CrcPolicy::Verify;
        else if (value == "skip") options.crc = CrcPolicy::Ignore;
        else fail("--crc must be verify or skip");
    }
    set_archive_decode_options(options);
}

uint64_t to_u64(const std::string& s) { return std::stoull(s); }

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) fail("cannot open file: " + path);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// ---------------------------------------------------------------------------
//  DAT helpers
// ---------------------------------------------------------------------------

// Resolve --index / --base-id / --file-id (in `a`) to a concrete MFT index.
// The file-id table stores one-based base IDs; physical MFT indexes are
// zero-based. --file-id resolves through the table before subtracting one.
uint32_t resolve_index(Gw2Dat& dat, const Args& a) {
    if (has(a, "index")) {
        uint64_t idx = to_u64(a.at("index"));
        if (idx >= dat.mft_data_list.size()) fail("index out of range");
        return static_cast<uint32_t>(idx);
    }
    if (has(a, "base-id")) {
        uint64_t base_id = to_u64(a.at("base-id"));
        if (base_id == 0 || base_id - 1 >= dat.mft_data_list.size()) fail("base-id out of range");
        return static_cast<uint32_t>(base_id - 1);   // ✅ base_id 1-based -> index
    }
    if (has(a, "file-id")) {
        uint32_t file_id = static_cast<uint32_t>(to_u64(a.at("file-id")));
        uint32_t base_id = get_by_base_id(dat, file_id);
        if (base_id == 0) fail("file-id not found: " + std::to_string(file_id));
        if (base_id - 1 >= dat.mft_data_list.size()) fail("resolved MFT index out of range");
        return base_id - 1;   // ✅ tambahkan -1
    }
    fail("need --index or --base-id or --file-id");
}

// Replicates entry_extractor.cpp's decompress_raw_entry() minus the GUI image
// path: inspect the MFT-declared auxiliary records before codec dispatch.
std::vector<uint8_t> decompress_entry(const std::vector<uint8_t>& raw, uint16_t extra_bytes) {
    return castlemist::cmp::decode_archive_payload_with_policy(raw, extra_bytes);
}

ArchiveStreamMode stream_mode(const Args& a) {
    if (!has(a, "codec") || a.at("codec") == "native") return ArchiveStreamMode::Native;
    if (a.at("codec") == "legacy") return ArchiveStreamMode::Legacy;
    if (a.at("codec") == "raw") return ArchiveStreamMode::Raw;
    if (a.at("codec") == "stored") return ArchiveStreamMode::Stored;
    if (a.at("codec") == "method0") return ArchiveStreamMode::Method0;
    fail("--codec must be native, legacy, raw, stored, or method0");
}

uint8_t parse_stream_id(const std::string& text) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
        fail("--stream must be an integer from 0 to 255");
    const auto id = to_u64(text);
    if (id > 255) fail("--stream must be an integer from 0 to 255");
    return static_cast<uint8_t>(id);
}

json stream_row(const Gw2Dat& dat, uint32_t index) {
    const auto& e = dat.mft_data_list.at(index);
    return {{"index", index}, {"nativeMftIndex", index + 1}, {"baseId", index + 1},
            {"offset", e.offset}, {"size", e.size}, {"extraBytes", e.extra_bytes()},
            {"flags", e.flags()}, {"streamId", e.stream_id()}, {"nextStream", e.next_stream()},
            {"used", e.used()}, {"firstStream", e.first_stream()}, {"crc", e.crc}};
}


// The ATEX-family texture magics gw2atex understands, plus the "C" siblings
// (CTEX/CTTX/CTEC/CTEP/CTEU/CTET) which share the exact same on-disk layout --
// same fourcc + width/height + mip records -- and differ only in this tag.
bool is_texture_magic(const std::vector<uint8_t>& d) {
    return gw2atex::is_magic(d.data(), d.size());
}

std::string sniff_type(const std::vector<uint8_t>& d) {
    return std::string(castlemist::core::asset_type(d));
}

// Printable 4-byte tag at `pos` (non-printable -> '.'), or "" if out of range.
std::string tag_at(const std::vector<uint8_t>& d, size_t pos) {
    if (d.size() < pos + 4) return "";
    std::string s;
    for (size_t i = pos; i < pos + 4; ++i) {
        uint8_t c = d[i];
        s += (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '.';
    }
    return s;
}

// Compact description of decompressed bytes: 4-byte magic, detected type, and
// (for a PF container) the fourcc at offset 8 that names the real payload
// (MODL/AMAT/ASND/ABNK/...).
json describe(const std::vector<uint8_t>& d) {
    json j;
    j["magic"] = tag_at(d, 0);
    j["type"] = sniff_type(d);
    j["size"] = d.size();
    if (j["type"] == "packfile") j["containerType"] = tag_at(d, 8);
    if (is_texture_magic(d)) j["fourcc"] = tag_at(d, 4); // DXT1/DXT5/3DCX/... without decoding
    return j;
}

// ParsedNode tree -> JSON (depth-capped so huge packfiles stay printable).
json node_to_json(const ParsedNodePtr& n, int depth, int max_depth) {
    json j;
    j["name"] = n->name;
    j["type"] = n->typeName;
    j["offset"] = n->offset;
    j["size"] = n->size;
    if (!n->valueString.empty()) j["value"] = n->valueString;
    if (!n->children.empty()) {
        if (depth >= max_depth) {
            j["childrenTruncated"] = n->children.size();
        } else {
            json arr = json::array();
            for (const auto& c : n->children) arr.push_back(node_to_json(c, depth + 1, max_depth));
            j["children"] = std::move(arr);
        }
    }
    return j;
}

// ---------------------------------------------------------------------------
//  commands
// ---------------------------------------------------------------------------

void cmd_info(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    json j;
    j["ok"] = true;
    j["filePath"] = dat.file_info.file_path;
    j["fileSize"] = dat.file_info.file_size;
    j["version"] = dat.dat_header.version;
    j["chunkSize"] = dat.dat_header.chunk_size; // legacy field
    j["allocationBlockSize"] = dat.dat_header.block_size();
    j["payloadCrcBlockSize"] = castlemist::cmp::DAT_BLOCK_SIZE;
    j["headerSize"] = dat.dat_header.header_size;
    j["headerStatusFlags"] = dat.dat_header.flag;
    j["mftSequence"] = dat.mft_header.sequence;
    j["nativeMftEntryCount"] = dat.mft_header.mft_entry_size;
    const auto& c = dat.metadata_checks;
    j["metadataChecks"] = {
        {"headerCrcStored", dat.dat_header.crc},
        {"headerCrcComputed", c.header_crc_computed},
        {"headerCrcMatches", c.header_crc_matches},
        {"allocationBlockSizeValid", c.header_block_size_valid},
        {"modificationInProgress", c.modification_in_progress},
        {"mftCrcAvailable", c.mft_crc_available},
        {"mftCrcStored", c.mft_crc_stored},
        {"mftCrcComputed", c.mft_crc_computed},
        {"mftCrcMatches", c.mft_crc_matches},
        {"mftSizeMatchesCount", c.mft_size_matches_count},
        {"mftReservedCountValid", c.mft_reserved_count_valid},
        {"mftReserved08Zero", c.mft_reserved08_zero},
        {"mftSelfRowMatches", c.mft_self_row_matches},
        {"directorySizeMultipleOf8", c.directory_size_multiple_of_8},
        {"directoryCrcStored", c.directory_crc_stored},
        {"directoryCrc32cComputed", c.directory_crc32c_computed},
        {"directoryCrc32Computed", c.directory_crc32_computed},
        {"directoryCrcMatches", c.directory_crc_matches},
        {"directoryCrcAlgorithm", c.directory_crc_matches ?
            (c.directory_crc_uses_legacy ? "crc32" : "crc32c") : "none"},
        {"directoryRecordCount", c.directory_record_count},
        {"directoryUnusedSlots", c.directory_unused_slots},
        {"directoryUnusedNonzeroTargets", c.directory_unused_nonzero_targets},
        {"directoryTargetsOutOfRange", c.directory_targets_out_of_range}};
    j["mftOffset"] = dat.dat_header.mft_offset;
    j["mftSize"] = dat.dat_header.mft_size;
    j["mftEntryCount"] = dat.mft_data_list.size();
    j["fileIdCount"] = dat.mft_file_id_data_list.size();
    j["baseIdCount"] = dat.mft_base_id_data_list.size();
    emit(j);
}

void cmd_list(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    size_t offset = has(a, "offset") ? to_u64(a.at("offset")) : 0;
    size_t limit = has(a, "limit") ? to_u64(a.at("limit")) : 100;
    size_t total = dat.mft_data_list.size();
    size_t end = std::min(total, offset + limit);
    json entries = json::array();
    for (size_t i = offset; i < end; ++i) {
        const MftData& e = dat.mft_data_list[i];
        entries.push_back({{"index", i},
                           {"offset", e.offset},
                           {"size", e.size},
                           {"compressionFlag", e.compression_flag},
                           {"entryFlag", e.entry_flag},
                           {"nativeMftIndex", i + 1},
                           {"extraBytes", e.extra_bytes()},
                           {"flags", e.flags()},
                           {"streamId", e.stream_id()},
                           {"nextStream", e.next_stream()},
                           {"uncompressedSize", e.uncompressed_size},
                           {"crc", e.crc}});
    }
    json j;
    j["ok"] = true;
    j["total"] = total;
    j["offset"] = offset;
    j["count"] = entries.size();
    j["entries"] = std::move(entries);
    emit(j);
}

void cmd_lookup(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    json j;
    j["ok"] = true;
    if (has(a, "file-id")) {
        uint32_t file_id = static_cast<uint32_t>(to_u64(a.at("file-id")));
        uint32_t base_id = get_by_base_id(dat, file_id);
        j["fileId"] = file_id;
        j["baseId"] = base_id;
        const bool found = base_id != 0 && base_id <= dat.mft_data_list.size();
        j["mftIndex"] = found ? json(base_id - 1) : json(nullptr);
        j["found"] = found;
    } else if (has(a, "base-id")) {
        uint32_t base_id = static_cast<uint32_t>(to_u64(a.at("base-id")));
        j["baseId"] = base_id;
        j["fileIds"] = get_by_file_id(dat, base_id);
    } else if (has(a, "search-file-id")) {
        j["query"] = a.at("search-file-id");
        j["fileIds"] = search_by_file_id(dat, static_cast<uint32_t>(to_u64(a.at("search-file-id"))));
    } else if (has(a, "search-base-id")) {
        j["query"] = a.at("search-base-id");
        j["baseIds"] = search_by_base_id(dat, static_cast<uint32_t>(to_u64(a.at("search-base-id"))));
    } else {
        fail("lookup needs one of --file-id / --base-id / --search-file-id / --search-base-id");
    }
    emit(j);
}

// Extract + decompress by explicit MFT index; returns describe() or an error
// object (never throws) -- used by `resolve` to probe both interpretations.
json probe_index(Gw2Dat& dat, uint64_t idx) {
    json j;
    if (idx >= dat.mft_data_list.size()) {
        j["valid"] = false;
        j["error"] = "index out of range";
        return j;
    }
    try {
        const MftData& e = dat.mft_data_list[idx];
        std::vector<uint8_t> raw = read_entry_bytes(dat.file_info.file_path, e);
        std::vector<uint8_t> data = decompress_entry(raw, e.extra_bytes());
        j = describe(data);
        j["valid"] = true;
        j["mftIndex"] = idx;
        j["compressionFlag"] = e.compression_flag;
    } catch (const std::exception& ex) {
        j["valid"] = false;
        j["mftIndex"] = idx;
        j["error"] = ex.what();
    }
    return j;
}

// resolve: show how one number decodes under *both* id namespaces, so a
// curated id of unknown kind (fileId vs baseId/index) can be disambiguated.
void cmd_resolve(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    uint64_t id = to_u64(need(a, "id"));
    json j;
    j["ok"] = true;
    j["id"] = id;

    // (1) as a one-based baseId, not a physical array index.
    j["asBaseId"] = probe_index(dat, id ? id - 1 : UINT64_MAX);

    // (2) as a game fileId -> look up its baseId, then probe that
    json as_file;
    uint32_t base = id <= UINT32_MAX ? get_by_base_id(dat, static_cast<uint32_t>(id)) : 0;
    if (base == 0 || base > dat.mft_data_list.size()) {
        as_file["found"] = false;
    } else {
        as_file = probe_index(dat, base - 1);
        as_file["found"] = true;
        as_file["fileId"] = id;
        as_file["baseId"] = base;
    }
    j["asFileId"] = as_file;
    emit(j);
}

void cmd_streams(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    const auto head = resolve_index(dat, a);
    const auto chain = collect_archive_stream_chain(dat, head);
    json streams = json::array();
    uint64_t stored = 0;
    for (auto index : chain) {
        streams.push_back(stream_row(dat, index));
        stored += dat.mft_data_list[index].size;
    }
    emit({{"ok", true}, {"headIndex", head}, {"headBaseId", head + 1},
          {"fileIds", get_by_file_id(dat, head + 1)}, {"streamCount", chain.size()},
          {"totalStoredBytes", stored}, {"streams", std::move(streams)}});
}

void cmd_scanstreams(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    const size_t limit = has(a, "limit") ? static_cast<size_t>(std::min<uint64_t>(to_u64(a.at("limit")), 10000)) : 20;
    const auto scan = scan_archive_streams(dat, limit);
    json examples = json::array(), errors = json::array();
    for (const auto& example : scan.examples) {
        json streams = json::array();
        for (auto index : example.indices) streams.push_back(stream_row(dat, index));
        examples.push_back({{"headIndex", example.head_index}, {"headBaseId", example.head_index + 1},
                            {"fileIds", get_by_file_id(dat, example.head_index + 1)},
                            {"streams", std::move(streams)}});
    }
    for (const auto& error : scan.errors)
        errors.push_back({{"head", stream_row(dat, error.head_index)}, {"error", error.error}});
    emit({{"ok", true}, {"mftEntryCount", dat.mft_data_list.size()}, {"usedRows", scan.used_rows},
          {"usedRowsWithLinks", scan.used_rows_with_links},
          {"usedRowsWithNonzeroStream", scan.used_rows_with_nonzero_stream},
          {"linkedHeads", scan.linked_heads}, {"validChains", scan.valid_chains},
          {"invalidChains", scan.invalid_chains}, {"longestChain", scan.longest_chain},
          {"unclaimedLinkedRows", scan.unclaimed_linked_rows}, {"sharedRows", scan.shared_rows},
          {"examples", std::move(examples)}, {"errors", std::move(errors)}});
}

// Extract + decompress one entry, returning the decompressed file bytes.
std::vector<uint8_t> extract_bytes(Gw2Dat& dat, const Args& a, uint32_t& idx_out) {
    const uint32_t idx = resolve_index(dat, a);
    const auto mode = stream_mode(a);
    if (has(a, "stream")) {
        auto selected = read_archive_stream(dat, idx, parse_stream_id(a.at("stream")), mode);
        idx_out = selected.mft_index;
        return std::move(selected.bytes);
    }
    idx_out = idx;
    return read_archive_entry(dat.file_info.file_path, dat.mft_data_list[idx], mode);
}

void cmd_extract(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    std::string out = need(a, "out");
    uint32_t idx = 0;
    std::vector<uint8_t> data = extract_bytes(dat, a, idx);
    std::ofstream of(out, std::ios::binary);
    if (!of) fail("cannot write output file: " + out);
    of.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    of.close();
    if (!of) fail("failed to write output file: " + out);
    json j;
    j["ok"] = true;
    j["index"] = idx;
    j["nativeMftIndex"] = idx + 1;
    j["streamId"] = dat.mft_data_list[idx].stream_id();
    j["codec"] = has(a, "codec") ? a.at("codec") : "native";
    j["out"] = out;
    j["bytesWritten"] = data.size();
    j["type"] = stream_mode(a) == ArchiveStreamMode::Raw ? "raw" : sniff_type(data);
    emit(j);
}

void cmd_sniff(const Args& a) {
    const bool loose = has(a, "data");
    std::vector<uint8_t> data;
    uint32_t idx = 0;
    if (loose) {
        data = read_file(a.at("data"));
    } else {
        Gw2Dat dat;
        load_dat_file(dat, need(a, "dat"));
        data = extract_bytes(dat, a, idx);
    }
    json j = describe(data);
    j["ok"] = true;
    if (!loose) j["index"] = idx;
    j["extension"] = castlemist::core::asset_extension(data);
    j["decompressedSize"] = data.size();
    emit(j);
}

void cmd_texture(const Args& a) {
    std::string out = need(a, "out");
    int mip = has(a, "mip") ? static_cast<int>(to_u64(a.at("mip"))) : 0;
    int idx = -1;

    // Source: raw decompressed file (--data) or a DAT entry.
    Gw2Dat dat;
    bool haveDat = false;
    std::vector<uint8_t> data;
    if (has(a, "data")) {
        data = read_file(a.at("data"));
    } else {
        load_dat_file(dat, need(a, "dat"));
        haveDat = true;
        uint32_t i = 0;
        data = extract_bytes(dat, a, i);
        idx = static_cast<int>(i);
    }

    try {
        castlemist::atex::Texture tex = castlemist::atex::parse(data.data(), data.size());
        castlemist::atex::Image img = castlemist::atex::decode(tex, mip);
        if (img.width <= 0 || img.height <= 0 || img.rgba.empty()) fail("texture decoded to an empty image");
        if (!stbi_write_png(out.c_str(), img.width, img.height, 4, img.rgba.data(), img.width * 4))
            fail("failed to write PNG: " + out);
        json j;
        j["ok"] = true;
        if (idx >= 0) j["index"] = idx;
        j["out"] = out;
        j["width"] = img.width;
        j["height"] = img.height;
        j["format"] = tex.fmt_name;
        j["magic"] = std::string(tex.magic, 4);
        // Retain the legacy field for API consumers, although no bytes are rewritten.
        if (tex.magic[0] == 'C') j["aliasedFrom"] = std::string(tex.magic, 4);
        j["containerFlags"] = tex.container_flags;
        j["complete"] = tex.complete;
        j["mip"] = mip;
        j["mipCount"] = tex.mips.size();

        // Report the paired mip tail even when the MFT rows are far apart.
        if (haveDat && idx >= 0 && tex.mips.size() == 1) {
            for (auto file : get_by_file_id(dat, uint32_t(idx) + 1)) {
                auto reduced = castlemist::extract::load_texture_source(dat, file, false);
                if (reduced.baseId == uint32_t(idx) + 1) continue;
                j["reducedSibling"] = {{"index", reduced.baseId - 1}, {"width", reduced.texture.width},
                                       {"height", reduced.texture.height}};
                j["isFullResolution"] = true;
                break;
            }
        }
        emit(j);
    } catch (const std::exception& ex) {
        fail(std::string("texture decode failed: ") + ex.what());
    }
}

void cmd_parse(const Args& a) {
    // Load template registry.
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl;
    try {
        tin >> tpl;
    } catch (const std::exception& ex) {
        fail(std::string("template JSON parse error: ") + ex.what());
    }

    // Source bytes: either a raw file, or extracted+decompressed from the DAT.
    std::vector<uint8_t> data;
    uint32_t idx = 0;
    bool from_dat = has(a, "dat");
    if (has(a, "data")) {
        data = read_file(a.at("data"));
    } else if (from_dat) {
        Gw2Dat dat;
        load_dat_file(dat, a.at("dat"));
        data = extract_bytes(dat, a, idx);
    } else {
        fail("parse needs --data <bin> or --dat <path> with --index/--file-id");
    }

    int max_depth = has(a, "max-depth") ? static_cast<int>(to_u64(a.at("max-depth"))) : 6;

    BinaryParser parser;
    ParsedNodePtr root;
    std::string err;
    if (!parser.parse(data, tpl, root, err)) fail("parse failed: " + err);

    json tree = node_to_json(root, 0, max_depth);
    json j;
    j["ok"] = true;
    if (from_dat) j["index"] = idx;
    j["sourceSize"] = data.size();
    j["type"] = sniff_type(data);
    j["maxDepth"] = max_depth;
    j["tree"] = std::move(tree);

    if (has(a, "out")) {
        std::ofstream of(a.at("out"), std::ios::binary);
        if (!of) fail("cannot write --out: " + a.at("out"));
        of << j.dump();
        json meta;
        meta["ok"] = true;
        if (from_dat) meta["index"] = idx;
        meta["out"] = a.at("out");
        meta["sourceSize"] = data.size();
        meta["type"] = sniff_type(data);
        emit(meta); // keep stdout small when writing to a file
    } else {
        emit(j);
    }
}

// Build the packfile struct template straight from the client executable's own
// reflection tables (castlemist::format::generate_struct_template_file); no IDA or
// Ghidra needed. The file is replaced only once the new one is complete.
void cmd_gen_template(const Args& a) {
    std::string exe = need(a, "exe");
    std::string out = need(a, "out");
    if (exe == "true") fail("--exe needs a path to Gw2-64.exe");
    if (out == "true") fail("--out needs a path to the template JSON");
    auto r = castlemist::format::generate_struct_template_file(exe, out);
    if (!r.ok) fail(r.error);
    json j;
    j["ok"] = true;
    j["out"] = out;
    j["chunkCount"] = r.chunk_count;
    j["typeCount"] = r.type_count;
    j["peTimestamp"] = r.pe_timestamp;
    j["exeSize"] = r.exe_size;
    j["warnings"] = r.warnings;
    emit(j);
}

// Scan a range of MFT entries (MFT loaded once), decompress each, and report
// packfiles whose container fourcc matches --container (e.g. GRMT). Also counts
// how many contain "DXBC" bytes. For confirming shader storage in the dat.
// Walk an AMAT packfile's BGFX chunk: report the shader list + the matched
// technique[0] VS/PS indices + sampler bindings, and dump the selected pair's
// DXBC to --out-dir (or every shader with --dump-all).
void cmd_amat(const Args& a) {
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl; try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON: ") + ex.what()); }

    std::vector<uint8_t> data;
    if (has(a, "data")) data = read_file(a.at("data"));
    else { Gw2Dat dat; load_dat_file(dat, need(a, "dat")); uint32_t i = 0; data = extract_bytes(dat, a, i); }

    castlemist::model::AmatSet set = castlemist::model::Extractor(data, tpl).extractAmat();
    if (!set.error.empty()) fail(set.error);

    auto sampJson = [](const castlemist::model::AmatShader& s) {
        json arr = json::array();
        for (const auto& b : s.samplers)
            arr.push_back({{"token", b.token}, {"textureIndex", b.textureIndex}, {"textureSlot", b.textureSlot}});
        return arr;
    };
    auto dump = [&](int idx, const std::string& key) {
        if (idx < 0 || idx >= (int)set.shaders.size()) return;
        const auto& s = set.shaders[idx];
        if (has(a, "out-dir") && !s.dxbc.empty()) {
            std::string fn = a.at("out-dir") + "/" + key + "_" + std::to_string(idx) + ".bgfxsh";
            std::ofstream of(fn, std::ios::binary);
            of.write(reinterpret_cast<const char*>(s.dxbc.data()), (std::streamsize)s.dxbc.size());
        }
    };
    dump(set.vsIndex, "vs");
    dump(set.psIndex, "ps");

    int vsN = 0, psN = 0;
    for (const auto& s : set.shaders) (s.isPixel ? psN : vsN)++;
    json j;
    j["ok"] = true;
    j["shaderCount"] = set.shaders.size();
    j["vertexShaders"] = vsN;
    j["pixelShaders"] = psN;
    j["selected"] = {{"vsIndex", set.vsIndex}, {"psIndex", set.psIndex}, {"renderState", set.renderState}};
    if (set.vsIndex >= 0 && set.vsIndex < (int)set.shaders.size())
        j["selected"]["vsBlobSize"] = set.shaders[set.vsIndex].dxbc.size();
    if (set.psIndex >= 0 && set.psIndex < (int)set.shaders.size()) {
        j["selected"]["psBlobSize"] = set.shaders[set.psIndex].dxbc.size();
        j["selected"]["psSamplers"] = sampJson(set.shaders[set.psIndex]);
    }
    // best transparent-pass effect (shaderPassFlags & AMAT_PASSFLAG_TRANSPARENT), if any -- this
    // is what a material with MODL sortLayer>0 should actually draw with, not the opaque one above.
    j["hasTransparentEffect"] = set.hasTrans;
    if (set.hasTrans) {
        j["transparent"] = {{"vsIndex", set.transVsIndex}, {"psIndex", set.transPsIndex}, {"renderState", set.transRenderState}};
        if (set.transPsIndex >= 0 && set.transPsIndex < (int)set.shaders.size())
            j["transparent"]["psSamplers"] = sampJson(set.shaders[set.transPsIndex]);
    }
    if (has(a, "out-dir")) j["outDir"] = a.at("out-dir");
    emit(j);
}

void cmd_scanpf(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    std::string want = has(a, "container") ? a.at("container") : "";
    size_t offset = has(a, "offset") ? to_u64(a.at("offset")) : 0;
    size_t count = has(a, "count") ? to_u64(a.at("count")) : 20000;
    size_t step = has(a, "step") ? to_u64(a.at("step")) : 1;
    size_t maxHits = has(a, "limit") ? to_u64(a.at("limit")) : 10;
    size_t minSize = has(a, "min-size") ? to_u64(a.at("min-size")) : 0;
    size_t total = dat.mft_data_list.size();
    size_t end = std::min(total, offset + count);

    json hits = json::array();
    size_t scanned = 0, pfCount = 0, matchCount = 0;
    for (size_t i = offset; i < end && hits.size() < maxHits; i += step) {
        const MftData& e = dat.mft_data_list[i];
        if (e.size == 0 || e.size < minSize) continue; // size pre-filter skips decompressing small entries
        std::vector<uint8_t> data;
        try { data = decompress_entry(read_entry_bytes(dat.file_info.file_path, e), e.extra_bytes()); }
        catch (...) { continue; }
        ++scanned;
        if (data.size() < 16 || data[0] != 'P' || data[1] != 'F') continue;
        ++pfCount;
        std::string ct = tag_at(data, 8);
        if (!want.empty() && ct != want) continue;
        ++matchCount;
        // does it contain DXBC bytecode?
        bool hasDxbc = false;
        for (size_t k = 0; k + 4 <= data.size(); ++k)
            if (data[k]=='D'&&data[k+1]=='X'&&data[k+2]=='B'&&data[k+3]=='C'){ hasDxbc=true; break; }
        hits.push_back({{"index", i}, {"container", ct}, {"size", data.size()}, {"hasDXBC", hasDxbc}});
    }
    json j;
    j["ok"] = true;
    j["scanned"] = scanned; j["packfiles"] = pfCount; j["matched"] = matchCount;
    j["hits"] = std::move(hits);
    emit(j);
}

// Scan a list of MFT indices (--ids <file>, one per line) for MODL packfiles
// whose ModelFileData.clothData array is non-empty (i.e. the model carries
// authored, simulated cloth). Loads the DAT + template ONCE. Reports the first
// --limit hits with their clothData element count. Used to find a real cloth
// model to validate the file-driven cloth path.
void cmd_scancloth(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl; try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON: ") + ex.what()); }

    std::vector<size_t> ids;
    { std::ifstream in(need(a, "ids")); size_t v; while (in >> v) ids.push_back(v); }
    size_t maxHits = has(a, "limit") ? to_u64(a.at("limit")) : 20;

    // Recursively find a node named `nm` and return its ptr (DFS).
    std::function<const ParsedNode*(const ParsedNode*, const std::string&)> findNode =
        [&](const ParsedNode* n, const std::string& nm) -> const ParsedNode* {
            if (!n) return nullptr;
            if (n->name == nm) return n;
            for (const auto& c : n->children) if (auto r = findNode(c.get(), nm)) return r;
            return nullptr;
        };
    auto countFromValue = [](const std::string& v) -> long {
        auto p = v.find("count="); if (p == std::string::npos) return -1;
        return std::strtol(v.c_str() + p + 6, nullptr, 10);
    };

    json hits = json::array();
    size_t scanned = 0, modl = 0;
    for (size_t idx : ids) {
        if (hits.size() >= maxHits) break;
        if (idx >= dat.mft_data_list.size()) continue;
        const MftData& e = dat.mft_data_list[idx];
        if (e.size == 0) continue;
        std::vector<uint8_t> data;
        try { data = decompress_entry(read_entry_bytes(dat.file_info.file_path, e), e.extra_bytes()); }
        catch (...) { continue; }
        ++scanned;
        if (data.size() < 16 || data[0] != 'P' || data[1] != 'F' || tag_at(data, 8) != "MODL") continue;
        ++modl;
        ParsedNodePtr root; std::string err;
        try { BinaryParser().parse(data, tpl, root, err); } catch (...) { continue; }
        if (!root) continue;
        const ParsedNode* cd = findNode(root.get(), "clothData");
        if (!cd) continue;
        long cnt = countFromValue(cd->valueString);
        if (cnt > 0)
            hits.push_back({{"index", idx}, {"decompSize", data.size()}, {"clothCount", cnt}});
    }
    json j;
    j["ok"] = true; j["scanned"] = scanned; j["modl"] = modl; j["hits"] = std::move(hits);
    emit(j);
}

// Scan MODL entries for the geometry<->animation wiring, loading the DAT +
// template ONCE. Counts three shapes and lists the models that import:
//   * animationOnly -- ANIM chunk, no meshes: one Granny clip inline, the files
//     a model's banks point AT.
//   * withImports   -- ModelFileAnimationBank.imports is non-empty, i.e. the
//     model names its external animation banks in the file itself.
//   * withClips     -- has at least one decodable clip of its own.
// --ids <file> takes a list of MFT indices (one per line); otherwise
// --offset/--count/--step walk a range.
void cmd_scananim(const Args& a) {
    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl; try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON: ") + ex.what()); }

    std::vector<size_t> ids;
    if (has(a, "ids")) {
        std::ifstream in(a.at("ids")); size_t v; while (in >> v) ids.push_back(v);
    } else {
        size_t off  = has(a, "offset") ? to_u64(a.at("offset")) : 0;
        size_t cnt  = has(a, "count")  ? to_u64(a.at("count"))  : 20000;
        size_t step = has(a, "step")   ? to_u64(a.at("step"))   : 1;
        size_t end  = std::min(dat.mft_data_list.size(), off + cnt);
        for (size_t i = off; i < end; i += step) ids.push_back(i);
    }
    size_t maxHits = has(a, "limit") ? to_u64(a.at("limit")) : 20;

    json hits = json::array();
    size_t scanned = 0, modl = 0, withImports = 0, animOnly = 0, withClips = 0;
    for (size_t idx : ids) {
        if (idx >= dat.mft_data_list.size()) continue;
        const MftData& e = dat.mft_data_list[idx];
        if (e.size == 0) continue;
        std::vector<uint8_t> data;
        try { data = decompress_entry(read_entry_bytes(dat.file_info.file_path, e), e.extra_bytes()); }
        catch (...) { continue; }
        ++scanned;
        if (data.size() < 16 || data[0] != 'P' || data[1] != 'F' || tag_at(data, 8) != "MODL") continue;
        ++modl;
        castlemist::model::Model m;
        try { m = castlemist::model::Extractor(data, tpl).extract(); } catch (...) { continue; }
        if (!m.anim.present) continue;
        if (!m.anim.clips.empty()) ++withClips;
        if (m.meshes.empty() && !m.anim.clips.empty()) ++animOnly;
        if (m.anim.imports.empty()) continue;
        ++withImports;
        if (hits.size() >= maxHits) continue;
        json imps = json::array();
        for (const auto& imp : m.anim.imports)
            imps.push_back({{"fileId", imp.fileId}, {"sequenceCount", imp.sequences.size()}});
        hits.push_back({{"index", idx}, {"meshes", m.meshes.size()},
                        {"localClips", m.anim.clips.size()},
                        {"importCount", m.anim.imports.size()}, {"imports", std::move(imps)}});
    }
    json j;
    j["ok"] = true; j["scanned"] = scanned; j["modl"] = modl;
    j["withClips"] = withClips; j["animationOnly"] = animOnly; j["withImports"] = withImports;
    j["hits"] = std::move(hits);
    emit(j);
}

void cmd_model(const Args& a) {
    // template
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl;
    try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON error: ") + ex.what()); }

    // decompressed MODL bytes
    std::vector<uint8_t> data;
    if (has(a, "data")) {
        data = read_file(a.at("data"));
    } else {
        Gw2Dat dat;
        load_dat_file(dat, need(a, "dat"));
        uint32_t idx = 0;
        data = extract_bytes(dat, a, idx);
    }

    castlemist::model::Model model = castlemist::model::Extractor(data, tpl).extract();

    // JSON summary
    json meshes = json::array();
    size_t totalV = 0, totalTri = 0;
    for (const auto& m : model.meshes) {
        json bindings = json::array();
        for (size_t k = 0; k < m.boneBindings.size(); ++k) bindings.push_back(m.boneBindings[k]);
        json sampleIdx = json::array();
        for (size_t k = 0; k < m.vertices.size() && k < 6; ++k)
            sampleIdx.push_back({m.vertices[k].boneIdx[0], m.vertices[k].boneIdx[1],
                                 m.vertices[k].boneIdx[2], m.vertices[k].boneIdx[3]});
        meshes.push_back({{"fvf", m.fvf},
                          {"vertexCount", m.vertices.size()},
                          {"declaredVertexCount", m.vertexCount},
                          {"indexCount", m.indices.size()},
                          {"triangles", m.indices.size() / 3},
                          {"materialIndex", m.materialIndex},
                          {"hasSkin", m.hasSkin},
                          {"boneBindingCount", m.boneBindings.size()},
                          {"resolvedBindings", [&]{ int n=0; for(int x:m.boneBindingSkelIndex) if(x>=0)++n; return n; }()},
                          {"boneBindings", bindings},
                          {"sampleBlendIdx", sampleIdx},
                          {"minBound", {m.minB[0], m.minB[1], m.minB[2]}},
                          {"maxBound", {m.maxB[0], m.maxB[1], m.maxB[2]}}});
        totalV += m.vertices.size();
        totalTri += m.indices.size() / 3;
    }
    json mats = json::array();
    for (const auto& mt : model.materials) {
        json texs = json::array();
        for (const auto& t : mt.textures)
            texs.push_back({{"fileId", t.fileId}, {"token", t.token}, {"flags", t.flags}, {"uvIndex", t.uvIndex}});
        json consts = json::array();
        for (const auto& c : mt.constants)
            consts.push_back({{"name", c.name}, {"value", {c.value[0], c.value[1], c.value[2], c.value[3]}}});
        mats.push_back({{"index", mt.index},
                        {"materialId", mt.materialId},
                        {"materialFile", mt.materialFile},
                        {"materialFlags", mt.materialFlags},
                        {"sortOrder", mt.sortOrder},
                        {"sortLayer", mt.sortLayer},
                        {"textureFileIds", mt.textureFileIds()},
                        {"textures", texs},
                        {"constants", consts}});
    }

    // optional OBJ export (positions + uv + normals + faces), for validation
    if (has(a, "obj")) {
        std::ofstream o(a.at("obj"));
        if (!o) fail("cannot write --obj");
        o << "# gw2model export\n";
        size_t voff = 1;
        for (size_t mi = 0; mi < model.meshes.size(); ++mi) {
            const auto& m = model.meshes[mi];
            o << "o mesh" << mi << "\n";
            for (const auto& v : m.vertices) o << "v " << v.px << " " << v.py << " " << v.pz << "\n";
            for (const auto& v : m.vertices) o << "vt " << v.u << " " << (1.0f - v.v) << "\n";
            for (const auto& v : m.vertices) o << "vn " << v.nx << " " << v.ny << " " << v.nz << "\n";
            for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
                uint64_t a0 = voff + m.indices[i], b0 = voff + m.indices[i+1], c0 = voff + m.indices[i+2];
                o << "f " << a0 << "/" << a0 << "/" << a0 << " " << b0 << "/" << b0 << "/" << b0
                  << " " << c0 << "/" << c0 << "/" << c0 << "\n";
            }
            voff += m.vertices.size();
        }
    }

    json j;
    j["ok"] = true;
    j["meshCount"] = model.meshes.size();
    j["totalVertices"] = totalV;
    j["totalTriangles"] = totalTri;
    j["meshes"] = std::move(meshes);
    j["materials"] = std::move(mats);
    // particle clouds + effect lights
    const auto& fx = model.effects;
    json emitters = json::array();
    for (const auto& em : fx.emitters) {
        emitters.push_back({{"spawnPeriod", em.spawnPeriod},
                            {"spawnShape", em.spawnShape},
                            {"lifetime", {em.lifetime[0], em.lifetime[1]}},
                            {"spawnGroupSize", {em.spawnGroupSize[0], em.spawnGroupSize[1]}},
                            {"speed", {em.velocity[3][0], em.velocity[3][1]}},
                            {"colorBegin", {em.colorBegin[0][0], em.colorBegin[0][1], em.colorBegin[0][2], em.colorBegin[0][3]}},
                            {"colorEnd", {em.colorEnd[0][0], em.colorEnd[0][1], em.colorEnd[0][2], em.colorEnd[0][3]}},
                            {"windInfluence", em.windInfluence},
                            {"spawnWindSpeed", {em.spawnWindSpeed[0], em.spawnWindSpeed[1]}},
                            {"scaleInitial", {em.scaleInitial[0][0], em.scaleInitial[0][1]}},
                            {"hasPlane", em.hasPlane},
                            {"hasMesh", em.hasMesh},
                            {"meshFileId", em.meshFileId},
                            {"flipbook", em.flipbook.present
                                ? json{{"cols", em.flipbook.columns}, {"rows", em.flipbook.rows}, {"count", em.flipbook.count}, {"fps", em.flipbook.fps}}
                                : json(nullptr)}});
    }
    json clouds = json::array();
    for (const auto& c : fx.clouds)
        clouds.push_back({{"materialIndex", c.materialIndex}, {"bone", c.bone}, {"flags", c.flags},
                          {"gravity", {c.acceleration[0], c.acceleration[1], c.acceleration[2]}},
                          {"emitterIndices", c.emitterIndices}});
    json lights = json::array();
    for (const auto& L : fx.lights)
        lights.push_back({{"bone", L.bone}, {"color", {L.color[0], L.color[1], L.color[2]}},
                          {"intensity", L.intensity}, {"near", L.nearDistance}, {"far", L.farDistance}});
    j["effects"] = {{"cloudCount", fx.clouds.size()}, {"emitterCount", fx.emitters.size()},
                    {"lightCount", fx.lights.size()}, {"clouds", clouds}, {"emitters", emitters}, {"lights", lights}};
    if (has(a, "obj")) j["obj"] = a.at("obj");
    emit(j);
}

// Resolve MODL materials with the renderer's AMAT technique and effect rules.
// Count unresolved tokens separately so that missing passes stay visible.
//
//   gw2dat_cli matcensus --dat <Gw2.dat> --template <json> [--count N] [--step N]
void cmd_matcensus(const Args& a) {
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl; try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON: ") + ex.what()); }

    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    size_t offset = has(a, "offset") ? to_u64(a.at("offset")) : 0;
    size_t count  = has(a, "count")  ? to_u64(a.at("count"))  : 20000;
    size_t step   = has(a, "step")   ? to_u64(a.at("step"))   : 1;
    size_t wantModels = has(a, "models") ? to_u64(a.at("models")) : 400;
    size_t end = std::min(dat.mft_data_list.size(), offset + count);

    // Many materials name the same AMAT; decompressing it once per material would
    // dominate the run. Cache the bytes, not the parse -- the parse depends on the
    // material token and so differs per material.
    std::map<uint32_t, std::vector<uint8_t>> amat_cache;

    size_t models = 0, materials = 0, resolved = 0, byToken = 0, unmatched = 0;
    size_t opaque = 0, blended = 0, noShader = 0, noAmat = 0;
    std::map<uint32_t, size_t> passHist, techHist;
    std::map<int, size_t> qualityHist;

    for (size_t i = offset; i < end && models < wantModels; i += step) {
        const MftData& e = dat.mft_data_list[i];
        if (e.size < 2000) continue;
        std::vector<uint8_t> data;
        try { data = decompress_entry(read_entry_bytes(dat.file_info.file_path, e), e.extra_bytes()); }
        catch (...) { continue; }
        if (data.size() < 16 || data[0] != 'P' || data[1] != 'F') continue;
        if (tag_at(data, 8) != "MODL") continue;

        castlemist::model::Model model;
        try { model = castlemist::model::Extractor(data, tpl).extract(); } catch (...) { continue; }
        if (model.materials.empty()) continue;
        ++models;

        for (const auto& m : model.materials) {
            ++materials;
            if (m.materialFile == 0) { ++noAmat; continue; }
            uint32_t fnBase = get_by_base_id(dat, m.materialFile);
            if (fnBase == 0 || fnBase - 1 >= dat.mft_data_list.size()) { ++noAmat; continue; }

            auto it = amat_cache.find(fnBase);
            if (it == amat_cache.end()) {
                std::vector<uint8_t> bytes;
                const MftData& ae = dat.mft_data_list[fnBase - 1];
                try { bytes = decompress_entry(read_entry_bytes(dat.file_info.file_path, ae), ae.extra_bytes()); }
                catch (...) { bytes.clear(); }
                it = amat_cache.emplace(fnBase, std::move(bytes)).first;
            }
            if (it->second.empty()) { ++noAmat; continue; }

            castlemist::model::AmatSet set;
            try { set = castlemist::model::Extractor(it->second, tpl).extractAmat(); }
            catch (...) { ++noAmat; continue; }
            if (!set.error.empty()) { ++noAmat; continue; }

            ++resolved;
            techHist[set.techniqueCount]++;
            passHist[set.maxPassCount]++;
            qualityHist[set.selectedQuality]++;
            if (set.tokenMatched) ++byToken; else ++unmatched;
            if (set.psIndex < 0) ++noShader;
            else if (castlemist::model::isBlendState(set.renderState)) ++blended;
            else ++opaque;
        }
    }

    auto pct = [](size_t n, size_t d) { return d ? (100.0 * (double)n / (double)d) : 0.0; };
    json j;
    j["ok"] = true;
    j["models"] = models;
    j["materials"] = materials;
    j["resolved"] = resolved;
    j["unresolvableAmat"] = noAmat;
    j["selection"] = {{"byEngineToken", byToken}, {"byHeuristic", 0}, {"unmatched", unmatched},
                      {"tokenMatchPct", pct(byToken, resolved)}};
    // The calibration target: a real frame's material pass is ~82% blend-disabled.
    j["draw"] = {{"opaque", opaque}, {"blended", blended}, {"noShader", noShader},
                 {"blendedPct", pct(blended, opaque + blended)}};
    json th = json::object(); for (auto& kv : techHist) th[std::to_string(kv.first)] = kv.second;
    json ph = json::object(); for (auto& kv : passHist) ph[std::to_string(kv.first)] = kv.second;
    json qh = json::object(); for (auto& kv : qualityHist) qh[std::to_string(kv.first)] = kv.second;
    j["techniqueCountHistogram"] = th;   // quality levels per AMAT
    j["maxPassCountHistogram"] = ph;     // does any AMAT carry more than one pass?
    j["selectedQualityHistogram"] = qh;  // 4 ultra / 3 high / 2 medium / 1 low / 0 unknown
    j["uniqueAmats"] = amat_cache.size();
    emit(j);
}

void cmd_effscan(const Args& a) {
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl; try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON error: ") + ex.what()); }

    Gw2Dat dat;
    load_dat_file(dat, need(a, "dat"));
    size_t offset = has(a, "offset") ? to_u64(a.at("offset")) : 0;
    size_t count  = has(a, "count")  ? to_u64(a.at("count"))  : 20000;
    size_t step   = has(a, "step")   ? to_u64(a.at("step"))   : 1;
    size_t maxHits= has(a, "limit")  ? to_u64(a.at("limit"))  : 40;
    size_t minSize= has(a, "min-size")? to_u64(a.at("min-size")) : 2000;
    size_t total = dat.mft_data_list.size();
    size_t end = std::min(total, offset + count);

    json hits = json::array();
    size_t scanned = 0, models = 0;
    for (size_t i = offset; i < end && hits.size() < maxHits; i += step) {
        const MftData& e = dat.mft_data_list[i];
        if (e.size == 0 || e.size < minSize) continue;
        std::vector<uint8_t> data;
        try { data = decompress_entry(read_entry_bytes(dat.file_info.file_path, e), e.extra_bytes()); }
        catch (...) { continue; }
        if (data.size() < 16 || data[0] != 'P' || data[1] != 'F') continue;
        if (tag_at(data, 8) != "MODL") continue;
        ++scanned;
        castlemist::model::Model model;
        try { model = castlemist::model::Extractor(data, tpl).extract(); } catch (...) { continue; }
        ++models;
        const auto& fx = model.effects;
        if (fx.clouds.empty() && fx.lights.empty()) continue;
        bool anyFlip = false; size_t planeEm = 0;
        for (const auto& em : fx.emitters) { if (em.flipbook.present) anyFlip = true; if (em.hasPlane) ++planeEm; }
        hits.push_back({{"index", i}, {"baseId", i + 1}, {"clouds", fx.clouds.size()},
                        {"emitters", fx.emitters.size()}, {"planeEmitters", planeEm},
                        {"lights", fx.lights.size()}, {"flipbook", anyFlip}, {"bytes", data.size()}});
    }
    json j; j["ok"] = true; j["scannedModels"] = models; j["parsedModels"] = models;
    j["hits"] = std::move(hits);
    emit(j);
}

// ---- tiny pose math for validating the Granny decode against the bind pose ----
// Bones carry local TRS (Position, Orientation quat xyzw, ScaleShear 3x3 row-major).
// Granny transform: v' = pos + R(quat) * (ScaleShear * v). World = compose down
// parents. jointPos = world translation -- must match the InverseWorld-derived
// bind position (Bone.worldPos) for the "zeropose" clip.
namespace posemath {
inline void quatToM3(const float q[4], float m[9]) {
    float x=q[0],y=q[1],z=q[2],w=q[3];
    float n=x*x+y*y+z*z+w*w; float s = n>1e-12f ? 2.0f/n : 0.0f;
    float xs=x*s,ys=y*s,zs=z*s, wx=w*xs,wy=w*ys,wz=w*zs, xx=x*xs,xy=x*ys,xz=x*zs, yy=y*ys,yz=y*zs,zz=z*zs;
    m[0]=1-(yy+zz); m[1]=xy-wz;   m[2]=xz+wy;
    m[3]=xy+wz;     m[4]=1-(xx+zz);m[5]=yz-wx;
    m[6]=xz-wy;     m[7]=yz+wx;   m[8]=1-(xx+yy);
}
inline void m3mul(const float a[9], const float b[9], float o[9]) {
    for (int r=0;r<3;++r) for (int c=0;c<3;++c)
        o[r*3+c]=a[r*3+0]*b[0*3+c]+a[r*3+1]*b[1*3+c]+a[r*3+2]*b[2*3+c];
}
inline void m3vec(const float m[9], const float v[3], float o[3]) {
    for (int r=0;r<3;++r) o[r]=m[r*3+0]*v[0]+m[r*3+1]*v[1]+m[r*3+2]*v[2];
}
} // namespace posemath

// Compose a clip's per-bone local transforms (Granny track if the name matches,
// otherwise the bone's own bind LocalTransform) down the hierarchy; returns the
// per-bone world positions. Assumes parent index < child index (GW2 order).
std::vector<std::array<float,3>> composePose(const castlemist::model::Skeleton& sk, const castlemist::granny::Anim& anim) {
    using namespace posemath;
    std::vector<std::array<float,9>> wLin(sk.bones.size());
    std::vector<std::array<float,3>> wPos(sk.bones.size());
    // name -> track index
    std::unordered_map<std::string,int> trackByName;
    for (size_t i=0;i<anim.tracks.size();++i) trackByName[anim.tracks[i].name]=(int)i;
    for (size_t i=0;i<sk.bones.size();++i) {
        const auto& b = sk.bones[i];
        float pos[3]={b.localPos[0],b.localPos[1],b.localPos[2]};
        float quat[4]={b.localQuat[0],b.localQuat[1],b.localQuat[2],b.localQuat[3]};
        float ss[9]; std::memcpy(ss,b.scaleShear,sizeof ss);
        auto it = trackByName.find(b.name);
        if (it!=trackByName.end()) {
            const castlemist::granny::Track& tr = anim.tracks[it->second];
            castlemist::granny::sample(tr.pos, 0.0f, pos, 3);
            castlemist::granny::sample(tr.ori, 0.0f, quat, 4);
            castlemist::granny::sample(tr.sca, 0.0f, ss, 9);
        }
        float R[9]; quatToM3(quat,R);
        float L[9]; m3mul(R,ss,L);              // linear = R * ScaleShear
        int p = b.parent;
        if (p>=0 && p<(int)i) {
            float wl[9]; m3mul(wLin[p].data(),L,wl);
            float rp[3]; m3vec(wLin[p].data(),pos,rp);
            std::memcpy(wLin[i].data(),wl,sizeof wl);
            for (int k=0;k<3;++k) wPos[i][k]=wPos[p][k]+rp[k];
        } else {
            std::memcpy(wLin[i].data(),L,sizeof L);
            for (int k=0;k<3;++k) wPos[i][k]=pos[k];
        }
    }
    return wPos;
}

void cmd_topo(const Args& a) {
    using namespace castlemist::extract::topography;
    if (has(a, "dat") == has(a, "data") && !has(a,"models")) fail("topo needs either --dat or --data");
    const auto dir = need(a, "out");
    if (dir.empty() || dir == "true") fail("--out needs a new folder name");
    Options options;
    auto number = [&](const char* key, auto& dest) {
        const auto& s = a.at(key);
        const auto end = s.data() + s.size();
        const auto result = std::from_chars(s.data(), end, dest);
        if (result.ec != std::errc{} || result.ptr != end)
            fail(std::string("Invalid number for --") + key);
    };
    if (has(a,"resolution") && a.at("resolution") != "native") {
        number("resolution",options.resolution);
        if (!options.resolution) fail("Use --resolution native or 2 to 8192 pixels");
    }
    if (has(a,"layers")) number("layers",options.layers);
    if (has(a,"models")) {
        if (!has(a,"dat")) fail("--models needs --dat <Gw2.dat> for the referenced model files");
        options.modelArchive = need(a,"dat");
        if (!has(a,"layers")) options.layers = 1;
        if (has(a,"template")) {
            std::string error;
            if (!castlemist::tpl::load_from_file(need(a,"template"),error)) fail(error);
        }
    }
    if (has(a,"gap")) number("gap",options.gap);
    if (has(a,"interval")) number("interval",options.interval);
    if (has(a,"min")) number("min",options.lower.emplace());
    if (has(a,"max")) number("max",options.upper.emplace());
    if (has(a,"types")) {
        const auto& types = a.at("types");
        options.types.clear();
        if (types == "all") options.types.assign(std::begin(products),std::end(products));
        else {
            size_t start = 0;
            for (;;) {
                const auto comma = types.find(',', start);
                options.types.push_back(types.substr(start, comma-start));
                if (comma == std::string::npos) break;
                start = comma+1;
            }
        }
    }
    std::vector<uint8_t> bytes;
    if (has(a,"data")) bytes = read_file(need(a,"data"));
    else {
        Gw2Dat dat;
        load_dat_file(dat, need(a,"dat"));
        uint32_t idx = 0;
        bytes = extract_bytes(dat, a, idx);
        options.baseId = idx+1;
    }
    auto result = export_map(bytes, options, dir);
    result["ok"] = true;
    result["out"] = dir;
    emit(result);
}

// Parse an `area` (map) packfile's prop placement -> the list of placed models
// with their world transforms. Foundation for rendering a whole map scene.
void cmd_map(const Args& a) {
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl;
    try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON error: ") + ex.what()); }

    std::vector<uint8_t> data;
    if (has(a, "data")) data = read_file(a.at("data"));
    else { Gw2Dat dat; load_dat_file(dat, need(a, "dat")); uint32_t i = 0; data = extract_bytes(dat, a, i); }

    castlemist::model::Extractor ex(data, tpl);
    auto props = ex.parseMapProps();
    auto terr = ex.parseTerrain();
    auto coll = ex.parseMapCollision();

    // Unique models + overall bounds.
    std::unordered_map<uint32_t,int> uniq;
    float lo[3]={1e30f,1e30f,1e30f}, hi[3]={-1e30f,-1e30f,-1e30f};
    for (const auto& p : props) {
        uniq[p.fileId]++;
        for (int k=0;k<3;++k){ lo[k]=std::min(lo[k],p.pos[k]); hi[k]=std::max(hi[k],p.pos[k]); }
    }
    json sample = json::array();
    for (size_t i=0;i<props.size() && i<10;++i) {
        const auto& p = props[i];
        sample.push_back({{"fileId",p.fileId},{"pos",{p.pos[0],p.pos[1],p.pos[2]}},
                          {"rot",{p.rot[0],p.rot[1],p.rot[2]}},{"scale",p.scale}});
    }
    json j;
    j["ok"] = true;
    j["propCount"] = props.size();
    j["uniqueModels"] = uniq.size();
    if (!props.empty()) { j["boundsMin"]={lo[0],lo[1],lo[2]}; j["boundsMax"]={hi[0],hi[1],hi[2]}; }
    j["sample"] = std::move(sample);
    json tj;
    tj["present"] = terr.present;
    if (terr.present) {
        float hlo = 1e30f, hhi = -1e30f;
        for (float h : terr.heights) { hlo = std::min(hlo, h); hhi = std::max(hhi, h); }
        tj["dims"] = {terr.dimX, terr.dimY};
        tj["heightSamples"] = terr.heights.size();
        tj["vertsPerChunkSide"] = terr.vertsPerChunkSide;
        tj["swapDistance"] = terr.swapDistance;
        tj["heightMin"] = hlo; tj["heightMax"] = hhi;
        if (terr.hasRect) tj["rect"] = {terr.rect[0], terr.rect[1], terr.rect[2], terr.rect[3]};
    }
    j["terrain"] = std::move(tj);
    json cj = {{"present", coll.present}, {"hasWater", coll.hasWater}, {"waterZ", coll.waterZ},
               {"verts", coll.verts.size() / 3}, {"tris", coll.indices.size() / 3}};
    if (!coll.verts.empty()) {
        float clo[3] = {1e30f, 1e30f, 1e30f}, chi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i + 2 < coll.verts.size(); i += 3)
            for (int k = 0; k < 3; ++k) {
                clo[k] = std::min(clo[k], coll.verts[i + k]);
                chi[k] = std::max(chi[k], coll.verts[i + k]);
            }
        cj["boundsMin"] = {clo[0], clo[1], clo[2]};
        cj["boundsMax"] = {chi[0], chi[1], chi[2]};
    }
    for (const auto& kv : coll.counts) cj[kv.first] = kv.second;
    j["collision"] = std::move(cj);
    {
        auto zones = ex.parseMapZones();
        std::unordered_map<uint32_t,int> zu;
        json zs2 = json::array();
        size_t transforms = 0;
        for (const auto& z : zones) {
            zu[z.fileId]++;
            if (z.hasTransform) ++transforms;
        }
        for (size_t i = 0; i < zones.size() && i < 5; ++i)
            zs2.push_back({{"fileId",zones[i].fileId},{"pos",{zones[i].pos[0],zones[i].pos[1],zones[i].pos[2]}}});
        j["zones"] = {{"placements", zones.size()}, {"uniqueModels", zu.size()},
                      {"collisionTransforms", transforms}, {"sample", zs2}};
    }
    emit(j);
}

// Dump the skeleton + embedded animation of a MODL packfile (validation aid).
void cmd_skel(const Args& a) {
    std::string tpl_path = need(a, "template");
    std::ifstream tin(tpl_path, std::ios::binary);
    if (!tin) fail("cannot open template: " + tpl_path);
    json tpl;
    try { tin >> tpl; } catch (const std::exception& ex) { fail(std::string("template JSON error: ") + ex.what()); }

    // The DAT stays open past extraction so --imports can follow the model's
    // external animation banks (each is another MODL, fetched by fileId).
    Gw2Dat dat;
    bool haveDat = false;
    std::vector<uint8_t> data;
    if (has(a, "data")) {
        data = read_file(a.at("data"));
    } else {
        load_dat_file(dat, need(a, "dat"));
        haveDat = true;
        uint32_t idx = 0;
        data = extract_bytes(dat, a, idx);
    }

    castlemist::model::Model model = castlemist::model::Extractor(data, tpl).extract();

    // --imports: load ModelFileAnimationBank.imports and merge their clips in,
    // the way the client's Model_CreateAnimationBanksFromImports does. Off by
    // default because it multiplies the work -- a character can name 60+ banks.
    int mergedClips = 0;
    if (has(a, "imports") && haveDat) {
        mergedClips = castlemist::model::resolveAnimImports(model, tpl, [&](uint32_t fileId) {
            std::vector<uint8_t> b;
            uint32_t base = get_by_base_id(dat, fileId);
            if (base && base - 1 < dat.mft_data_list.size())
                b = decompress_entry(read_entry_bytes(dat.file_info.file_path,
                                                      dat.mft_data_list[base - 1]),
                                     dat.mft_data_list[base - 1].extra_bytes());
            return b;
        });
    }
    const auto& sk = model.skeleton;

    json bones = json::array();
    for (const auto& b : sk.bones)
        bones.push_back({{"name", b.name}, {"parent", b.parent},
                         {"worldPos", {b.worldPos[0], b.worldPos[1], b.worldPos[2]}},
                         {"localPos", {b.localPos[0], b.localPos[1], b.localPos[2]}}});
    json clips = json::array();
    for (const auto& c : model.anim.clips) {
        // Decode the header so the listing is readable: an animation-only file
        // has no token64 (its bank entry lives in whatever model imports it),
        // and the clip's only name is the one inside the Granny blob.
        std::string name; float duration = 0; size_t trackGroups = 0;
        if (!c.rawGranny.empty()) {
            castlemist::granny::Anim ga =
                castlemist::granny::parse(c.rawGranny.data(), c.rawGranny.size(), c.ptrSize);
            if (ga.valid) { name = ga.name; duration = ga.duration; trackGroups = ga.tracks.size(); }
        }
        clips.push_back({{"token", c.token}, {"moveSpeed", c.moveSpeed},
                         {"bankFileId", c.bankFileId},
                         {"name", name}, {"duration", duration}, {"trackCount", trackGroups},
                         {"grannyBytes", c.rawGranny.size()}, {"fixups", c.fixups.size()},
                         {"grannyFileOffset", c.grannyFileOffset}});
    }

    // Which clip to inspect/validate (default 0 = usually the zeropose).
    size_t clipIdx = 0;
    if (has(a, "clip")) { long v = std::stol(a.at("clip")); if (v >= 0 && (size_t)v < model.anim.clips.size()) clipIdx = (size_t)v; }

    // Optional: dump the selected clip's raw Granny blob + fixup table for offline analysis.
    if (has(a, "anim-out") && !model.anim.clips.empty()) {
        const auto& c = model.anim.clips[clipIdx];
        std::ofstream ob(a.at("anim-out"), std::ios::binary);
        ob.write(reinterpret_cast<const char*>(c.rawGranny.data()), c.rawGranny.size());
        std::ofstream of(a.at("anim-out") + ".fixups", std::ios::binary);
        of.write(reinterpret_cast<const char*>(c.fixups.data()), c.fixups.size() * 4);
    }

    // Decode clip[0]'s Granny animation and verify: composing its per-bone local
    // transforms down the hierarchy must reproduce the InverseWorld-derived bind
    // positions (the embedded clip is "zeropose"). This validates the decoder +
    // pose math end-to-end.
    json validate = json::object();
    if (!model.anim.clips.empty() && !model.anim.clips[clipIdx].rawGranny.empty() && sk.present) {
        const auto& raw = model.anim.clips[clipIdx].rawGranny;
        castlemist::granny::Anim anim = castlemist::granny::parse(raw.data(), raw.size(), model.anim.clips[clipIdx].ptrSize);
        validate["clipName"] = anim.name;
        validate["duration"] = anim.duration;
        validate["trackCount"] = anim.tracks.size();
        // Count keyframed curves (knots>0) -> whether the clip has real motion.
        size_t keyframed = 0, totalKnots = 0;
        for (const auto& tr : anim.tracks)
            for (const castlemist::granny::Curve* c : {&tr.ori, &tr.pos, &tr.sca}) {
                if (!c->knots.empty()) { ++keyframed; totalKnots += c->knots.size(); }
            }
        validate["keyframedCurves"] = keyframed;
        validate["totalKnots"] = totalKnots;
        if (anim.valid) {
            auto posed = composePose(sk, anim);
            double sum2 = 0; float mx = 0; int matched = 0;
            std::unordered_map<std::string,int> tn;
            for (size_t i=0;i<anim.tracks.size();++i) tn[anim.tracks[i].name]=1;
            for (size_t i=0;i<sk.bones.size();++i) {
                if (tn.count(sk.bones[i].name)) matched++;
                float dx=posed[i][0]-sk.bones[i].worldPos[0];
                float dy=posed[i][1]-sk.bones[i].worldPos[1];
                float dz=posed[i][2]-sk.bones[i].worldPos[2];
                double e=std::sqrt((double)dx*dx+dy*dy+dz*dz);
                sum2+=e*e; if (e>mx) mx=(float)e;
            }
            validate["tracksMatchingBones"] = matched;
            validate["rmsError"] = std::sqrt(sum2/std::max<size_t>(1,sk.bones.size()));
            validate["maxError"] = mx;

            // Skin-matrix identity check (mirrors renderer update_bone_palette):
            // SkinMat = InverseWorld(row) * AnimatedWorld(row) must be ~identity at
            // the bind (zeropose) pose, i.e. skinned mesh == rest mesh.
            using namespace posemath;
            std::vector<std::array<float,9>> wLin(sk.bones.size());
            std::vector<std::array<float,3>> wPos(sk.bones.size());
            std::unordered_map<std::string,int> tbn;
            for (size_t i=0;i<anim.tracks.size();++i) tbn[anim.tracks[i].name]=(int)i;
            for (size_t i=0;i<sk.bones.size();++i) {
                const auto& b=sk.bones[i];
                float pos[3]={b.localPos[0],b.localPos[1],b.localPos[2]};
                float quat[4]={b.localQuat[0],b.localQuat[1],b.localQuat[2],b.localQuat[3]};
                float ss[9]; std::memcpy(ss,b.scaleShear,sizeof ss);
                auto it=tbn.find(b.name);
                if (it!=tbn.end()){castlemist::granny::sample(anim.tracks[it->second].pos,0,pos,3);
                    castlemist::granny::sample(anim.tracks[it->second].ori,0,quat,4);
                    castlemist::granny::sample(anim.tracks[it->second].sca,0,ss,9);}
                float R[9]; quatToM3(quat,R); float L[9]; m3mul(R,ss,L);
                int p=b.parent;
                if(p>=0&&p<(int)i){m3mul(wLin[p].data(),L,wLin[i].data());
                    float rp[3];m3vec(wLin[p].data(),pos,rp);
                    for(int k=0;k<3;++k)wPos[i][k]=wPos[p][k]+rp[k];}
                else{std::memcpy(wLin[i].data(),L,sizeof L);for(int k=0;k<3;++k)wPos[i][k]=pos[k];}
            }
            double skinErr=0; float skinMax=0;
            for (size_t b=0;b<sk.bones.size();++b){
                const float* lin=wLin[b].data(); const float* pos=wPos[b].data();
                float Wr[16]={lin[0],lin[3],lin[6],0, lin[1],lin[4],lin[7],0, lin[2],lin[5],lin[8],0, pos[0],pos[1],pos[2],1};
                const float* IB=sk.bones[b].invWorld;
                for(int r=0;r<4;++r)for(int c=0;c<4;++c){
                    float v=IB[r*4+0]*Wr[c]+IB[r*4+1]*Wr[4+c]+IB[r*4+2]*Wr[8+c]+IB[r*4+3]*Wr[12+c];
                    float id=(r==c)?1.0f:0.0f; float e=std::fabs(v-id);
                    skinErr+=e*e; if(e>skinMax)skinMax=e;
                }
            }
            validate["skinIdentityRms"]=std::sqrt(skinErr/std::max<size_t>(1,sk.bones.size()*16));
            validate["skinIdentityMax"]=skinMax;

            // Skin-MOTION test: pose the rig with the renderer's wobble at t=1.0,
            // build the same skin palette, and skin real mesh vertices. Max
            // displacement > 0 proves the mesh follows the bones (CPU side).
            {
                std::vector<std::array<float,9>> wl(sk.bones.size());
                std::vector<std::array<float,3>> wp(sk.bones.size());
                float t=1.0f;
                for (size_t i=0;i<sk.bones.size();++i){
                    const auto& b=sk.bones[i];
                    float pos[3]={b.localPos[0],b.localPos[1],b.localPos[2]};
                    float quat[4]={b.localQuat[0],b.localQuat[1],b.localQuat[2],b.localQuat[3]};
                    float ss[9]; std::memcpy(ss,b.scaleShear,sizeof ss);
                    if (b.parent>=0){ float a=0.35f*std::sin(2.2f*t+i*0.5f),s2=std::sin(a*0.5f),c2=std::cos(a*0.5f);
                        float ex[4]={s2,0,0,c2},q[4];
                        q[0]=quat[3]*ex[0]+quat[0]*ex[3]+quat[1]*ex[2]-quat[2]*ex[1];
                        q[1]=quat[3]*ex[1]-quat[0]*ex[2]+quat[1]*ex[3]+quat[2]*ex[0];
                        q[2]=quat[3]*ex[2]+quat[0]*ex[1]-quat[1]*ex[0]+quat[2]*ex[3];
                        q[3]=quat[3]*ex[3]-quat[0]*ex[0]-quat[1]*ex[1]-quat[2]*ex[2];
                        std::memcpy(quat,q,sizeof q);}
                    float R[9]; quatToM3(quat,R); float L[9]; m3mul(R,ss,L);
                    int p=b.parent;
                    if(p>=0&&p<(int)i){m3mul(wl[p].data(),L,wl[i].data());float rp[3];m3vec(wl[p].data(),pos,rp);
                        for(int k=0;k<3;++k)wp[i][k]=wp[p][k]+rp[k];}
                    else{std::memcpy(wl[i].data(),L,sizeof L);for(int k=0;k<3;++k)wp[i][k]=pos[k];}
                }
                // palette
                std::vector<std::array<float,16>> pal(sk.bones.size());
                for(size_t b=0;b<sk.bones.size();++b){
                    const float* lin=wl[b].data(); const float* pos=wp[b].data();
                    float Wr[16]={lin[0],lin[3],lin[6],0, lin[1],lin[4],lin[7],0, lin[2],lin[5],lin[8],0, pos[0],pos[1],pos[2],1};
                    const float* IB=sk.bones[b].invWorld;
                    for(int r=0;r<4;++r)for(int c=0;c<4;++c)
                        pal[b][r*4+c]=IB[r*4+0]*Wr[c]+IB[r*4+1]*Wr[4+c]+IB[r*4+2]*Wr[8+c]+IB[r*4+3]*Wr[12+c];
                }
                float maxDisp=0; int tested=0, skinnedVerts=0;
                for (const auto& mesh : model.meshes){
                    if (mesh.boneBindingSkelIndex.empty()) continue;
                    for (size_t vi=0; vi<mesh.vertices.size() && vi<2000; ++vi){
                        const auto& vtx=mesh.vertices[vi];
                        float acc[3]={0,0,0}; float wsum=0;
                        for(int c=0;c<4;++c){
                            int raw=vtx.boneIdx[c];
                            int sb=(raw>=0&&raw<(int)mesh.boneBindingSkelIndex.size())?mesh.boneBindingSkelIndex[raw]:-1;
                            float w=vtx.boneWt[c];
                            if(sb<0||sb>=(int)sk.bones.size()||w<=0) continue;
                            const float* m=pal[sb].data();
                            float x=vtx.px,y=vtx.py,z=vtx.pz;
                            // row-vector * row-major matrix
                            acc[0]+=w*(x*m[0]+y*m[4]+z*m[8]+m[12]);
                            acc[1]+=w*(x*m[1]+y*m[5]+z*m[9]+m[13]);
                            acc[2]+=w*(x*m[2]+y*m[6]+z*m[10]+m[14]);
                            wsum+=w;
                        }
                        if(wsum>1e-6f){++skinnedVerts;
                            float dx=acc[0]-vtx.px,dy=acc[1]-vtx.py,dz=acc[2]-vtx.pz;
                            float dsp=std::sqrt(dx*dx+dy*dy+dz*dz); if(dsp>maxDisp)maxDisp=dsp;}
                        ++tested;
                    }
                }
                validate["wobbleMaxDisplacement"]=maxDisp;
                validate["skinnedVertsTested"]=skinnedVerts;
                // sample vertex 0 bone data
                if(!model.meshes.empty() && !model.meshes[0].vertices.empty()){
                    const auto& v0=model.meshes[0].vertices[0];
                    validate["v0_idx"]={v0.boneIdx[0],v0.boneIdx[1],v0.boneIdx[2],v0.boneIdx[3]};
                    validate["v0_wt"]={v0.boneWt[0],v0.boneWt[1],v0.boneWt[2],v0.boneWt[3]};
                }
            }
        }
    }

    // External animation banks: the files this model pulls clips from. Reported
    // unresolved (fileId + declared sequence names) -- following them needs the
    // DAT, which `modelinfo` deliberately does not touch.
    json imports = json::array();
    for (const auto& imp : model.anim.imports) {
        json seqs = json::array();
        for (const auto& s : imp.sequences)
            seqs.push_back({{"token", s.token}, {"duration", s.duration}});
        imports.push_back({{"fileId", imp.fileId}, {"sequenceCount", imp.sequences.size()},
                           {"sequences", std::move(seqs)}});
    }

    json j;
    j["ok"] = true;
    j["skeleton"] = {{"present", sk.present}, {"fileVersion", sk.fileVersion},
                     {"skelDataType", sk.skelDataType}, {"externalRef", sk.externalRef},
                     {"boneCount", sk.bones.size()}, {"bones", std::move(bones)}};
    j["animation"] = {{"present", model.anim.present}, {"chunkVersion", model.anim.chunkVersion},
                      {"typeKey", model.anim.typeKey}, {"clipCount", model.anim.clips.size()},
                      {"clips", std::move(clips)},
                      {"modelReference", model.anim.modelReference},
                      {"importCount", model.anim.imports.size()},
                      {"mergedImportClips", mergedClips},
                      {"imports", std::move(imports)}};
    j["poseValidation"] = std::move(validate);
    emit(j);
}

// ---------------------------------------------------------------------------
//  compression / encoding (inverse tools)
// ---------------------------------------------------------------------------

// compress: raw file --in -> ANet Method0 --out. Default output is a full
// CRC32C-framed MFT entry payload (round-trips through `decompress`, real
// checksums); --bitstream emits the bare Method0 bitstream instead. Always
// self-verifies.
void cmd_compress(const Args& a) {
    std::vector<uint8_t> data = read_file(need(a, "in"));
    std::string out = need(a, "out");
    bool bare = has(a, "bitstream");

    std::vector<uint8_t> packed;
    bool verified = false;
    try {
        if (bare) {
            packed = castlemist::cmp::compress_method0(std::span<const uint8_t>(data));
            std::vector<uint8_t> back = castlemist::cmp::decompress_method0(std::span<const uint8_t>(packed), data.size());
            verified = (back == data);
        } else {
            packed = castlemist::cmp::compress_entry(std::span<const uint8_t>(data));
            std::vector<uint8_t> back = castlemist::cmp::decode_archive_payload(packed, 8);
            verified = (back == data);
        }
    } catch (const std::exception& ex) {
        fail(std::string("compress failed: ") + ex.what());
    }

    std::ofstream of(out, std::ios::binary);
    if (!of) fail("cannot write output file: " + out);
    of.write(reinterpret_cast<const char*>(packed.data()), static_cast<std::streamsize>(packed.size()));

    json j;
    j["ok"] = true;
    j["out"] = out;
    j["originalSize"] = data.size();
    j["compressedSize"] = packed.size();
    j["ratio"] = data.empty() ? 0.0 : (double)packed.size() / (double)data.size();
    j["format"] = bare ? "method0-bitstream" : "method0-entry";
    j["extraBytes"] = bare ? 0 : 8;
    j["verified"] = verified; // decompress(compress(x)) == x
    if (!verified) j["warning"] = "round-trip verification FAILED -- output is not decodable";
    emit(j);
}

// decompress: a Method0-compressed file --in (full CRC-framed entry) -> raw --out.
// The symmetric counterpart of `compress`, useful for verifying externally.
void cmd_decompress(const Args& a) {
    std::vector<uint8_t> raw = read_file(need(a, "in"));
    std::string out = need(a, "out");
    std::vector<uint8_t> data;
    try {
        if (has(a, "extra-bytes")) {
            const auto extra = to_u64(a.at("extra-bytes"));
            if (extra > UINT16_MAX) fail("--extra-bytes must be 0..65535");
            data = castlemist::cmp::decode_archive_payload_with_policy(raw, static_cast<uint16_t>(extra));
        } else {
            // Loose dumps have no MFT: preserve fixed-eight-byte recovery.
            data = castlemist::cmp::decode_archive_bytes(raw, true);
        }
    } catch (const std::exception& ex) {
        fail(std::string("decompress failed: ") + ex.what());
    }
    std::ofstream of(out, std::ios::binary);
    if (!of) fail("cannot write output file: " + out);
    of.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    json j;
    j["ok"] = true;
    j["out"] = out;
    j["compressedSize"] = raw.size();
    j["decompressedSize"] = data.size();
    j["type"] = sniff_type(data);
    emit(j);
}

// encode-texture: a PNG/JPG/etc --in -> ATEX --out (DXT1|DXT5, default DXT5).
// Self-verifies by decoding the result back and reporting the mean abs error.
void cmd_encode_texture(const Args& a) {
    std::string in = need(a, "in");
    std::string out = need(a, "out");
    std::string fmt = has(a, "format") ? a.at("format") : "DXT5";

    int W = 0, H = 0, comp = 0;
    unsigned char* pixels = stbi_load(in.c_str(), &W, &H, &comp, 4); // force RGBA
    if (!pixels) fail(std::string("cannot read image: ") + in + " (" + stbi_failure_reason() + ")");
    std::vector<uint8_t> rgba(pixels, pixels + (size_t)W * H * 4);
    stbi_image_free(pixels);

    std::vector<uint8_t> atex;
    try {
        atex = castlemist::atex::encode(rgba.data(), W, H, fmt);
    } catch (const std::exception& ex) {
        fail(std::string("encode failed: ") + ex.what());
    }

    // Verify: parse + decode mip 0, measure reconstruction error vs the source.
    double mae = -1.0; int mipCount = 0;
    try {
        castlemist::atex::Texture tex = castlemist::atex::parse(atex.data(), atex.size());
        mipCount = (int)tex.mips.size();
        castlemist::atex::Image img = castlemist::atex::decode(tex, 0);
        if (img.width == W && img.height == H) {
            bool dxt5 = (fmt == "DXT5");
            double sum = 0; size_t cnt = 0;
            for (size_t p = 0; p < (size_t)W * H; ++p) {
                for (int c = 0; c < 3; ++c) { sum += std::abs((int)img.rgba[p * 4 + c] - (int)rgba[p * 4 + c]); ++cnt; }
                if (dxt5) { sum += std::abs((int)img.rgba[p * 4 + 3] - (int)rgba[p * 4 + 3]); ++cnt; }
            }
            mae = cnt ? sum / (double)cnt : 0.0;
        }
    } catch (const std::exception& ex) {
        fail(std::string("encode produced an ATEX that failed to decode: ") + ex.what());
    }

    std::ofstream of(out, std::ios::binary);
    if (!of) fail("cannot write output file: " + out);
    of.write(reinterpret_cast<const char*>(atex.data()), static_cast<std::streamsize>(atex.size()));

    json j;
    j["ok"] = true;
    j["out"] = out;
    j["width"] = W;
    j["height"] = H;
    j["format"] = fmt;
    j["sourceChannels"] = comp;
    j["atexSize"] = atex.size();
    j["mipCount"] = mipCount;
    j["meanAbsError"] = mae; // 0..255 per channel; lossy BCn, small is expected
    emit(j);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        fail("usage: gw2dat_cli <info|list|lookup|resolve|streams|scanstreams|extract|texture|parse|gen-template|sniff|"
             "compress|decompress|encode-texture|scananim|map|topo> [--flags] "
             "[--decoder fast|stream|reference|compare] [--crc verify|skip]");
    }
    std::string cmd = argv[1];
    Args a = parse_args(argc, argv, 2);
    try {
        configure_decoder(a);
        if (cmd == "info") cmd_info(a);
        else if (cmd == "list") cmd_list(a);
        else if (cmd == "lookup") cmd_lookup(a);
        else if (cmd == "streams") cmd_streams(a);
        else if (cmd == "scanstreams") cmd_scanstreams(a);
        else if (cmd == "extract") cmd_extract(a);
        else if (cmd == "texture") cmd_texture(a);
        else if (cmd == "parse") cmd_parse(a);
        else if (cmd == "gen-template") cmd_gen_template(a);
        else if (cmd == "sniff") cmd_sniff(a);
        else if (cmd == "resolve") cmd_resolve(a);
        else if (cmd == "model") cmd_model(a);
        else if (cmd == "skel") cmd_skel(a);
        else if (cmd == "map") cmd_map(a);
        else if (cmd == "topo") cmd_topo(a);
        else if (cmd == "scanpf") cmd_scanpf(a);
        else if (cmd == "scancloth") cmd_scancloth(a);
        else if (cmd == "scananim") cmd_scananim(a);
        else if (cmd == "amat") cmd_amat(a);
        else if (cmd == "effscan") cmd_effscan(a);
        else if (cmd == "matcensus") cmd_matcensus(a);
        else if (cmd == "compress") cmd_compress(a);
        else if (cmd == "decompress") cmd_decompress(a);
        else if (cmd == "encode-texture") cmd_encode_texture(a);
        else fail("unknown command: " + cmd);
    } catch (const std::exception& ex) {
        fail(ex.what());
    }
    return 0;
}

#include "castlemist/format/template_generator.h"

#include "castlemist/core/bytes.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace castlemist::format {
namespace {

using Json = nlohmann::ordered_json;
using core::Bytes;

constexpr size_t kChunkInfoStride = 16;
constexpr size_t kVersionStride = 24;
constexpr size_t kDescriptorStride = 32;
constexpr size_t kMaxExeBytes = 256 * 1024 * 1024;
constexpr size_t kMaxCandidates = 16384;
constexpr size_t kMaxValidationReads = 4 * 1024 * 1024;
constexpr size_t kMaxTypes = 32768;
constexpr size_t kMaxGraphEntries = 250000; // version slots, fields and variant alternatives combined
constexpr size_t kMaxFields = 1024;
constexpr size_t kMaxDepth = 256;
constexpr size_t kMaxAlternatives = 4096;
// By-value layout limits, checked before a record is kept so that no reader of the template
// can recurse, loop or overflow on it. The current client's largest struct is 512 bytes, its
// longest fixed array 31 elements and its deepest by-value nesting 2.
constexpr size_t kMaxInlineDepth = 64;
constexpr uint64_t kMaxArrayCount = 65536;
constexpr uint64_t kMaxInlineBytes = 1024 * 1024;
constexpr uint32_t kMaxVersions = 99;      // the scripts' 0 < nver < 100
constexpr uint16_t kMaxRootFieldId = 0x1d; // the scripts' root heuristic
constexpr uint16_t kMaxTokenFieldId = 0x25; // token32 and token64, accepted in nested structs
// Reads spent on explaining skipped records, apart from the validation budget so that a
// warning can never fail or change a run. When spent, the explaining stops.
constexpr size_t kMaxDiagnosticReads = 1024 * 1024;
constexpr uint32_t kMaxDiagnosedVersions = 1024;
constexpr size_t kMaxWarnings = 64;

struct Cancelled {};

// A descriptor graph that cannot be read: a pointer outside the initialized sections, or a
// descriptor with no terminator. It drops the chunk record being walked, not the run.
struct BadGraph : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void check_cancel(const TemplateGenOptions& options) {
    if (options.cancel && options.cancel->load(std::memory_order_relaxed)) throw Cancelled{};
}

void report(const TemplateGenOptions& options, float value) {
    check_cancel(options);
    if (options.progress) options.progress(value);
    check_cancel(options);
}

std::vector<uint8_t> read_exe(const std::filesystem::path& exe, const TemplateGenOptions& options) {
    std::ifstream in(exe, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("Could not open the client executable.");
    const auto size = in.tellg();
    if (size < 0 || size > kMaxExeBytes)
        throw std::runtime_error("The client executable is larger than 256 MiB or unreadable.");
    std::vector<uint8_t> data(static_cast<size_t>(size));
    in.seekg(0);
    constexpr size_t block = 1024 * 1024;
    for (size_t offset = 0; offset < data.size(); offset += block) {
        report(options, 0.2f * static_cast<float>(offset) / static_cast<float>(data.size()));
        const size_t count = std::min(block, data.size() - offset);
        if (!in.read(reinterpret_cast<char*>(data.data() + offset), count))
            throw std::runtime_error("Could not read the complete client executable.");
    }
    return data;
}

struct Section {
    std::string name;
    uint32_t rva;
    uint32_t size;
    uint32_t raw_offset;
    uint32_t initialized_size;
};

class PeImage {
public:
    explicit PeImage(Bytes file) : file_(file) {
        if (!file_.match(0, "MZ", 2) || !file_.has(0x3c, 4))
            throw std::runtime_error("The client executable has no DOS header.");
        const size_t nt = file_.u32(0x3c);
        if (nt < 0x40 || !file_.has(nt, 24) || !file_.match(nt, "PE\0\0", 4))
            throw std::runtime_error("The client executable has an invalid PE header.");
        if (file_.u16(nt + 4) != 0x8664)
            throw std::runtime_error("The client executable is not an x64 (AMD64) image.");
        const size_t count = file_.u16(nt + 6);
        timestamp = file_.u32(nt + 8);
        const size_t opt_size = file_.u16(nt + 20);
        const size_t opt = nt + 24;
        if (!file_.has(opt, opt_size) || opt_size < 2)
            throw std::runtime_error("The client executable has a truncated PE optional header.");
        if (file_.u16(opt) != 0x20b)
            throw std::runtime_error("The client executable must be a 64-bit PE (PE32+).");
        if (opt_size < 112)
            throw std::runtime_error("The client executable has a truncated PE32+ header.");
        base = file_.u64(opt + 24);
        const uint32_t image_size = file_.u32(opt + 56);
        const uint32_t headers_size = file_.u32(opt + 60);
        const size_t table = opt + opt_size;
        // Windows supports up to 96 sections. Require their whole table inside the PE headers.
        if (count == 0 || count > 96 || !file_.has(0, headers_size) ||
            table + count * 40 > headers_size ||
            base > std::numeric_limits<uint64_t>::max() - UINT32_MAX)
            throw std::runtime_error("The client executable has an invalid PE section table.");

        for (size_t i = 0; i < count; ++i) {
            const size_t s = table + i * 40;
            const uint32_t vsize = file_.u32(s + 8);
            const uint32_t rva = file_.u32(s + 12);
            const uint32_t raw_size = file_.u32(s + 16);
            const uint32_t raw_offset = file_.u32(s + 20);
            const uint32_t size = vsize ? vsize : raw_size;
            if ((raw_size && !file_.has(raw_offset, raw_size)) || size > UINT32_MAX - rva ||
                rva + size > image_size)
                throw std::runtime_error("The client executable has a truncated or invalid section.");
            if (size == 0) continue;
            std::string name(reinterpret_cast<const char*>(file_.data() + s), 8);
            name.resize(std::min(name.size(), name.find('\0')));
            sections_.push_back({std::move(name), rva, size, raw_offset, std::min(size, raw_size)});
        }
        // Neither the mapped ranges nor the file bytes behind them may overlap each other or
        // the headers: a descriptor read from one section must not be another's bytes too.
        const auto overlapping = [headers_size](std::vector<std::pair<uint32_t, uint32_t>> ranges) {
            std::sort(ranges.begin(), ranges.end());
            uint32_t end = headers_size;
            for (const auto& [start, length] : ranges) {
                if (start < end) return true;
                end = start + length;
            }
            return false;
        };
        std::vector<std::pair<uint32_t, uint32_t>> mapped, raw;
        for (const auto& section : sections_) {
            mapped.emplace_back(section.rva, section.size);
            if (section.initialized_size) raw.emplace_back(section.raw_offset, section.initialized_size);
        }
        if (overlapping(std::move(mapped)) || overlapping(std::move(raw)))
            throw std::runtime_error("The client executable has overlapping PE sections.");
        std::stable_sort(sections_.begin(), sections_.end(),
                         [](const Section& a, const Section& b) { return a.rva < b.rva; });
    }

    const Section* initialized_section(std::string_view name) const {
        for (const auto& s : sections_)
            if (s.name == name && s.initialized_size != 0) return &s;
        return nullptr;
    }

    Bytes data(const Section& s) const {
        return Bytes(file_.data() + s.raw_offset, s.initialized_size);
    }

    // The on-disk pointers are preferred-ImageBase VAs. Read only initialized section
    // bytes: file-alignment padding and zero-filled tails are no source of descriptors.
    Bytes at(uint64_t va, size_t count) const {
        if (va < base || va - base > UINT32_MAX) return {};
        const auto rva = static_cast<uint32_t>(va - base);
        const auto it = std::upper_bound(sections_.begin(), sections_.end(), rva,
                                         [](uint32_t x, const Section& s) { return x < s.rva; });
        if (it == sections_.begin()) return {};
        const auto& s = *std::prev(it);
        const size_t offset = rva - s.rva;
        if (offset > s.initialized_size || count > s.initialized_size - offset) return {};
        return Bytes(file_.data() + s.raw_offset + offset, count);
    }

    uint64_t base = 0;
    uint32_t timestamp = 0;

private:
    Bytes file_;
    std::vector<Section> sections_;
};

bool ascii_alnum(uint8_t byte) {
    return (byte >= '0' && byte <= '9') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= 'a' && byte <= 'z');
}

std::string hex(uint64_t value) {
    char buf[16];
    const auto end = std::to_chars(buf, buf + sizeof(buf), value, 16).ptr;
    for (auto* p = buf; p != end; ++p)
        if (*p >= 'a' && *p <= 'f') *p -= 'a' - 'A';
    return std::string(buf, end);
}

// Indexed by the client's field id. Unrecognized ids use the script's dword fallback.
constexpr std::string_view kKinds[] = {
    "dword", "dword", "dword", "dword", "dword", "byte", "byte4", "double",
    "dword", "dword", "dword", "filename", "float", "float2", "float3", "float4",
    "dword", "qword", "wchar_ptr", "char_ptr", "dword", "word", "byte16", "byte3",
    "dword2", "dword4", "word3", "fileref", "dword", "dword", "dword", "dword",
    "dword", "dword", "dword", "dword", "token32", "token64",
};
static_assert(std::size(kKinds) == kMaxTokenFieldId + 1);

bool known_kind(uint16_t tid) { return tid < std::size(kKinds); }

std::string_view simple_kind(uint16_t tid) { return known_kind(tid) ? kKinds[tid] : "dword"; }

struct ChunkInfo {
    size_t offset;
    std::string name;
    uint32_t nver;
    uint64_t tab;
};

struct TabUse {
    uint32_t nver = 0;
    std::set<std::string> containers;
};

// ordered_json's objects use a vector. Keep an index for objects with many keys
// so insertion stays in discovery order without a linear search per struct.
struct IndexedObject {
    size_t position(const std::string& key) {
        const auto [it, inserted] = index.try_emplace(key, json.size());
        if (inserted) json.get_ref<Json::object_t&>().emplace_back(key, Json::object());
        return it->second;
    }

    Json& at(size_t i) { return (json.get_ref<Json::object_t&>().begin() + i)->second; }

    size_t size() const { return json.size(); }

    // Removes the keys added after the object had `count` of them.
    void truncate(size_t count) {
        auto& entries = json.get_ref<Json::object_t&>();
        for (auto it = entries.begin() + count; it != entries.end(); ++it) index.erase(it->first);
        entries.erase(entries.begin() + count, entries.end());
    }

    Json json = Json::object();
    std::map<std::string, size_t> index;
};

class Reflection {
public:
    Reflection(const PeImage& pe, const TemplateGenOptions& options, std::vector<std::string>& warnings)
        : pe_(pe), options_(options), warnings_(warnings) {}

    void collect(const Section& section) {
        const Bytes bytes = pe_.data(section);
        const uint64_t start = pe_.base + section.rva;
        section_va_ = start;
        const uint64_t end = start + bytes.size();
        // Match the script's strict end bound and its 4-byte scan alignment.
        for (size_t off = 0; off + kChunkInfoStride < bytes.size(); off += 4) {
            if (off % (256 * 1024) == 0)
                report(options_, 0.2f + 0.55f * static_cast<float>(off) / bytes.size());
            const auto* name = bytes.data() + off;
            if (!ascii_alnum(name[0]) || !ascii_alnum(name[1]) || !ascii_alnum(name[2]) ||
                (name[3] != 0 && !ascii_alnum(name[3])))
                continue;
            const auto nver = bytes.u32(off + 4);
            if (nver == 0) continue;
            const auto tab = bytes.u64(off + 8);
            if (tab <= start || tab >= end) continue;
            std::string record(reinterpret_cast<const char*>(name), name[3] ? 4 : 3);
            if (nver > kMaxVersions) {
                explain_version_count(record, start + off, nver, tab);
                continue;
            }
            if (!is_struct_tab(tab, nver)) {
                explain_token_root(record, start + off, nver, tab);
                continue;
            }
            if (infos_.size() == kMaxCandidates)
                throw std::runtime_error("Too many chunk_info candidates in the client executable.");
            infos_.push_back({off, std::move(record), nver, tab});
        }
    }

    Json document(const std::u8string& filename, uint64_t size) {
        struct Container {
            std::string name;
            IndexedObject chunks;
        };
        Json containers = Json::object();
        using ObjectEntries = Json::object_t;
        std::map<std::string, size_t> container_index;
        std::vector<Container> file_types;
        std::map<std::string, std::map<uint64_t, TabUse>> used_by;
        std::vector<std::string> names;
        size_t run_start = 0;
        size_t kept = 0;
        for (size_t i = 0; i < infos_.size(); ++i) {
            report(options_, 0.75f + 0.15f * static_cast<float>(i) / infos_.size());
            const auto& info = infos_[i];
            if (i == 0 || info.offset - infos_[i - 1].offset != kChunkInfoStride) run_start = i;
            const auto& container = infos_[run_start].name;
            const auto [entry, new_container] =
                container_index.try_emplace(container, file_types.size());
            if (new_container) file_types.push_back({container, {}});
            auto& file = file_types[entry->second].chunks;
            Json versions;
            if (!walk(info, versions)) continue;
            ++kept;
            if (!versions.empty()) file.at(file.position(info.name)).update(versions);

            const auto [name, new_name] = used_by.try_emplace(info.name);
            if (new_name) names.push_back(info.name);
            auto& use = name->second[info.tab];
            use.nver = std::max(use.nver, info.nver);
            use.containers.insert(container);
        }
        if (kept == 0) throw std::runtime_error(first_bad_graph_);
        auto& entries = containers.get_ref<ObjectEntries&>();
        for (auto& file : file_types)
            entries.emplace_back(std::move(file.name), std::move(file.chunks.json));

        Json chunks = Json::object();
        Json struc_tabs = Json::object();
        for (const auto& name : names) {
            const auto& tabs = used_by.at(name);
            Json layouts = Json::array();
            for (const auto& [tab, use] : tabs) {
                // Every record of this tab was walked above, the longest one included, so this
                // reads only what was read there and cannot fail.
                auto versions = version_map(tab, use.nver);
                // Python's set iteration gives chunks no stable key order. Use discovery order
                // and the longest sighting of a tab shared by records with different counts.
                if (tabs.size() == 1 && !versions.empty())
                    chunks.get_ref<ObjectEntries&>().emplace_back(name, versions);
                layouts.push_back({{"tab", "0x" + hex(tab)}, {"nver", use.nver},
                                   {"usedBy", use.containers}, {"versions", std::move(versions)}});
            }
            struc_tabs.get_ref<ObjectEntries&>().emplace_back(name, std::move(layouts));
        }

        return {{"format", "gw2packfile"}, {"pointerSize", 64},
                {"source", {{"exe", std::string(filename.begin(), filename.end())},
                            {"tool", "castlemist"}, {"peTimestamp", pe_.timestamp}, {"size", size}}},
                {"fileTypes", std::move(containers)}, {"chunks", std::move(chunks)},
                {"strucTabs", std::move(struc_tabs)}, {"types", std::move(types_.json)}};
    }

    bool empty() const { return infos_.empty(); }

    uint64_t record_va(const ChunkInfo& info) const { return section_va_ + info.offset; }

private:
    Bytes validation_read(uint64_t va, size_t count) {
        if (++validation_reads_ > kMaxValidationReads)
            throw std::runtime_error("Too many reflection-table validation reads.");
        if (validation_reads_ % 4096 == 0) check_cancel(options_);
        return pe_.at(va, count);
    }

    // Reads for the scan's own decisions spend the validation budget, which fails the run when
    // exhausted. Reads that only explain a skipped record spend their own budget and, when it
    // is gone, read nothing, so explaining never changes what is generated.
    Bytes read(uint64_t va, size_t count, bool diagnostic) {
        if (!diagnostic) return validation_read(va, count);
        if (diagnostic_reads_ == kMaxDiagnosticReads) return {};
        ++diagnostic_reads_;
        return pe_.at(va, count);
    }

    // `nonempty`, when given, is set when at least one slot holds a descriptor.
    bool is_struct_tab(uint64_t tab, uint32_t nver, uint16_t max_root_id = kMaxRootFieldId,
                       bool diagnostic = false, bool* nonempty = nullptr) {
        for (uint32_t i = 0; i < nver; ++i) {
            const auto slot = read(tab + kVersionStride * i, 8, diagnostic);
            if (slot.empty()) return false;
            const auto desc = slot.u64(0);
            if (desc == 0) continue;
            if (!is_struct(desc, max_root_id, diagnostic)) return false;
            if (nonempty) *nonempty = true;
        }
        return true;
    }

    bool is_struct(uint64_t desc, uint16_t max_root_id, bool diagnostic) {
        // At most 49 fields before the terminator. Only candidate roots use this
        // heuristic, so nested fields may use ids above 0x1D (the token types).
        for (size_t i = 0; i < 50; ++i) {
            const auto entry = read(desc, 16, diagnostic);
            if (entry.empty()) return false;
            const auto tid = entry.u16(0);
            if (tid == 0) {
                const auto name = read(entry.u64(8), 1, diagnostic);
                return !name.empty() && ascii_alnum(name.u8(0));
            }
            if (tid > max_root_id) return false;
            desc += kDescriptorStride;
        }
        return false;
    }

    void warn(std::string message) {
        if (warnings_.size() < kMaxWarnings) {
            warnings_.push_back(std::move(message));
        } else if (warnings_.size() == kMaxWarnings) {
            warnings_.push_back("More warnings were left out.");
        }
    }

    // A record the scripts skip because a root struct uses a token field (0x1E-0x25), which
    // they accept only in nested structs. The client's MODL TOOL records are such: the
    // template has no TOOL table for models, and the MODL file type is split in two.
    void explain_token_root(const std::string& record, uint64_t va, uint32_t nver, uint64_t tab) {
        bool nonempty = false;
        if (!is_struct_tab(tab, nver, kMaxTokenFieldId, true, &nonempty) || !nonempty) return;
        warn("Skipped the chunk record " + record + " at 0x" + hex(va) + " (table 0x" + hex(tab) +
             "): a root struct uses a token field id (0x1E-0x25), which the scan accepts only in "
             "nested structs. The template leaves this record out.");
    }

    // A record the scripts skip because it lists 100 or more versions.
    void explain_version_count(const std::string& record, uint64_t va, uint32_t nver, uint64_t tab) {
        if (nver > kMaxDiagnosedVersions) return;
        bool nonempty = false;
        if (!is_struct_tab(tab, nver, kMaxTokenFieldId, true, &nonempty) || !nonempty) return;
        warn("Skipped the chunk record " + record + " at 0x" + hex(va) + " (table 0x" + hex(tab) +
             "): it lists " + std::to_string(nver) + " versions, and the scan accepts at most " +
             std::to_string(kMaxVersions) + ". The template leaves this record out.");
    }

    void check_kind(uint16_t tid, const std::string& owner) {
        if (known_kind(tid) || !unknown_kinds_.insert(tid).second) return;
        warn("Field id 0x" + hex(tid) + " (first seen in " + owner +
             ") is not a known kind; it was written as dword.");
    }

    Bytes require_bytes(uint64_t va, size_t count) const {
        const auto bytes = pe_.at(va, count);
        if (bytes.empty())
            throw BadGraph("A reflection pointer is outside the initialized PE sections.");
        return bytes;
    }

    // Walks one record's version table. When its graph cannot be read, everything the walk
    // registered is taken back, the record is dropped with a warning, and false is returned:
    // a record that only looked like a chunk table cannot stop the others. The scripts read
    // on through such pointers; there is nothing to read there.
    bool walk(const ChunkInfo& info, Json& versions) {
        const size_t types = types_.size();
        const size_t keys = key_log_.size();
        const size_t names = name_log_.size();
        const size_t owners = owner_log_.size();
        try {
            versions = version_map(info.tab, info.nver);
            check_layouts(types);
            return true;
        } catch (const BadGraph& e) {
            types_.truncate(types);
            for (size_t i = keys; i < key_log_.size(); ++i) keys_.erase(key_log_[i]);
            for (size_t i = names; i < name_log_.size(); ++i) names_.erase(name_log_[i]);
            for (size_t i = owners; i < owner_log_.size(); ++i) owners_.erase(owner_log_[i]);
            key_log_.resize(keys);
            name_log_.resize(names);
            owner_log_.resize(owners);
            if (first_bad_graph_.empty()) first_bad_graph_ = e.what();
            warn("Skipped the chunk record " + info.name + " at 0x" + hex(record_va(info)) +
                 " (table 0x" + hex(info.tab) + "): " + e.what());
            return false;
        }
    }

    // The template's readers lay a struct out by expanding its by-value members (`struct`
    // fields and fixed `array`s) in place, recursively, and step over pointers. Check that the
    // types added from @p first on can be laid out that way: no struct that contains itself by
    // value, a bounded nesting depth, element counts and sizes within the limits below, and no
    // fixed array of empty structs. Pointers, variants and array_ptr fields may refer to any
    // type, the struct itself included. A failure drops the record being walked.
    struct Layout {
        uint64_t size = 0;
        size_t height = 0; // by-value levels below the struct
    };
    using Layouts = std::map<std::string, std::optional<Layout>>; // nullopt while being laid out

    void check_layouts(size_t first) {
        Layouts layouts;
        for (size_t i = first; i < types_.size(); ++i) {
            const auto& entry = *(types_.json.get_ref<Json::object_t&>().begin() + i);
            layout(entry.first, 0, layouts);
        }
    }

    // @p depth is how far below the struct being checked @p type sits.
    Layout layout(const std::string& type, size_t depth, Layouts& layouts) {
        const auto too_deep = [] {
            return BadGraph("By-value structs nest more than " + std::to_string(kMaxInlineDepth) + " deep.");
        };
        if (const auto it = layouts.find(type); it != layouts.end()) {
            if (!it->second) throw BadGraph("The struct " + type + " contains itself by value.");
            if (depth + it->second->height > kMaxInlineDepth) throw too_deep();
            return *it->second;
        }
        if (depth > kMaxInlineDepth) throw too_deep();
        const auto pos = types_.index.find(type);
        if (pos == types_.index.end()) throw BadGraph("A struct refers to the missing type " + type + ".");
        layouts.emplace(type, std::nullopt);
        Layout total;
        for (const auto& field : types_.at(pos->second).at("fields")) {
            const auto [size, height] = field_layout(field, depth, layouts);
            if (size > kMaxInlineBytes - total.size)
                throw BadGraph("The struct " + type + " is larger than " + std::to_string(kMaxInlineBytes) +
                               " bytes.");
            total.size += size;
            total.height = std::max(total.height, height);
        }
        layouts.at(type) = total;
        return total;
    }

    // The bytes a field takes in its struct, and the by-value levels it adds below it.
    Layout field_layout(const Json& field, size_t depth, Layouts& layouts) {
        const auto& kind = field.at("kind").get_ref<const std::string&>();
        if (kind == "struct") {
            const auto inner = layout(field.at("type").get<std::string>(), depth + 1, layouts);
            return {inner.size, inner.height + 1};
        }
        if (kind != "array") return {scalar_size(kind), 0};
        const auto count = field.at("count").get<uint64_t>();
        if (count > kMaxArrayCount)
            throw BadGraph("A fixed array has " + std::to_string(count) + " elements; at most " +
                           std::to_string(kMaxArrayCount) + " are accepted.");
        const auto& element = field.at("element");
        Layout each{4, 0};
        if (element.is_object()) {
            const auto type = element.at("struct").get<std::string>();
            const auto inner = layout(type, depth + 1, layouts);
            each = {inner.size, inner.height + 1};
            // An element of no bytes would be read `count` times without moving on.
            if (each.size == 0 && count != 0) throw BadGraph("A fixed array repeats the empty struct " + type + ".");
        } else if (element.is_string()) {
            each.size = scalar_size(element.get_ref<const std::string&>());
        }
        if (each.size != 0 && count > kMaxInlineBytes / each.size)
            throw BadGraph("A fixed array is larger than " + std::to_string(kMaxInlineBytes) + " bytes.");
        return {count * each.size, each.height};
    }

    static uint64_t scalar_size(std::string_view kind) {
        static constexpr std::pair<std::string_view, uint64_t> sizes[] = {
            {"byte", 1}, {"byte3", 3}, {"byte4", 4}, {"byte16", 16}, {"word", 2}, {"word3", 6},
            {"dword", 4}, {"dword2", 8}, {"dword4", 16}, {"qword", 8}, {"float", 4}, {"float2", 8},
            {"float3", 12}, {"float4", 16}, {"double", 8}, {"fileref", 8}, {"token32", 4},
            {"token64", 8}, {"ptr", 8}, {"filename", 8}, {"wchar_ptr", 8}, {"char_ptr", 8},
            {"array_ptr", 12}, {"ptr_array_ptr", 12}, {"variant", 12}};
        for (const auto& [name, size] : sizes)
            if (name == kind) return size;
        return 4;
    }

    void count_graph_entry() {
        check_cancel(options_);
        if (++graph_entries_ > kMaxGraphEntries)
            throw std::runtime_error("The reflection tables contain too many entries.");
    }

    std::string cstr(uint64_t va) const {
        std::string name;
        if (va == 0) return name;
        // The scripts read at most 128 bytes and map each byte to the same Unicode code point.
        for (size_t i = 0; i < 128; ++i) {
            const auto byte = require_bytes(va + i, 1).u8(0);
            if (byte == 0) break;
            if (byte >= 0x80) {
                name += static_cast<char>(0xc0 | (byte >> 6));
                name += static_cast<char>(0x80 | (byte & 0x3f));
            } else {
                name += static_cast<char>(byte);
            }
        }
        return name;
    }

    Json version_map(uint64_t tab, uint32_t nver) {
        Json versions = Json::object();
        for (uint32_t i = 0; i < nver; ++i) {
            count_graph_entry();
            const auto desc = require_bytes(tab + kVersionStride * i, 8).u64(0);
            if (desc != 0) versions[std::to_string(i)] = build_struct(desc, 0);
        }
        return versions;
    }

    Json element(uint64_t child, size_t depth, const std::string& owner) {
        if (child == 0) return "dword";
        const auto entry = require_bytes(child, 16);
        const auto name = entry.u64(8);
        if (name == 0 || require_bytes(name, 1).u8(0) == 0) {
            check_kind(entry.u16(0), owner);
            return simple_kind(entry.u16(0));
        }
        return {{"struct", build_struct(child, depth)}};
    }

    Json member(Bytes entry, size_t depth, const std::string& owner) {
        const auto tid = entry.u16(0);
        auto name = cstr(entry.u64(8));
        const auto child = entry.u64(16);
        const auto count = entry.u64(24);
        switch (tid) {
        case 0x01:
            return {{"name", std::move(name)}, {"kind", "array"}, {"element", element(child, depth, owner)},
                    {"count", count}};
        case 0x02:
        case 0x03:
            return {{"name", std::move(name)}, {"kind", tid == 0x02 ? "array_ptr" : "ptr_array_ptr"},
                    {"element", element(child, depth, owner)}};
        case 0x10:
            return {{"name", std::move(name)}, {"kind", "ptr"}, {"target", element(child, depth, owner)}};
        case 0x14:
        case 0x1d: {
            auto e = element(child, depth, owner);
            if (e.is_object())
                return {{"name", std::move(name)}, {"kind", "struct"}, {"type", e["struct"]}};
            return {{"name", std::move(name)}, {"kind", std::move(e)}};
        }
        case 0x1c: {
            Json alternatives = Json::array();
            if (child) {
                if (count > kMaxAlternatives)
                    throw std::runtime_error("A reflection variant has too many alternatives.");
                for (size_t i = 0; i < count; ++i) {
                    count_graph_entry();
                    const auto desc = require_bytes(child + 8 * i, 8).u64(0);
                    alternatives.push_back(build_struct(desc, depth));
                }
            }
            return {{"name", std::move(name)}, {"kind", "variant"},
                    {"alternatives", std::move(alternatives)}};
        }
        default:
            check_kind(tid, owner);
            return {{"name", std::move(name)}, {"kind", simple_kind(tid)}};
        }
    }

    const std::string& build_struct(uint64_t desc, size_t depth) {
        if (const auto it = keys_.find(desc); it != keys_.end()) return it->second;
        if (depth == kMaxDepth || keys_.size() == kMaxTypes)
            throw std::runtime_error("The reflection descriptor graph is too large or too deep.");

        const auto name = [this, desc] {
            uint64_t cursor = desc;
            for (size_t i = 0; i <= kMaxFields; ++i, cursor += kDescriptorStride) {
                count_graph_entry();
                const auto entry = require_bytes(cursor, 16);
                if (entry.u16(0) == 0) return cstr(entry.u64(8));
            }
            throw BadGraph("A reflection descriptor has too many fields or no terminator.");
        }();
        auto key = name.empty() ? "Anon_" + hex(desc) : name;
        if (const auto [it, inserted] = names_.try_emplace(key, desc); inserted)
            name_log_.push_back(key);
        else if (it->second != desc)
            key += "_" + hex(desc & 0xfffff);
        // The suffix can meet another descriptor's key (the same name and low 20 address bits,
        // or a literal name of that form). The scripts then keep one of the two. Here every
        // descriptor gets a key of its own, so that no struct, nor a failed walk's placeholder,
        // can replace the definition of another.
        if (owners_.contains(key)) {
            const auto base = key + "_" + hex(desc);
            key = base;
            for (size_t n = 2; owners_.contains(key); ++n) key = base + "_" + std::to_string(n);
        }
        owners_.emplace(key, desc);
        owner_log_.push_back(key);

        // Record the name before walking children, as in Ghidra. Back edges produce
        // a type reference to this same key, with no second visit to the fields.
        const auto& id = keys_.emplace(desc, std::move(key)).first->second;
        key_log_.push_back(desc);
        const size_t pos = types_.position(id);
        types_.at(pos) = {{"fields", Json::array()}};
        Json fields = Json::array();
        for (uint64_t cursor = desc; require_bytes(cursor, 2).u16(0) != 0;
             cursor += kDescriptorStride) {
            // The walk above proved there is a terminator within kMaxFields.
            check_cancel(options_);
            fields.push_back(member(require_bytes(cursor, kDescriptorStride), depth + 1, id));
        }
        types_.at(pos)["fields"] = std::move(fields);
        return id;
    }

    const PeImage& pe_;
    const TemplateGenOptions& options_;
    std::vector<std::string>& warnings_;
    std::vector<ChunkInfo> infos_;
    size_t validation_reads_ = 0;
    size_t diagnostic_reads_ = 0;
    size_t graph_entries_ = 0;
    IndexedObject types_;
    std::map<uint64_t, std::string> keys_;
    std::map<std::string, uint64_t> names_;
    std::map<std::string, uint64_t> owners_; // every type key given out, and its descriptor
    std::set<uint16_t> unknown_kinds_;
    // What build_struct registered, in order, so that walk() can take a failed walk back.
    // Type keys are unique, so a failed walk only ever added types; it changed none.
    std::vector<uint64_t> key_log_;
    std::vector<std::string> name_log_;
    std::vector<std::string> owner_log_;
    std::string first_bad_graph_;
    uint64_t section_va_ = 0;
};

std::string shown(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

std::string win32_message(DWORD code) {
    return std::system_category().message(static_cast<int>(code));
}

// Writes @p bytes to @p target through a temporary file beside it, created exclusively and
// flushed to disk before it is renamed over the target: a reader sees the old template or the
// new one, never half of one, and any failure leaves the target as it was. The temporary file
// is then deleted, as far as Windows allows. @p check runs between written blocks and
// @p before_replace before every rename attempt; what either throws propagates once the
// temporary file is gone. A rename refused because another process holds the target open (a
// virus scanner, an editor) is retried for up to two seconds; a read-only target or a
// directory fails at once.
bool write_replacing(const std::filesystem::path& target, std::string_view bytes, std::string& error,
                     const std::function<void()>& check, const std::function<void()>& before_replace) {
    static std::atomic<unsigned> sequence{0};
    std::filesystem::path temp;
    HANDLE file = INVALID_HANDLE_VALUE;
    for (unsigned attempt = 0; attempt < 16 && file == INVALID_HANDLE_VALUE; ++attempt) {
        temp = target;
        temp += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(sequence++);
        file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (file == INVALID_HANDLE_VALUE) {
        error = "Could not create a temporary file beside " + shown(target) + ": " + win32_message(GetLastError());
        return false;
    }

    struct TempFile {
        HANDLE& file;
        const std::filesystem::path& path;
        bool keep = false;
        ~TempFile() {
            if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
            if (!keep) DeleteFileW(path.c_str());
        }
    } guard{file, temp};

    for (size_t offset = 0; offset < bytes.size();) {
        check();
        const auto count = static_cast<DWORD>(std::min<size_t>(bytes.size() - offset, 1u << 20));
        DWORD wrote = 0;
        if (!WriteFile(file, bytes.data() + offset, count, &wrote, nullptr) || wrote == 0) {
            error = "Could not write " + shown(temp) + ": " + win32_message(GetLastError());
            return false;
        }
        offset += wrote;
    }
    if (!FlushFileBuffers(file)) {
        error = "Could not flush " + shown(temp) + ": " + win32_message(GetLastError());
        return false;
    }
    const bool closed = CloseHandle(file);
    file = INVALID_HANDLE_VALUE;
    if (!closed) {
        error = "Could not close " + shown(temp) + ": " + win32_message(GetLastError());
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    auto pause = std::chrono::milliseconds(1);
    for (;;) {
        before_replace();
        if (MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            guard.keep = true;
            return true;
        }
        const DWORD code = GetLastError();
        const DWORD attributes = GetFileAttributesW(target.c_str());
        const bool fixed = attributes != INVALID_FILE_ATTRIBUTES &&
                           (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)) != 0;
        if (fixed || (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION) ||
            std::chrono::steady_clock::now() >= deadline) {
            error = "Could not replace " + shown(target) + ": " + win32_message(code);
            if (fixed) error += " (the target is read-only or a directory)";
            return false;
        }
        std::this_thread::sleep_for(pause);
        pause = std::min(pause * 2, std::chrono::milliseconds(50));
    }
}

TemplateGenResult generate(const std::filesystem::path& exe, const std::filesystem::path* out,
                           const TemplateGenOptions& options) {
    TemplateGenResult result;
    try {
        check_cancel(options);
        const auto data = read_exe(exe, options);
        const PeImage pe{Bytes(data)};
        result.exe_size = data.size();
        result.pe_timestamp = pe.timestamp;
        const auto* section = pe.initialized_section(".rdata");
        if (!section) section = pe.initialized_section(".text");
        if (!section)
            throw std::runtime_error("The client executable has no initialized .rdata or .text section.");

        Reflection reflection(pe, options, result.warnings);
        reflection.collect(*section);
        if (reflection.empty())
            throw std::runtime_error("No chunk_info reflection table was found.");

        auto doc = reflection.document(exe.filename().u8string(), result.exe_size);
        if (doc["types"].empty())
            throw std::runtime_error("The client executable has no usable reflection descriptors.");
        report(options, 0.95f);
        auto json = doc.dump(-1, ' ', true);
        if (out) {
            // The last progress before the rename: a cancel up to the rename keeps the old template.
            report(options, 0.98f);
            const auto check = [&] { check_cancel(options); };
            // Before every attempt, as the wait for a held target can be long and the path
            // can change meanwhile.
            const auto before_replace = [&] {
                check_cancel(options);
                if (std::filesystem::exists(*out) && std::filesystem::equivalent(exe, *out))
                    throw std::runtime_error("The output path identifies the client executable.");
            };
            if (!write_replacing(*out, json, result.error, check, before_replace)) return result;
            // Published: a cancel now changes nothing, so it is not checked, and the final
            // progress call is only a notification: what it throws cannot undo the result.
            if (options.progress) {
                try {
                    options.progress(1.0f);
                } catch (...) {
                }
            }
        } else {
            report(options, 1.0f);
        }
        result.chunk_count = doc["chunks"].size();
        result.type_count = doc["types"].size();
        result.json = std::move(json);
        result.ok = true;
    } catch (const Cancelled&) {
        result.cancelled = true;
        result.error = "Struct template generation cancelled.";
    } catch (const std::exception& e) {
        result.error = e.what();
    } catch (...) {
        result.error = "Struct template generation failed.";
    }
    return result;
}

} // namespace

TemplateGenResult generate_struct_template(const std::filesystem::path& exe,
                                           const TemplateGenOptions& options) {
    return generate(exe, nullptr, options);
}

TemplateGenResult generate_struct_template_file(const std::filesystem::path& exe,
                                                const std::filesystem::path& out,
                                                const TemplateGenOptions& options) {
    return generate(exe, &out, options);
}

} // namespace castlemist::format

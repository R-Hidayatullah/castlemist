#ifndef CASTLEMIST_FORMAT_TEMPLATE_GENERATOR_H
#define CASTLEMIST_FORMAT_TEMPLATE_GENERATOR_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

/// Generates the packfile struct template (gw2_packfile.json) straight from an installed
/// Gw2-64.exe, with no disassembler: the client's own chunk_info reflection table is read
/// from the PE image's bytes, as tools/structs/gen_gw2_json.py reads it through IDA. The
/// output has the same schema as that script's (format, pointerSize, source, fileTypes,
/// chunks, strucTabs, types), so castlemist::tpl::load_from_file accepts it.
namespace castlemist::format {

struct TemplateGenOptions {
    /// Called now and then with progress in [0, 1]. May be called from the calling thread
    /// only; may be empty. When a file is written, the call with 1 comes after it is in place,
    /// and an exception from that call is ignored.
    std::function<void(float)> progress;
    /// When set and it becomes true, generation stops and returns ok = false,
    /// cancelled = true. May be null.
    const std::atomic<bool>* cancel = nullptr;
};

struct TemplateGenResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;                  ///< Why it failed, in plain words; empty when ok.
    std::string json;                   ///< The template document (UTF-8), when ok.
    std::size_t chunk_count = 0;        ///< Chunk types described.
    std::size_t type_count = 0;         ///< Struct types described.
    uint32_t pe_timestamp = 0;          ///< The exe's PE header timestamp (source.peTimestamp).
    uint64_t exe_size = 0;              ///< The exe's size in bytes (source.size).
    std::vector<std::string> warnings;  ///< Non-fatal oddities worth showing the user.
};

/// Reads @p exe (normally <game folder>/Gw2-64.exe) and builds the template. Never throws;
/// every failure (missing file, not a 64-bit PE, no reflection table found, cancelled)
/// comes back as ok = false with `error` set. Blocking: run it on a worker thread.
TemplateGenResult generate_struct_template(const std::filesystem::path& exe, const TemplateGenOptions& options = {});

/// generate_struct_template, then writes the document to @p out (via a temporary file
/// and a rename, so a failed run never leaves a half-written template). On a write
/// failure the result is ok = false with `error` set.
TemplateGenResult generate_struct_template_file(const std::filesystem::path& exe, const std::filesystem::path& out,
                                                const TemplateGenOptions& options = {});

} // namespace castlemist::format

#endif

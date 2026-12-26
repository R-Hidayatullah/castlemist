/// @file Checked, named access to packed PF records. The caller holds the
/// JSON snapshot for the lifetime of the chunk and its borrowed field names.
#pragma once

#include "castlemist/core/packfile.h"
#include <nlohmann/json_fwd.hpp>
#include <map>
#include <string_view>

struct ExtractedEntry;

namespace castlemist::extract {

// Explicit snapshot for callers with their own schema. nullptr uses only the
// verified built-in layouts. The normal entry dispatcher loads the shared one.
bool preview_asset_pack(ExtractedEntry& entry, const nlohmann::json* doc);

namespace asset {

struct InvalidChunk {};
struct InvalidLayout {};

using Name = std::string_view;

struct Field {
    Name name, kind, element = {};
    size_t count = 1, offset = 0, size = 0;
};

struct Layout {
    std::vector<Field> fields;
    size_t size = 0;
    const Field* find(Name name) const;
};

struct Record;

struct Chunk : core::PackfileReader {
    size_t root, end;
    Chunk(const std::vector<uint8_t>& data, int width, const core::PackfileChunk& c,
          const nlohmann::json* doc);

    void require(size_t pos, size_t length) const;
    size_t pointer(size_t pos, size_t length) const;
    uint32_t file(size_t field) const;
    const Layout& layout(Name type, size_t depth = 0) const;
    size_t width(Name kind) const;

private:
    const nlohmann::json* doc_;
    mutable std::map<Name, Layout> layouts_;
};

struct Rows {
    size_t count = 0, first = 0, stride = 0;
    const Chunk* chunk = nullptr;
    const Layout* layout = nullptr;

    size_t operator[](size_t i) const { return first + i * stride; }
    Record record(size_t i) const;
};

struct Record {
    const Chunk& chunk;
    const Layout& layout;
    size_t pos;

    bool has(Name name) const { return layout.find(name) != nullptr; }
    const Field& field(Name name, Name kind) const;
    size_t address(Name name, Name kind) const;
    uint32_t number(Name name) const;
    uint64_t token(Name name) const;
    float real(Name name) const { return chunk.f32(address(name, "float")); }
    uint32_t file(Name name) const;
    Record nested(Name name) const;
    Rows rows(Name name, Name scalar = {}) const;
};

} // namespace asset
} // namespace castlemist::extract

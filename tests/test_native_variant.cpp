/// @file
/// @brief BinaryParser's "variant" template field, on hand-built packfiles.
///
/// A variant is {u32 index; ptr}: the pointer, self-relative to its own slot and signed,
/// aims at an instance of alternatives[index]. These pin the field's width for both
/// pointer sizes, both pointer directions, and the failure cases, and check that the field
/// after it is read from the right offset.

#include "test_framework.h"

#include "castlemist/native/BinaryParser.h"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace {

using Json = nlohmann::json;

constexpr uint32_t kBehind = 0xAAAA0001u;
constexpr uint32_t kAhead = 0xBBBB0002u;
constexpr uint32_t kAfter = 0x12345678u;

// A PF file with one TEST chunk whose root struct is {variant v; dword after}. One
// instance sits in the chunk header's padding, before the field, and one after it.
struct Packfile {
    int ptr;
    std::vector<uint8_t> bytes = std::vector<uint8_t>(96);
    static constexpr size_t kChunk = 12;
    static constexpr size_t kBehindAt = kChunk + 16;
    static constexpr size_t kField = kChunk + 32;
    size_t after;
    size_t ahead;

    explicit Packfile(int pointer_bytes) : ptr(pointer_bytes) {
        after = kField + 4 + ptr;
        ahead = after + 8;
        put(0, 'P', 1);
        put(1, 'F', 1);
        put(2, ptr == 8 ? 5 : 1, 2);  // PF version: bit 2 selects 64-bit pointers
        put(6, 12, 2);                // header size
        put(8, 0x54534554, 4);        // "TEST"
        put(kChunk, 0x54534554, 4);
        put(kChunk + 4, bytes.size() - kChunk - 8, 4);
        put(kChunk + 8, 0, 2);        // chunk version 0
        put(kChunk + 10, 32, 2);      // chunk header size: the data starts at kField
        put(kBehindAt, kBehind, 4);
        put(after, kAfter, 4);
        put(ahead, kAhead, 4);
    }

    void put(size_t offset, uint64_t value, size_t width) {
        for (size_t i = 0; i < width; ++i) bytes[offset + i] = (value >> (i * 8)) & 0xff;
    }

    void variant(uint32_t index, int64_t rel) {
        put(kField, index, 4);
        put(kField + 4, static_cast<uint64_t>(rel), ptr);
    }

    int64_t to(size_t target) const {
        return static_cast<int64_t>(target) - static_cast<int64_t>(kField + 4);
    }
};

Json make_template(Json alternatives = Json::array({"Behind", "Ahead"})) {
    return {{"format", "gw2packfile"},
            {"chunks", {{"TEST", {{"0", "Root"}}}}},
            {"types",
             {{"Root", {{"fields", {{{"name", "v"}, {"kind", "variant"}, {"alternatives", alternatives}},
                                    {{"name", "after"}, {"kind", "dword"}}}}}},
              {"Behind", {{"fields", {{{"name", "a"}, {"kind", "dword"}}}}}},
              {"Ahead", {{"fields", {{{"name", "b"}, {"kind", "dword"}}}}}}}}};
}

// The chunk's root struct fields: [v, after].
std::vector<ParsedNodePtr> parse_fields(const Packfile& pf, const Json& tpl = make_template()) {
    BinaryParser parser;
    ParsedNodePtr root;
    std::string error;
    CHECK(parser.parse(pf.bytes, tpl, root, error));
    CHECK(root != nullptr);
    CHECK_EQ(root->children.size(), 2u);  // the header, then the TEST chunk
    const auto fields = root->children.at(1)->children;
    CHECK_EQ(fields.size(), 2u);
    return fields;
}

// The field is 4 + pointer bytes, and the field after it is read where it is.
void check_layout(const Packfile& pf, const std::vector<ParsedNodePtr>& fields) {
    CHECK_EQ(fields[0]->offset, Packfile::kField);
    CHECK_EQ(fields[0]->size, static_cast<size_t>(4 + pf.ptr));
    CHECK_EQ(fields[1]->offset, pf.after);
    CHECK_EQ(fields[1]->valueString, std::to_string(kAfter));
}

void check_target(const ParsedNodePtr& v, const std::string& type, uint32_t value) {
    CHECK_EQ(v->children.size(), 1u);
    const auto& target = v->children.at(0);
    CHECK_EQ(target->typeName, type);
    CHECK_EQ(target->children.size(), 1u);
    CHECK_EQ(target->children.at(0)->valueString, std::to_string(value));
}

} // namespace

CM_TEST(variant, follows_forward_and_backward_pointers_at_both_widths) {
    for (const int ptr : {4, 8}) {
        Packfile pf(ptr);
        pf.variant(1, pf.to(pf.ahead));
        auto fields = parse_fields(pf);
        check_layout(pf, fields);
        CHECK_EQ(fields[0]->valueString, "index=1");
        check_target(fields[0], "Ahead", kAhead);

        // Backwards: a negative 32-bit displacement must be sign-extended, not read as
        // a large unsigned offset.
        pf.variant(0, pf.to(Packfile::kBehindAt));
        CHECK(pf.to(Packfile::kBehindAt) < 0);
        fields = parse_fields(pf);
        check_layout(pf, fields);
        CHECK_EQ(fields[0]->valueString, "index=0");
        check_target(fields[0], "Behind", kBehind);
    }
}

CM_TEST(variant, reports_null_bad_index_and_out_of_range_pointers) {
    for (const int ptr : {4, 8}) {
        Packfile pf(ptr);
        pf.variant(1, 0);
        auto fields = parse_fields(pf);
        check_layout(pf, fields);
        CHECK_EQ(fields[0]->valueString, "index=1 (null)");
        CHECK(fields[0]->children.empty());

        pf.variant(2, pf.to(pf.ahead));
        fields = parse_fields(pf);
        check_layout(pf, fields);
        CHECK_EQ(fields[0]->valueString, "index=2 (no such alternative)");
        CHECK(fields[0]->children.empty());

        // Past the end, and before the start of the file.
        for (const int64_t rel : {pf.to(pf.bytes.size()), pf.to(0) - 1}) {
            pf.variant(0, rel);
            fields = parse_fields(pf);
            check_layout(pf, fields);
            CHECK_EQ(fields[0]->valueString, "index=0 (ptr OOB)");
            CHECK(fields[0]->children.empty());
        }
    }

    Packfile pf(8);
    for (const int64_t rel : {std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()}) {
        pf.variant(0, rel);
        const auto fields = parse_fields(pf);
        check_layout(pf, fields);
        CHECK_EQ(fields[0]->valueString, "index=0 (ptr OOB)");
    }
}

CM_TEST(variant, tolerates_missing_or_malformed_alternatives) {
    Packfile pf(8);
    pf.variant(0, pf.to(Packfile::kBehindAt));
    for (const Json& alternatives : {Json(), Json::object({{"0", "Behind"}}), Json("Behind"),
                                     Json::array({42})}) {
        const auto fields = parse_fields(pf, make_template(alternatives));
        check_layout(pf, fields);
        CHECK_EQ(fields[0]->valueString, "index=0 (no such alternative)");
        CHECK(fields[0]->children.empty());
    }
}

CM_TEST(variant, a_truncated_field_reads_nothing_and_keeps_its_width) {
    for (const int ptr : {4, 8}) {
        Packfile pf(ptr);
        pf.variant(1, pf.to(pf.ahead));
        pf.bytes.resize(pf.after - 1);  // one byte short of the whole field
        // Keep the PF envelope valid so this tests a truncated schema field,
        // not rejection of an invalid outer chunk extent.
        pf.put(Packfile::kChunk + 4, pf.bytes.size() - Packfile::kChunk - 8, 4);
        const auto fields = parse_fields(pf);
        CHECK_EQ(fields[0]->valueString, "(truncated)");
        CHECK_EQ(fields[0]->size, static_cast<size_t>(4 + ptr));
        CHECK(fields[0]->children.empty());
        CHECK_EQ(fields[1]->offset, pf.after);
    }
}

CM_TEST(variant, rejects_a_chunk_whose_declared_end_is_past_eof) {
    Packfile pf(4);
    pf.bytes.pop_back(); // leave the original declared chunk extent intact
    BinaryParser parser;
    ParsedNodePtr root;
    std::string error;
    CHECK(parser.parse(pf.bytes, make_template(), root, error));
    CHECK(root != nullptr);
    CHECK_EQ(root->children.size(), 1u); // only the valid PF header
    CHECK_FALSE(error.empty());
}

/// @file
/// @brief Tests for packfile header/chunk traversal and self-relative pointers.
///
/// The fixtures here are synthesised rather than copied out of Gw2.dat: the
/// interesting cases (a 64-bit-pointer file, a truncated array, a null string
/// pointer) are hard to find in real data and trivial to write by hand.

#include "test_framework.h"
#include "npc_fixture.h"

#include "castlemist/core/content_pack.h"
#include "castlemist/core/packfile.h"
#include "castlemist/native/packfile_wire.hpp"

#include <cstring>

using namespace castlemist::core;

namespace {

/// Little-endian appenders for building fixtures.
void put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8));
}
void put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i)));
}
void put64(std::vector<uint8_t>& v, uint64_t x) {
    for (int i = 0; i < 8; ++i) v.push_back(uint8_t(x >> (8 * i)));
}
void put4cc(std::vector<uint8_t>& v, const char* s) {
    for (int i = 0; i < 4; ++i) v.push_back(uint8_t(s[i]));
}

/// @brief Build a packfile with the given container and chunks.
/// @param wide64 Sets pfVersion bit 2, i.e. 8-byte self-relative pointers.
std::vector<uint8_t> make_packfile(const char* container, bool wide64,
                                   const std::vector<std::pair<const char*, std::vector<uint8_t>>>& chunks) {
    std::vector<uint8_t> f;
    f.push_back('P'); f.push_back('F');
    // pfVersion: the 4 bit selects 64-bit self-relative pointers. Shipped values
    // are 5 (64-bit, e.g. cntc/AMSP) and 1 (32-bit, e.g. ABIX).
    put16(f, wide64 ? 0x0005 : 0x0001);
    put16(f, 0);                        // reserved
    put16(f, 12);                       // headerSize -> first chunk
    put4cc(f, container);

    for (const auto& [name, payload] : chunks) {
        put4cc(f, name);
        // `size` covers everything after the (name,size) pair, i.e. the
        // remaining 8 header bytes plus the payload.
        put32(f, uint32_t(8 + payload.size()));
        put16(f, 3);                    // chunk struct version
        put16(f, 16);                   // chunk headerSize
        put32(f, 0);                    // descriptorOffset
        f.insert(f.end(), payload.begin(), payload.end());
    }
    return f;
}

} // namespace

CM_TEST(packfile, mastery_uses_point_id_and_cross_pack_region_icon) {
    namespace f = npc_fixture;
    constexpr unsigned data=224;
    auto object = [](unsigned type) {
        f::Blob b(data+160);
        f::arr(b,4+3*12,1,160,8);
        f::le(b,160,type);
        f::le(b,data+16,type);
        f::arr(b,4+10*12,160,data,8);
        return b;
    };
    auto root=object(76), region=object(74);
    f::arr(root,4+2*12,1,136,8);
    f::ptr(root,136,144,8); f::ref(root,144,5678);
    f::le(root,data+40,91234);
    f::arr(root,4+5*12,1,180,8);
    f::le(root,180,48); f::le(root,184,1); // region at offset zero, second pack
    f::le(region,data+40,555); // previously unknown expansion
    f::arr(region,4+6*12,1,180,8); f::le(region,180,64);
    auto read = [&] {
        return read_map_catalog([&](uint32_t file) {
            if (file==content_root_file_id) return f::pack("cntc","Main",3,8,root);
            if (file==content_root_file_id+1) return f::pack("cntc","Main",3,8,region);
            return f::Blob{};
        });
    };
    auto catalog=read();
    CHECK_EQ(catalog.insights.size(),size_t(1));
    CHECK_EQ(catalog.insights.front().first,91234u);
    CHECK_EQ(catalog.insights.front().second,5678u);
    f::le(region,180,72); // an integer at +64 is not sufficient
    CHECK(read().insights.empty());
    f::le(region,180,64);
    f::le(root,180,56); // require the point's region fixup
    CHECK(read().insights.empty());
}

CM_TEST(packfile, explorer_follows_typed_fixups_and_preserves_unresolved_collectibles) {
    namespace f = npc_fixture;
    constexpr uint32_t data = 440;
    auto pack = [&](std::vector<std::pair<uint32_t,uint32_t>> records, uint32_t size) {
        f::Blob b(data+size);
        f::arr(b,4+3*12,uint32_t(records.size()),168,8);
        for (size_t i=0; i<records.size(); ++i) {
            auto [offset,type] = records[i];
            f::le(b,168+i*16,type);
            f::le(b,172+i*16,offset);
            f::le(b,data+offset+16,type);
            f::le(b,data+offset+40,10+i);
        }
        f::arr(b,4+10*12,size,data,8);
        return b;
    };
    auto root = pack({{0,302},{128,48},{256,410},{432,183},{600,298},{800,35},{960,183}},1120);
    f::arr(root,4+2*12,2,136,8);
    f::ptr(root,136,152,8); f::ref(root,152,700);
    f::ptr(root,144,156,8); f::ref(root,156,701);
    const uint32_t links[][2] = {
        {48,600},{600+160,0},{128+72,800},{256+112,256+144},
        {256+144,432},{256+152,960},{256+160,432}
    };
    f::arr(root,4+4*12,std::size(links),288,8);
    for (size_t i=0; i<std::size(links); ++i) {
        f::le(root,288+4*i,links[i][0]);
        f::le(root,data+links[i][0],links[i][1]);
    }
    f::arr(root,4+5*12,1,328,8);
    f::le(root,328,128+48); f::le(root,332,1); // species at offset zero in pack 1
    f::arr(root,4+6*12,3,344,8);
    f::le(root,344,64); f::le(root,348,432+120); f::le(root,352,960+120);
    f::le(root,data+64,1);
    f::le(root,data+960+120,1);
    f::le(root,data+800+128,999);
    f::le(root,data+256+72,4);
    f::le(root,data+256+120,3);
    auto second = pack({{0,67}},416);
    f::arr(second,4+6*12,1,344,8);
    f::le(second,344,240);
    auto read = [&] {
        return read_explorer_catalog([&](uint32_t file) {
            if (file==content_root_file_id) return f::pack("cntc","Main",3,8,root);
            if (file==content_root_file_id+1) return f::pack("cntc","Main",3,8,second);
            return f::Blob{};
        });
    };
    auto result = read();
    CHECK_EQ(result.missing_packs,30u);
    CHECK_EQ(result.items.size(),size_t(3));
    CHECK_EQ(result.items[0].family,10u);
    CHECK_EQ(result.items[0].models.at(0),701u);
    CHECK_EQ(result.items[1].name_text_id,999u);
    CHECK_EQ(result.items[1].models.at(0),700u);
    CHECK_EQ(result.items[2].family,4u);
    CHECK(result.items[2].models==std::vector<uint32_t>({700,701}));

    f::le(root,332,0); // points to a skin, not a species
    f::le(root,data+256+120,5); // spills into the next object
    f::le(root,data+64,2); // out-of-range slot
    result = read();
    CHECK_EQ(result.items.size(),size_t(3));
    for (const auto& item : result.items) CHECK(item.models.empty());
}
CM_TEST(packfile, wiki_resolves_cross_pack_links_and_ignores_internal_arrays) {
    namespace f = npc_fixture;
    constexpr unsigned data = 224;
    auto make = [](uint32_t type) {
        f::Blob b(data + 160);
        f::arr(b,4+3*12,1,160,8);
        f::le(b,160,type);
        f::le(b,data+16,type);
        f::arr(b,4+10*12,160,data,8);
        return b;
    };
    auto root = make(35), second = make(66);
    f::arr(root,4+2*12,1,136,8);
    f::ptr(root,136,144,8); f::ref(root,144,5678);
    f::arr(root,4+6*12,1,176,8); f::le(root,176,64); // shared icon slot zero
    f::arr(root,4+4*12,1,180,8); f::le(root,180,48); f::le(root,data+48,144);
    f::arr(root,4+5*12,2,184,8);
    f::le(root,184,72); f::le(root,188,1); // skin at offset zero
    f::le(root,192,80); f::le(root,196,1); f::le(root,data+80,4); // inside skin, not a link
    f::le(root,data+128,1234); f::le(root,data+132,567);
    f::arr(second,4+6*12,1,176,8); f::le(second,176,112);
    f::le(second,data+112,9999); // invalid file slot is not a text ID
    auto rows = read_wiki_content([&](uint32_t file) {
        if (file == content_root_file_id) return f::pack("cntc","Main",3,8,root);
        if (file == content_root_file_id+1) return f::pack("cntc","Main",3,8,second);
        return f::Blob{};
    });
    CHECK_EQ(rows.size(),size_t(2));
    CHECK_EQ(rows[0].name,1234u);
    CHECK_EQ(rows[0].description,567u);
    CHECK_EQ(rows[0].icon,5678u);
    CHECK_EQ(rows[0].files.at(0),5678u);
    CHECK_EQ(rows[0].links.size(),size_t(1));
    CHECK_EQ(rows[0].links.at(0),rows[1].key);
    CHECK_EQ(rows[1].description,0u);
}

CM_TEST(packfile, content_name_ids_are_type_specific_and_bounded_by_each_record) {
    // Four records, each containing one file fixup. Index zero is valid.
    constexpr uint32_t data = 216;
    std::vector<uint8_t> main(data + 4 * 112);
    auto write = [&](size_t p, uint32_t v) { std::memcpy(main.data() + p, &v, 4); };
    auto array = [&](size_t field, uint32_t count, uint32_t start) {
        size_t p = 4 + field * 12;
        write(p, count);
        write(p + 4, start - (p + 4));
    };
    array(3, 4, 136);
    array(6, 4, 200);
    array(10, 4 * 112, data);
    const uint32_t types[] = {66, 64, 35, 999};
    for (size_t i = 0; i < 4; ++i) {
        uint32_t offset = i * 112;
        write(136 + i * 16, types[i]);
        write(140 + i * 16, offset);
        write(200 + i * 4, offset + 48);
        write(data + offset + 16, types[i]);
        write(data + offset + 52, 700);
        write(data + offset + 104, 800);
    }
    auto result = read_content_pack(make_packfile("cntc", true, {{"Main", main}}));
    CHECK_EQ(result.records.size(), size_t{4});
    CHECK_EQ(result.records[0].name_text_id, 800u);
    CHECK_EQ(result.records[1].name_text_id, 700u);
    CHECK_EQ(result.records[2].name_text_id, 0u); // item +128 would read the next type
    CHECK_EQ(result.records[3].name_text_id, 0u);
    CHECK(result.records[0].model_index == 0u);
    CHECK(!result.records[0].icon_index); // +88 contains zero but has no file fixup
    CHECK(!result.records[1].model_index);
    CHECK(!result.records[2].icon_index);
    CHECK(!result.records[3].model_index);
}

CM_TEST(packfile, content_fields_require_matching_types_and_in_record_fixups) {
    // The same +64 slot means an icon, a model or neither depending on type.
    constexpr uint32_t data = 220, stride = 160;
    std::vector<uint8_t> main(data + 4 * stride);
    auto write = [&](size_t p, uint32_t v) { std::memcpy(main.data() + p, &v, 4); };
    auto array = [&](size_t i, uint32_t count, uint32_t start) {
        write(4 + i * 12, count);
        write(8 + i * 12, start - (8 + i * 12));
    };
    array(3, 4, 136);
    array(6, 5, 200);
    array(10, 4 * stride, data);
    const uint32_t types[] = {35, 30, 38, 30};
    for (uint32_t i = 0; i < 4; ++i) {
        write(136 + i * 16, types[i]);
        write(140 + i * 16, stride * i);
        write(200 + i * 4, stride * i + 64);
        write(data + stride * i + 16, i == 3 ? 35 : types[i]);
        write(data + stride * i + 64, i);
        write(data + stride * i + 128, 99);
        write(data + stride * i + 144, 77);
    }
    write(216, stride + 152); // unsorted decoration icon
    write(data + stride + 152, 9);
    auto result = read_content_pack(make_packfile("cntc", true, {{"Main", main}}));
    CHECK_EQ(result.records.size(), size_t{4});
    const auto& r = result.records;
    CHECK(r[0].icon_index == 0u && !r[0].model_index);
    CHECK(r[1].model_index == 1u && r[1].icon_index == 9u);
    CHECK_EQ(r[1].name_text_id, 77u);
    CHECK(!r[2].model_index && !r[2].icon_index);
    CHECK_EQ(r[2].name_text_id, 99u);
    CHECK(!r[3].model_index && !r[3].icon_index && !r[3].name_text_id);
    CHECK(r[3].file_indices == std::vector<uint32_t>{3});

    write(216, 2 * stride - 2); // would straddle two objects
    result = read_content_pack(make_packfile("cntc", true, {{"Main", main}}));
    CHECK(!result.records[1].icon_index);
    CHECK_EQ(result.records[1].file_indices.size(), size_t{1});
    CHECK(!read_content_pack(make_packfile("cntc", false, {{"Main", main}})).valid);
}

CM_TEST(packfile, content_keeps_name_only_records_and_rejects_file_slots_as_text) {
    std::vector<uint8_t> main(156 + 48);
    auto write = [&](size_t p, uint32_t v) { std::memcpy(main.data() + p, &v, 4); };
    write(40, 1); write(44, 136 - 44);
    write(124, 48); write(128, 156 - 128);
    write(136, 73); write(156 + 16, 73);
    write(156 + 44, 314);
    auto result = read_content_pack(make_packfile("cntc", true, {{"Main", main}}));
    CHECK_EQ(result.records.size(), size_t{1});
    CHECK_EQ(result.records.front().name_text_id, 314u);
    CHECK(result.records.front().file_indices.empty());
    write(76, 1); write(80, 152 - 80); write(152, 44);
    result = read_content_pack(make_packfile("cntc", true, {{"Main", main}}));
    CHECK_EQ(result.records.front().name_text_id, 0u);
    CHECK_EQ(result.records.front().file_indices.front(), 314u);

    write(136, 146); write(156 + 16, 146);
    write(152, 40); write(156 + 40, 27);
    result = read_content_pack(make_packfile("cntc", true, {{"Main", main}}));
    CHECK(result.records.front().model_index == 27u);
    CHECK_EQ(result.records.front().data_id, 0u);
}

CM_TEST(packfile, rejects_non_packfiles) {
    std::vector<uint8_t> junk{'M', 'Z', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    CHECK_FALSE(is_packfile(junk));
    PackfileHeader h;
    CHECK_FALSE(read_header(junk, h));
    CHECK(chunks(junk).empty());

    std::vector<uint8_t> too_short{'P', 'F'};
    CHECK_FALSE(is_packfile(too_short));
}

CM_TEST(packfile, reads_the_header_and_container) {
    auto f = make_packfile("ASND", false, {{"ASND", std::vector<uint8_t>(32, 0)}});
    PackfileHeader h;
    CHECK(read_header(f, h));
    CHECK_EQ(std::string(h.container), std::string("ASND"));
    CHECK_EQ(h.header_size, uint16_t{12});
    CHECK_EQ(h.pointer_size, 4);

    CHECK(is_packfile(f, "ASND"));
    CHECK_FALSE(is_packfile(f, "MODL"));
}

// pfVersion bit 2 is the only signal for pointer width. Reading a 64-bit blob
// as 32-bit yields zero-length arrays instead of an error, which is how the
// granny animation parser silently produced 0.0s clips before it was fixed.
CM_TEST(packfile, pointer_width_comes_from_the_version_word) {
    auto narrow = make_packfile("MODL", false, {{"GEOM", std::vector<uint8_t>(16, 0)}});
    auto wide   = make_packfile("MODL", true,  {{"GEOM", std::vector<uint8_t>(16, 0)}});

    PackfileHeader h;
    CHECK(read_header(narrow, h));
    CHECK_EQ(h.pointer_size, 4);
    CHECK(read_header(wide, h));
    CHECK_EQ(h.pointer_size, 8);

    PackfileReader r;
    size_t root = 0;
    CHECK(open_chunk(wide, "GEOM", r, root));
    CHECK_EQ(r.pointer_size(), 8);
    CHECK_EQ(r.array_ptr_size(), size_t{12});
}

CM_TEST(packfile, walks_every_chunk_in_order) {
    auto f = make_packfile("cntc", true, {
        {"Main", std::vector<uint8_t>(24, 0xAA)},
        {"BIDX", std::vector<uint8_t>(8, 0xBB)},
    });

    auto cs = chunks(f);
    CHECK_EQ(cs.size(), size_t{2});
    CHECK_EQ(std::string(cs[0].name), std::string("Main"));
    CHECK_EQ(std::string(cs[1].name), std::string("BIDX"));
    CHECK_EQ(cs[0].root, size_t{12 + 16});
    CHECK_EQ(cs[1].offset, size_t{12 + 16 + 24});

    CHECK(has_chunk(f, "BIDX"));
    CHECK_FALSE(has_chunk(f, "GEOM"));
}

// A zero-size chunk would make the walk step backwards forever.
CM_TEST(packfile, stops_on_a_corrupt_chunk_size) {
    auto f = make_packfile("cscn", false, {{"CSCN", std::vector<uint8_t>(16, 0)}});
    f[12 + 4] = 0; f[12 + 5] = 0; f[12 + 6] = 0; f[12 + 7] = 0; // size := 0
    auto cs = chunks(f);
    CHECK(cs.empty());                // never expose the malformed chunk
}

CM_TEST(packfile, open_chunk_reports_a_missing_chunk) {
    auto f = make_packfile("prlt", false, {{"mfst", std::vector<uint8_t>(8, 0)}});
    PackfileReader r;
    size_t root = 0;
    CHECK_FALSE(open_chunk(f, "GEOM", r, root));
    CHECK(open_chunk(f, "mfst", r, root));
}

// array_ptr = {u32 count, ptr rel}, and `rel` is relative to *itself*
// (field + 4), not to the chunk or to the start of the array_ptr.
CM_TEST(packfile, array_ptr_is_relative_to_the_pointer_field) {
    std::vector<uint8_t> payload;
    put32(payload, 3);       // count            @ root
    put64(payload, 16);      // rel: 16 bytes on from this field
    put32(payload, 0);       // padding the pointer skips over
    put32(payload, 0);
    put32(payload, 0xCAFE);  // element 0        @ root + 4 + 16

    auto f = make_packfile("test", true, {{"Main", payload}});
    PackfileReader r;
    size_t root = 0;
    CHECK(open_chunk(f, "Main", r, root));

    size_t first = 0;
    CHECK_EQ(r.array(root, first), 3u);
    CHECK_EQ(first, root + 4 + 16);
    CHECK_EQ(r.u32(first), 0xCAFEu);
}

CM_TEST(packfile, null_pointers_yield_empty_results) {
    std::vector<uint8_t> payload;
    put64(payload, 0);   // null wchar_ptr
    put64(payload, 0);   // null fileref

    auto f = make_packfile("test", true, {{"Main", payload}});
    PackfileReader r;
    size_t root = 0;
    CHECK(open_chunk(f, "Main", r, root));

    CHECK_EQ(r.deref(root), size_t{0});
    CHECK(r.wstring(root).empty());
    CHECK_EQ(r.fileref(root + 8), 0u);
}

CM_TEST(packfile, reads_a_utf16_string_through_a_pointer) {
    std::vector<uint8_t> payload;
    put64(payload, 8);                       // pointer to +8 from itself
    const wchar_t kText[] = L"Fractal";
    for (wchar_t c : std::wstring(kText)) put16(payload, uint16_t(c));
    put16(payload, 0);                       // NUL terminator

    auto f = make_packfile("test", true, {{"Main", payload}});
    PackfileReader r;
    size_t root = 0;
    CHECK(open_chunk(f, "Main", r, root));
    CHECK_EQ(r.wstring(root), std::wstring(L"Fractal"));
}

// An unterminated string must be cut off by max_chars, not run to the end of
// an 8 MB entry.
CM_TEST(packfile, string_reads_respect_max_chars) {
    std::vector<uint8_t> payload;
    put64(payload, 8);
    for (int i = 0; i < 100; ++i) put16(payload, uint16_t(L'x'));  // no NUL

    auto f = make_packfile("test", true, {{"Main", payload}});
    PackfileReader r;
    size_t root = 0;
    CHECK(open_chunk(f, "Main", r, root));
    CHECK_EQ(r.wstring(root, 10).size(), size_t{10});
}

CM_TEST(packfile, fileref_resolves_the_two_half_encoding) {
    std::vector<uint8_t> payload;
    put64(payload, 8);       // pointer to the {lo,hi} pair
    put16(payload, 0x0200);  // lo
    put16(payload, 0x0101);  // hi

    auto f = make_packfile("test", true, {{"Main", payload}});
    PackfileReader r;
    size_t root = 0;
    CHECK(open_chunk(f, "Main", r, root));
    CHECK_EQ(r.fileref(root), decode_fileref(0x0200, 0x0101));
}

CM_TEST(packfile, chunk_listing_names_every_chunk) {
    auto f = make_packfile("cscn", false, {
        {"CSCN", std::vector<uint8_t>(8, 0)},
        {"TEXT", std::vector<uint8_t>(4, 0)},
    });
    std::wstring s = chunk_listing(f);
    CHECK(s.find(L"CSCN") != std::wstring::npos);
    CHECK(s.find(L"TEXT") != std::wstring::npos);
    CHECK(s.find(L"v3") != std::wstring::npos);
}

CM_TEST(packfile, language_names_cover_the_game_languages) {
    CHECK_EQ(std::wstring(language_name(0)), std::wstring(L"English"));
    CHECK_EQ(std::wstring(language_name(5)), std::wstring(L"Chinese"));
    CHECK_EQ(std::wstring(language_name(99)), std::wstring(L"?"));
}

CM_TEST(packfile, variable_header_sizes_and_empty_chunks) {
    auto f = make_packfile("test", false, {});
    // Extended outer header: first chunk starts at +16, not +12.
    f[6] = 16;
    put32(f, 0x12345678);
    auto add = [&](const char* tag, uint16_t header, uint32_t payload) {
        put4cc(f, tag); put32(f, header - 8 + payload);
        put16(f, 7); put16(f, header);
        if (header >= 16) put32(f, 0x11223344);
        if (header > 16) f.insert(f.end(), header - 16, 0);
        f.insert(f.end(), payload, 0xAB);
    };
    add("ZERO", 12, 0);
    add("SHRT", 12, 4);
    add("LONG", 20, 8);
    auto cs = chunks(f);
    CHECK_EQ(cs.size(), size_t{2});
    CHECK_EQ(cs[0].offset, size_t{28});
    CHECK_EQ(cs[0].root, size_t{40});
    CHECK_EQ(cs[0].header_size, 12u);
    CHECK_EQ(cs[0].payload_size(), size_t{4});
    CHECK_FALSE(cs[0].has_descriptor_field);
    CHECK_EQ(cs[1].root, size_t{64});
    CHECK_EQ(cs[1].end, f.size());
    CHECK_EQ(cs[1].descriptor_offset, 0x11223344u);
    CHECK(cs[1].has_descriptor_field);
    CHECK_FALSE(has_chunk(f, "ZERO"));
    CHECK(chunks(f, 1).empty());
}

CM_TEST(packfile, rejects_truncated_chunks_and_invalid_header_offsets) {
    auto f = make_packfile("test", false, {{"Main", {1,2,3,4}}});
    auto bad = f; bad[6] = 11;
    PackfileHeader h;
    CHECK_FALSE(read_header(bad, h));
    bad = f; bad[6] = 255;
    CHECK_FALSE(read_header(bad, h));
    bad = f; bad[22] = 13; // incomplete descriptor word
    CHECK(chunks(bad).empty());
    bad = f; bad[22] = 24; // header beyond declared chunk end
    CHECK(chunks(bad).empty());
    bad = f; bad.pop_back();
    CHECK(chunks(bad).empty());
    bad = f; bad.resize(23);
    CHECK(chunks(bad).empty());
    PackfileReader r; size_t root = 0;
    CHECK_FALSE(open_chunk(bad, "Main", r, root));
}

CM_TEST(packfile, rejects_null_truncated_and_overflowing_array_pointers) {
    std::vector<uint8_t> payload;
    put32(payload, 2); put64(payload, 0);
    put32(payload, 2); put64(payload, UINT64_C(0x8000000000000000));
    put32(payload, 2); put64(payload, UINT64_C(0x7fffffffffffffff));
    put32(payload, 2); // incomplete pointer
    auto f = make_packfile("test", true, {{"Main", payload}});
    PackfileReader r; size_t root = 0;
    CHECK(open_chunk(f, "Main", r, root));
    for (size_t offset = 0; offset < payload.size(); offset += 12) {
        size_t first = 999;
        CHECK_EQ(r.array(root + offset, first), 0u);
        CHECK_EQ(first, size_t{0});
    }
}

CM_TEST(packfile, textual_fourcc_and_standalone_chunk_detection) {
    using namespace castlemist::pfwire;
    auto f = make_packfile("mapc", false, {{"trn", {1,2,3,4}}});
    CHECK(tag_name(f, 12) == "trn");
    CHECK(tag_name(f, 8) == "mapc");
    CHECK(tag_name(f, f.size()).empty());
    auto anim = make_packfile("MODL", false, {{"GEOM", {}}, {"ANIM", {1,2,3,4}}, {"ZERO", {}}});
    CHECK(is_single_payload_chunk(anim, 0x4D494E41));
    anim.push_back(0); // malformed trailing data
    CHECK_FALSE(is_single_payload_chunk(anim, 0x4D494E41));
    auto model = make_packfile("MODL", false, {{"ANIM", {1}}, {"GEOM", {2}}});
    CHECK_FALSE(is_single_payload_chunk(model, 0x4D494E41));
}

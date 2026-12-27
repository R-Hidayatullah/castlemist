/// @file
/// @brief Synthetic standalone assets, including corrupt pointers and sizes.
#include "test_framework.h"
#include "asset_layout.h"
#include "castlemist/native/BinaryParser.h"
#include <nlohmann/json.hpp>
#include "castlemist/core/asset_type.h"
#include "castlemist/core/web_asset.h"
#include "castlemist/extract/entry_extractor.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <cstdlib>
#include <fstream>

namespace {
using Data = std::vector<uint8_t>;
using namespace castlemist::core;
void put(Data& d, size_t pos, uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) d.at(pos + i) = uint8_t(n >> (8 * i));
}

Data pack(const char* container, const char* chunk, unsigned version, size_t bytes) {
    Data d{'P','F',1,0,0,0,12,0};
    d.insert(d.end(), container, container + 4);
    d.insert(d.end(), chunk, chunk + 4);
    d.resize(28 + bytes);
    put(d, 16, uint32_t(bytes + 8));
    d[20] = uint8_t(version);
    d[22] = 16;
    return d;
}
} // namespace

CM_TEST(asset_type, portal_starts_keep_zero_tokens_and_resolve_filenames) {
    auto d = pack("prlt", "mfst", 2, 96);
    put(d, 28, 1); put(d, 32, 4);   // map at 36
    put(d, 60, 1); put(d, 64, 4);   // start at 68
    put(d, 72, 1); put(d, 76, 20);  // model at 96
    put(d, 96, 20);
    put(d, 116, 0x01000110);
    ExtractedEntry e;
    e.decompressed = d;
    CHECK(castlemist::extract::preview_asset_pack(e, nullptr));
    CHECK(e.kind == PreviewKind::Content && e.content_objects.size() == 1);
    const auto& start = e.content_objects.front();
    CHECK(start.type == 1 && start.id == 1 && start.data_id == 0);
    CHECK(start.assets == std::vector<uint32_t>{17});
    CHECK(e.content_asset_ids == start.assets);
    CHECK(e.text_preview.find(L"Start 0") != std::wstring::npos);
    put(d, 96, 1000);
    ExtractedEntry bad;
    bad.decompressed = d;
    CHECK(castlemist::extract::preview_asset_pack(bad, nullptr));
    CHECK(bad.kind == PreviewKind::Text && bad.content_objects.empty());
}

CM_TEST(asset_type, portal_text_limit_preserves_later_starts) {
    constexpr uint32_t exits = 16000, offset = 36 * exits;
    auto d = pack("prlt", "mfst", 2, 96 + offset);
    put(d, 28, 1); put(d, 32, 4);
    put(d, 52, exits); put(d, 56, 12);
    put(d, 60, 1); put(d, 64, 4 + offset);
    put(d, 72 + offset, 1); put(d, 76 + offset, 20);
    put(d, 96 + offset, 20); put(d, 116 + offset, 0x01000110);
    ExtractedEntry e;
    e.decompressed = std::move(d);
    CHECK(castlemist::extract::preview_asset_pack(e, nullptr));
    CHECK(e.text_preview.find(L"listing abbreviated") != std::wstring::npos);
    CHECK(e.kind == PreviewKind::Content && e.content_objects.size() == 1);
    CHECK(e.content_objects.front().assets == std::vector<uint32_t>{17});
}

CM_TEST(asset_type, signatures_and_export_names) {
    CHECK(asset_type({}) == "empty");
    CHECK(asset_type(Data{0, 1, 2}) == "binary");
    CHECK(asset_type(Data{'o', 'k'}) == "text");
    CHECK(asset_type(Data{0xff, 0xfb, 0x90, 0x00}) == "mp3");
    CHECK(asset_type(Data{0xff, 0xfb, 0x0c, 0x00}) == "binary");
    CHECK(asset_type(Data{'O', 'g', 'g', 'S'}) == "ogg");
    CHECK(asset_type(Data{'R','I','F','F',0,0,0,0,'W','E','B','P'}) == "webp");
    CHECK(asset_type(Data{'R','I','F','F',0,0,0,0,'W','A','V','E'}) == "wav");
    CHECK(asset_type(Data{'R','I','F','F'}) == "riff");
    CHECK(asset_extension(Data{'K','B','2','i'}) == "bk2");
    CHECK(asset_extension(Data{'C','T','E','U'}) == "cteu");
    CHECK(asset_extension(pack("hvkC", "havk", 16, 0)) == "hvkc");
    CHECK(asset_extension(pack("ARMF", "MFST", 6, 44)) == "mfst");
    CHECK(asset_extension(pack("ARMF", "ARMF", 1, 20)) == "armf");
    CHECK(asset_extension(pack("prlt", "mfst", 2, 8)) == "prlt");
    CHECK(asset_extension(pack("txtv", "txtv", 0, 0)) == "txtvoice");
    CHECK(asset_extension(pack("txtV", "vari", 0, 0)) == "txtv");
    CHECK(asset_extension(pack("../?", "main", 0, 0)) == "pf");
    Data pe(88);
    pe[0] = 'M'; pe[1] = 'Z';
    put(pe, 60, 64);
    CHECK(asset_type(pe) == "binary");
    pe[64] = 'P'; pe[65] = 'E';
    CHECK(asset_type(pe) == "exe");
    pe[87] = 0x20;
    CHECK(asset_type(pe) == "dll");
    CHECK(asset_extension(pe) == "bin");
    put(pe, 60, 0xffffffff);
    CHECK(asset_type(pe) == "binary");
}

CM_TEST(asset_type, classifies_text_and_rejects_invalid_utf8) {
    auto type = [](std::string s) { return asset_type(Data(s.begin(), s.end())); };
    CHECK(type("\xef\xbb\xbf <!DOCTYPE HTML>") == "html");
    CHECK(type("YUI.add('abc',function(){})") == "js");
    CHECK(type("/* rules */ .view { margin: 1px; }") == "css");
    CHECK(type("  {\"a\":2}") == "json");
    CHECK(type("<?xml version=\"1.0\"?>") == "xml");
    CHECK(type("<svg width=\"4\">") == "svg");
    CHECK(type("caf\xc3\xa9") == "text");
    CHECK(type("caf\xc3") == "binary");
    CHECK(type(std::string(4095, 'a') + "\xc3\xa9") == "text");
}

CM_TEST(web_asset, pack_resource_sizes_and_alias_bounds) {
    Data d{5,0,0,0,1,0,0,0,1,0,1,0, 10,0,28,0,0,0, 0,0,31,0,0,0, 11,0,0,0, 'a','b','c'};
    CHECK(asset_type(d) == "pak");
    auto entry = extract_loose_file(d, "");
    CHECK(entry.kind == PreviewKind::Text);
    CHECK(entry.text_preview.find(L"10\t28\t3") != std::wstring::npos);
    CHECK(entry.text_preview.find(L"11\talias of 10") != std::wstring::npos);
    d[26] = 1;
    CHECK(inspect_web_asset(d) == nullptr);
    d[26] = 0;
    d[20] = 27;
    CHECK(inspect_web_asset(d) == nullptr);
    d[20] = 32;
    CHECK(inspect_web_asset(d) == nullptr);
    Data v4{4,0,0,0,1,0,0,0,0, 2,0,21,0,0,0, 0,0,22,0,0,0, 1};
    CHECK(asset_type(v4) == "pak");
}

CM_TEST(web_asset, icu_names_and_v8_version) {
    Data icu(44);
    icu[0] = 24; icu[2] = 0xda; icu[3] = 0x27; icu[4] = 20;
    std::copy_n("CmnD", 4, icu.begin() + 12);
    put(icu, 24, 1); put(icu, 28, 12); put(icu, 32, 16);
    std::copy_n("abc", 3, icu.begin() + 36);
    CHECK(asset_type(icu) == "icu");
    CHECK(extract_loose_file(icu, "").text_preview.find(L"4\tabc") != std::wstring::npos);
    icu[39] = 'z';
    CHECK(inspect_web_asset(icu) == nullptr);
    put(icu, 28, 0xffffffff);
    CHECK(inspect_web_asset(icu) == nullptr);
    Data v8(76);
    put(v8, 0, 2);
    std::copy_n("10.3.174.18", 11, v8.begin() + 12);
    CHECK(asset_type(v8) == "v8");
    CHECK(extract_loose_file(v8, "").text_preview.find(L"10.3.174.18") != std::wstring::npos);
    v8[15] = '.';
    CHECK(inspect_web_asset(v8) == nullptr);
}

CM_TEST(web_asset, eot_names_and_truncation) {
    Data font(80);
    put(font, 4, 4); put(font, 8, 0x20002); put(font, 12, 4);
    font[34] = 'L'; font[35] = 'P';
    for (auto name : {"Family", "Bold", "2", "Family Bold"}) {
        font.insert(font.end(), {0,0,uint8_t(2 * std::strlen(name)),0});
        for (const char* p = name; *p; ++p) font.insert(font.end(), {uint8_t(*p),0});
    }
    font.resize(font.size() + 4);
    put(font, 0, uint32_t(font.size()));
    CHECK(asset_type(font) == "eot");
    auto text = extract_loose_file(font, "").text_preview;
    CHECK(text.find(L"Family Bold") != std::wstring::npos);
    CHECK(text.find(L"MicroType Express") != std::wstring::npos);
    font[82] = 255;
    CHECK(inspect_web_asset(font) == nullptr);
}

CM_TEST(asset_pack, collision_triangle_and_invalid_indices) {
    auto d = pack("hvkC","havk",16, 32 + 8*8 + 32 + 6 + 36);
    put(d, 60, 1); put(d, 64, 124 - 64);
    put(d, 124, 3); put(d, 128, 156 - 128);
    put(d, 132, 3); put(d, 136, 162 - 136);
    d[158] = 1; d[160] = 2;
    put(d, 174, std::bit_cast<uint32_t>(1.f));
    put(d, 194, std::bit_cast<uint32_t>(2.f));
    auto e = extract_loose_file(d, "");
    CHECK(e.kind == PreviewKind::Model && e.model);
    CHECK_EQ(e.model->totalTris, 1u);
    CHECK_EQ(e.model->totalVerts, 3u);
    CHECK_EQ(e.model->center[2], -32.f);
    d[160] = 3;
    CHECK(!extract_loose_file(d, "").model);
    put(d, 60, 0xffffffff);
    CHECK(!extract_loose_file(d, "").model);
}

CM_TEST(asset_pack, shadow_clips_last_tile_and_checks_bounds) {
    auto d = pack("mpsd","shad",1, 24 + 24 + 8);
    put(d, 28, 3); put(d, 32, 1); put(d, 36, 2); put(d, 40, 1);
    put(d, 44, 2); put(d, 48, 4);
    put(d, 56, 4); put(d, 60, 16);
    put(d, 68, 4); put(d, 72, 8);
    put(d, 80, std::bit_cast<uint32_t>(0.5f));
    auto e = extract_loose_file(d, "");
    CHECK(e.kind == PreviewKind::Image && e.is_image);
    CHECK_EQ(e.preview_pitch, 12u);
    CHECK(e.preview_pixels == Data({0,0,0,255, 0,0,0,255, 128,128,128,255}));
    put(d, 72, 12);
    CHECK(!extract_loose_file(d, "").is_image);
    put(d, 36, 0);
    CHECK(!extract_loose_file(d, "").is_image);
}

CM_TEST(asset_pack, metadata_checks_declared_chunk_boundary) {
    auto d = pack("mMet", "Main", 0, 11);
    put(d, 28, 1); put(d, 32, 4);
    d[36] = 42; d[38] = 7;
    CHECK(extract_loose_file(d, "").text_preview.find(L"42\t7") != std::wstring::npos);
    --d[16];
    CHECK(extract_loose_file(d, "").text_preview.find(L"malformed") != std::wstring::npos);
    d[20] = 45;
    CHECK(extract_loose_file(d, "").text_preview.find(L"Unsupported") != std::wstring::npos);
}

CM_TEST(asset_pack, template_version_moves_fields_and_changes_stride) {
    auto doc = nlohmann::json::parse(R"({
      "format":"gw2packfile","pointerSize":64,
      "fileTypes":{"mMet":{"Main":{"45":"Updated"}}},
      "chunks":{"Main":{"45":"WrongContainer"}},
      "types":{
        "Updated":{"fields":[{"name":"extra","kind":"struct","type":"Extra"},
          {"name":"maps","kind":"array_ptr","element":{"struct":"NewMap"}}]},
        "Extra":{"fields":[{"name":"pad","kind":"array","element":"word","count":3}]},
        "NewMap":{"fields":[{"name":"mapType","kind":"byte"},{"name":"file","kind":"fileref"},
          {"name":"mapId","kind":"dword"}]}
      }})");
    for (unsigned width : {4u, 8u}) {
        auto d = pack("mMet", "Main", 45, 80);
        d[2] = width == 8 ? 5 : 1;
        d[22] = 20; // extended chunk header
        put(d, 38, 2); put(d, 42, 14);
        d[56] = 7; put(d, 57 + width, 123456);
        d[61 + width] = 3; put(d, 62 + 2 * width, 56789);
        auto preview = [&](const nlohmann::json* tpl) {
            ExtractedEntry entry;
            entry.decompressed = d;
            castlemist::extract::preview_asset_pack(entry, tpl);
            return entry.text_preview;
        };
        CHECK(preview(nullptr).find(L"Unsupported") != std::wstring::npos);
        CHECK(preview(&doc).find(L"123456\t7\r\n56789\t3") != std::wstring::npos);
        BinaryParser parser;
        ParsedNodePtr tree;
        std::string error;
        CHECK(parser.parse(d, doc, tree, error));
        const auto& maps = tree->children.at(1)->children.at(1);
        CHECK(maps->children.at(1)->children.at(2)->valueString == "56789");
        auto broken = doc;
        broken["types"]["Extra"]["fields"][0] = {{"name","cycle"},{"kind","struct"},{"type","Updated"}};
        CHECK(preview(&broken).find(L"Incompatible") != std::wstring::npos);
        d[20] = 46;
        CHECK(preview(&doc).find(L"Unsupported") != std::wstring::npos);
    }
}

CM_TEST(asset_pack, legacy_timing_and_bank_schemas) {
    const auto doc = nlohmann::json::parse(R"({
      "chunks":{"anim":{"0":"Animations"},"ANIM":{"23":"Bank"}},
      "types":{
        "Animations":{"fields":[{"name":"animations","kind":"array_ptr","element":{"struct":"Emote"}}]},
        "Emote":{"fields":[{"name":"token","kind":"qword"},{"name":"timings","kind":"array_ptr","element":{"struct":"Timing"}}]},
        "Timing":{"fields":[{"name":"modelFileId","kind":"fileref"},{"name":"blendInTime","kind":"float"},
          {"name":"blendOutTime","kind":"float"},{"name":"duration","kind":"dword"}]},
        "Bank":{"fields":[{"name":"animations","kind":"ptr_array_ptr","element":{"struct":"Anim"}}]}
      }})");
    ExtractedEntry emote;
    auto& d = emote.decompressed;
    d = pack("emoc", "anim", 0, 40);
    put(d, 28, 1); put(d, 32, 4);
    put(d, 44, 1); put(d, 48, 4);
    put(d, 64, 300);
    CHECK(castlemist::extract::preview_asset_pack(emote, &doc));
    CHECK(emote.text_preview.find(L"duration 300") != std::wstring::npos);
    CHECK(emote.text_preview.find(L"outro") == std::wstring::npos);
    ExtractedEntry bank;
    bank.decompressed = pack("MODL", "ANIM", 23, 12);
    put(bank.decompressed, 28, 1); put(bank.decompressed, 32, 4);
    CHECK(castlemist::extract::preview_asset_pack(bank, &doc));
    CHECK(bank.text_preview.find(L"Animations: 1") != std::wstring::npos);
}

// Exercise the client's historical versions without distributing a dump or
// depending on old game archives. Use empty tables and a single uniform tile.
CM_TEST(asset_pack, client_template_versions) {
    const char* path = std::getenv("GW2_TEST_TEMPLATE");
    std::ifstream in(path && *path ? path : "dumps/packfile/gw2_packfile.json");
    if (!in) SKIP("Set GW2_TEST_TEMPLATE to a generated packfile schema");
    const auto doc = nlohmann::json::parse(in);
    struct Range { const char* container; const char* chunk; unsigned first, last; const wchar_t* label; };
    const Range cases[] = {
        {"hvkC","havk",6,16,L"Meshes: 0"}, {"mpsd","shad",0,1,L"Uniform: 1"},
        {"mMet","Main",0,0,L"0 maps"}, {"cmaC","main",0,1,L"0 records"},
        {"prlt","mfst",0,2,L"0 maps"}, {"emoc","anim",0,3,L"0 emotes"},
        {"anic","seqn",0,0,L"0 sequences"}, {"MODL","ANIM",0,25,L"Animations: 0"}
    };
    for (auto c : cases) {
        for (unsigned v = c.first; v <= c.last; ++v) {
            ExtractedEntry entry;
            auto& d = entry.decompressed;
            d = pack(c.container, c.chunk, v, 256);
            if (std::strcmp(c.container, "mpsd") == 0) {
                for (size_t i = 28; i <= 44; i += 4) put(d, i, 1);
                put(d, 48, 200 - 48);
                put(d, 204, 4); put(d, 208, 4);
            }
            if (std::strcmp(c.container, "MODL") == 0 && v >= 24) put(d, 28, 64);
            CHECK(castlemist::extract::preview_asset_pack(entry, &doc));
            CHECK(entry.text_preview.find(L"(JSON: ") != std::wstring::npos);
            CHECK(entry.text_preview.find(c.label) != std::wstring::npos);
        }
    }
}

CM_TEST(asset_pack, anim_clip_uses_the_inner_blob_as_the_name_base) {
    auto d = pack("MODL", "ANIM", 25, 20 + 28);
    put(d, 32, 28); put(d, 36, 12);
    put(d, 48, 24);
    put(d, 52, std::bit_cast<uint32_t>(2.f));
    put(d, 56, std::bit_cast<uint32_t>(0.125f));
    put(d, 64, 3);
    std::copy_n("run", 3, d.begin() + 72);
    auto clip = extract_loose_file(d, "");
    CHECK(clip.text_preview.find(L"Name: run") != std::wstring::npos);
    CHECK(clip.text_preview.find(L"Frames: 16") != std::wstring::npos);
    CHECK(clip.text_preview.find(L"Track groups: 3") != std::wstring::npos);
    put(d, 48, 28);
    CHECK(extract_loose_file(d, "").text_preview.find(L"malformed") != std::wstring::npos);
    const auto empty = pack("MODL", "GEOM", 0, 0);
    d.insert(d.end(), empty.begin() + 12, empty.end());
    CHECK(extract_loose_file(d, "").kind == PreviewKind::Text);
    const auto more = pack("MODL", "GEOM", 0, 4);
    d.insert(d.end(), more.begin() + 12, more.end());
    CHECK(extract_loose_file(d, "").kind == PreviewKind::Model);
}

CM_TEST(asset_pack, glyph_ranges_validate_modes_lengths_and_pixel_coverage) {
    Data glyphs;
    for (int i = 0; i < 32; ++i) {
        if (i % 2 == 0) glyphs.insert(glyphs.end(), {0,1,1,0,0,2}); // one dark, three white
        else glyphs.insert(glyphs.end(), {0,1,1,1,127,255,2});
    }
    CHECK(asset_type(glyphs) == "glyphs");
    auto atlas = extract_loose_file(glyphs, "");
    CHECK(atlas.kind == PreviewKind::Image);
    CHECK(atlas.text_preview.find(L"32 glyphs") != std::wstring::npos);
    CHECK_EQ(atlas.preview_pixels.at(atlas.preview_pitch + 4), 0);
    CHECK_EQ(atlas.preview_pixels.at(atlas.preview_pitch + 8), 255);
    CHECK_EQ(atlas.preview_pixels.at(atlas.preview_pitch + 20), 127);
    glyphs.back() = 3;
    CHECK(asset_type(glyphs) == "binary");
    glyphs.pop_back();
    CHECK(asset_type(glyphs) == "binary");
    CHECK(asset_type(Data(470)) == "binary");
}

CM_TEST(asset_pack, afnt_retains_file_ids_and_rejects_bad_pointers) {
    for (unsigned width : {4u, 8u}) {
        const size_t start = 32 + width, ref = start + 16 + 13 * width;
        auto d = pack("AFNT", "AFNT", 0, ref + 4 - 28);
        d[2] = width == 8 ? 5 : 1;
        put(d, 28, 1); put(d, 32, width);
        d[start + 14] = 12; d[start + 15] = 18;
        put(d, start + 16, uint32_t(ref - start - 16));
        d[ref] = 0x29; d[ref + 1] = 1; d[ref + 3] = 1; // fileId 42
        ExtractedEntry e; e.decompressed = d;
        CHECK(castlemist::extract::preview_asset_pack(e, nullptr));
        CHECK(e.kind == PreviewKind::Text);
        CHECK_EQ(e.bitmap_fonts.size(), 1u);
        CHECK_EQ(e.bitmap_fonts[0].width, 12u);
        CHECK_EQ(e.bitmap_fonts[0].height, 18u);
        CHECK_EQ(e.bitmap_fonts[0].file_ids[0], 42u);
        CHECK_EQ(e.bitmap_fonts[0].file_ids[1], 0u);
        put(d, start + 16, 0x7fffffff);
        ExtractedEntry bad; bad.decompressed = d;
        CHECK(castlemist::extract::preview_asset_pack(bad, nullptr));
        CHECK(bad.bitmap_fonts.empty());
    }
}

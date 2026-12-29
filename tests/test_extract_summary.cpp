/// @file
/// @brief Tests for the extract layer's signature sniffing and packfile summaries.
///
/// Uses the layer's internal header: these are the seams between the split
/// format files, and they are exactly the parts where a wrong answer is silent
/// (an unrecognized texture just shows as hex, a mis-parsed PIMG shows an empty
/// atlas) rather than loud.

#include "test_framework.h"

#include "internal.h"
#include "castlemist/extract/dye.h"

#include <cstring>
#include <string>
#include <vector>

CM_TEST(armor, dye_matrix_matches_burnished_steel_cloth_and_preserves_alpha) {
    castlemist::extract::DyeTransform dye({7, 1, 210, 0.0625f, 1.28906f});
    const uint8_t base[] = {128, 26, 26, 93};
    uint8_t result[] = {128, 26, 26, 93};
    dye.blend(base, result, 0);
    CHECK(result[0] == 128 && result[1] == 26 && result[2] == 26);
    dye.blend(base, result, 255);
    CHECK(result[0] == 91 && result[1] == 95 && result[2] == 99);
    CHECK_EQ(result[3], 93);
}

using namespace castlemist::extract;

CM_TEST(mount, shader_rows_follow_names_and_independent_channels) {
    CHECK_EQ(mount_dye_row("hsmntg"), 6);
    CHECK_EQ(mount_dye_row("hsmntl"), 9);
    CHECK_EQ(mount_dye_row("hsmntn"), 11);
    CHECK_EQ(mount_dye_row("hsmntj"), -1);
    CHECK_EQ(mount_dye_row("hsmnt"), -1);
    MountDyes dyes;
    dyes.defaults[2] = castlemist::db::DyeShift{7, 1, 210, 0.0625f, 1.28906f};
    CHECK(!dyes.row(0));
    auto row = dyes.row(6);
    CHECK(row);
    CHECK_NEAR((*row)[0]*128 + ((*row)[1]+(*row)[2])*26 + (*row)[3]*255, 91.5, 0.51);
    dyes.colors[2] = 0x0000ff;
    const auto red = dyes.row(6), green = dyes.row(7);
    CHECK(red && green);
    CHECK_EQ(red->at(0), 1.0f);
    CHECK_EQ(green->at(0), 0.0f);
    CHECK(!dyes.row(9));
    dyes.colors = original_colors;
    CHECK(dyes.row(6) == row);
}

namespace {

std::vector<uint8_t> bytes(std::initializer_list<int> v) {
    std::vector<uint8_t> b;
    for (int x : v) b.push_back(uint8_t(x));
    return b;
}

/// @brief A packfile with one chunk, for the summary parsers to reject or accept.
std::vector<uint8_t> packfile(const char* container, const char* chunk, size_t payload = 32) {
    std::vector<uint8_t> f{'P', 'F', 0x0A, 0x00, 0, 0, 12, 0};
    for (int i = 0; i < 4; ++i) f.push_back(uint8_t(container[i]));
    for (int i = 0; i < 4; ++i) f.push_back(uint8_t(chunk[i]));
    uint32_t size = uint32_t(8 + payload);
    for (int i = 0; i < 4; ++i) f.push_back(uint8_t(size >> (8 * i)));
    f.push_back(1); f.push_back(0);   // chunk version
    f.push_back(16); f.push_back(0);  // chunk header size
    f.push_back(0); f.push_back(0); f.push_back(0); f.push_back(0);
    f.resize(f.size() + payload, 0);
    return f;
}

} // namespace

CM_TEST(sniff, recognises_the_whole_atex_family) {
    for (const char* magic : {"ATEX", "ATTX", "ATEC", "ATEP", "ATEU", "ATET"}) {
        std::vector<uint8_t> a(magic, magic + 4);
        CHECK(is_atex_family(a));
        // The C-prefixed twins are the same format under a different magic.
        a[0] = 'C';
        CHECK(is_atex_family(a));
    }
}

CM_TEST(sniff, rejects_near_misses_and_short_buffers) {
    CHECK_FALSE(is_atex_family(bytes({'A', 'T', 'E'})));         // too short
    CHECK_FALSE(is_atex_family(bytes({'A', 'B', 'C', 'D'})));
    CHECK_FALSE(is_atex_family(bytes({'B', 'T', 'E', 'X'})));    // wrong first letter
    CHECK_FALSE(is_atex_family({}));
}

CM_TEST(sniff, recognises_the_still_image_signatures) {
    CHECK(is_png(bytes({0x89, 'P', 'N', 'G'})));
    CHECK_FALSE(is_png(bytes({0x88, 'P', 'N', 'G'})));
    CHECK_FALSE(is_png(bytes({0x89, 'P'})));

    CHECK(is_jpeg(bytes({0xFF, 0xD8, 0xFF})));
    CHECK_FALSE(is_jpeg(bytes({0xFF, 0xD8})));

    CHECK(is_bmp(bytes({'B', 'M'})));
    CHECK_FALSE(is_bmp(bytes({'M', 'B'})));
    CHECK_FALSE(is_bmp(bytes({'B'})));
}

CM_TEST(sniff, names_the_common_dxgi_formats) {
    CHECK_EQ(std::string(dxgi_short_name(71)), std::string("BC1"));   // BC1_UNORM
    CHECK_EQ(std::string(dxgi_short_name(77)), std::string("BC3"));   // BC3_UNORM
    CHECK_EQ(std::string(dxgi_short_name(98)), std::string("BC7"));   // BC7_UNORM
    CHECK_EQ(std::string(dxgi_short_name(999)), std::string("DDS"));  // fallback
}

// 3DC / BC5 / ATI2 are all names for the same two-channel normal-map encoding;
// getting this wrong makes a normal map render as a diffuse texture.
CM_TEST(sniff, classifies_normal_map_formats) {
    CHECK(is_normal_format("3DCX/BC5"));
    CHECK(is_normal_format("BC5"));
    CHECK(is_normal_format("ATI2"));
    CHECK_FALSE(is_normal_format("DXT5"));
    CHECK_FALSE(is_normal_format("BC1"));
    CHECK_FALSE(is_normal_format(""));
}

CM_TEST(sniff, effect_detection_needs_both_greyscale_and_dark_regions) {
    // A colourful texture is never an effect mask.
    std::vector<uint8_t> colourful(4 * 4000);
    for (size_t i = 0; i + 3 < colourful.size(); i += 4) {
        colourful[i] = 200; colourful[i + 1] = 40; colourful[i + 2] = 90; colourful[i + 3] = 255;
    }
    CHECK_FALSE(looks_like_effect(colourful));

    // A uniformly bright greyscale texture is not one either -- no mask regions.
    std::vector<uint8_t> bright(4 * 4000, 220);
    CHECK_FALSE(looks_like_effect(bright));

    // Greyscale with large near-black areas is the glow/alpha-mask signature.
    std::vector<uint8_t> masky(4 * 4000, 0);
    for (size_t i = 0; i + 3 < masky.size() / 2; i += 4) {
        masky[i] = masky[i + 1] = masky[i + 2] = 240;
    }
    CHECK(looks_like_effect(masky));

    CHECK_FALSE(looks_like_effect({}));
}

CM_TEST(pimg, rejects_anything_that_is_not_a_pimg_packfile) {
    PimgImage atlas;
    CHECK_FALSE(parse_pimg({}, atlas));
    CHECK_FALSE(parse_pimg(bytes({'P', 'F'}), atlas));
    CHECK_FALSE(parse_pimg(packfile("MODL", "GEOM"), atlas));
    CHECK(atlas.views.empty());
}

CM_TEST(amsp, versioned_32bit_layout_resolves_sample_and_script) {
    const auto tpl = nlohmann::json::parse(R"({
        "fileTypes":{"AMSP":{"AMSP":{"1":"Script"}}},
        "types":{
          "Script":{"fields":[{"name":"scriptRef","kind":"array_ptr","element":{"struct":"File"}},
                              {"name":"metaSound","kind":"array_ptr","element":{"struct":"Sound"}}]},
          "Sound":{"fields":[{"name":"fileName","kind":"array_ptr","element":{"struct":"File"}}]},
          "File":{"fields":[{"name":"fileName","kind":"filename"}]}
        }
    })");
    auto d = packfile("AMSP", "AMSP", 48);
    d[28]=1; d[32]=20; // scriptRef -> 52
    d[36]=1; d[40]=4;  // metaSound -> 44
    d[44]=1; d[48]=8;  // fileName -> 56
    d[52]=8; d[56]=8;
    d[60]=1; d[61]=1; d[63]=1;
    d[64]=2; d[65]=1; d[67]=1;
    std::vector<uint32_t> refs;
    CHECK(parse_amsp_sound_ids(d, &tpl, &refs) == std::vector<uint32_t>{3});
    CHECK(refs == std::vector<uint32_t>{2});
    d[20]=2;
    CHECK(parse_amsp_sound_ids(d, &tpl).empty());
    d[20]=1; d[48]=100;
    CHECK(parse_amsp_sound_ids(d, &tpl).empty());
}

CM_TEST(amsp, rejects_anything_that_is_not_an_amsp_packfile) {
    CHECK(parse_amsp_sound_ids({}).empty());
    CHECK(parse_amsp_sound_ids(packfile("ASND", "ASND")).empty());
}

CM_TEST(cntc, rejects_anything_that_is_not_a_cntc_packfile) {
    CHECK(parse_cntc_summary({}).empty());
    CHECK(parse_cntc_summary(packfile("MODL", "GEOM")).empty());
    CHECK(parse_cntc_objects(packfile("MODL", "GEOM"), 100).empty());
}

// Each summary parser is keyed to its own container: handing one another's
// packfile must produce nothing rather than a plausible-looking mis-parse.
CM_TEST(summaries, only_accept_their_own_container) {
    auto eula = packfile("eula", "eula");
    auto abix = packfile("ABIX", "BIDX");
    auto cscn = packfile("CSCN", "CSCN");

    CHECK(parse_eula_summary(abix).empty());
    CHECK(parse_eula_summary(cscn).empty());
    CHECK(parse_abix_summary(eula).empty());
    CHECK(parse_abix_summary(cscn).empty());
    CHECK(parse_cscn_summary(eula).empty());
    CHECK(parse_cscn_summary(abix).empty());
}

CM_TEST(summaries, describe_their_own_container) {
    CHECK_FALSE(parse_eula_summary(packfile("eula", "eula")).empty());
    CHECK_FALSE(parse_abix_summary(packfile("ABIX", "BIDX")).empty());
    CHECK_FALSE(parse_cscn_summary(packfile("CSCN", "CSCN")).empty());
}

CM_TEST(cscn, scene_sequences_are_available_in_both_containers) {
    for (auto tag : {"CINP", "CSCN"}) {
        auto scene = packfile(tag, "CSCN", 144);
        scene[20] = 36;
        scene[36] = 1; // sequence count
        scene[40] = 60; // relative pointer to offset 100
        scene[136] = 0;
        scene[138] = 0x40;
        scene[139] = 0x40; // 3.0 seconds
        auto report = parse_cscn_summary(scene);
        CHECK(report.find(L"3 s    Groups 0") != std::wstring::npos);
        scene[40] = 120;
        CHECK(parse_cscn_summary(scene).find(L"Incomplete scene data") != std::wstring::npos);
    }
}

CM_TEST(cscn, subtitle_extraction_declines_non_cinematics) {
    std::vector<SubtitleLine> out;
    CHECK_FALSE(parse_cscn_subtitles({}, out));
    CHECK_FALSE(parse_cscn_subtitles(packfile("MODL", "GEOM"), out));
    CHECK(out.empty());

    int version = -1;
    uint32_t sequences = 99, text = 99;
    cscn_counts(packfile("MODL", "GEOM"), version, sequences, text);
    CHECK_EQ(version, 0);
    CHECK_EQ(sequences, 0u);
    CHECK_EQ(text, 0u);
}

CM_TEST(parallel_for, visits_every_index_exactly_once) {
    constexpr size_t kN = 1000;
    std::vector<int> hits(kN, 0);
    parallel_for(kN, [&](size_t i) { hits[i] += 1; });
    for (size_t i = 0; i < kN; ++i) CHECK_EQ(hits[i], 1);
}

CM_TEST(parallel_for, handles_the_degenerate_sizes) {
    int calls = 0;
    parallel_for(0, [&](size_t) { ++calls; });
    CHECK_EQ(calls, 0);
    parallel_for(1, [&](size_t i) { calls += int(i) + 1; });
    CHECK_EQ(calls, 1);
}

CM_TEST(cntc, file_zero_is_a_table_index_and_uid_is_not_a_public_id) {
    auto f = packfile("cntc", "Main", 224);
    f[2] = 5;
    auto array = [&](int slot, int count, int start) {
        int field = 32 + slot * 12;
        f[field] = uint8_t(count);
        f[field + 4] = uint8_t(start - field - 4);
    };
    array(3, 1, 164);
    array(6, 2, 180);
    array(10, 64, 188);
    f[164] = 66;
    f[180] = 48;
    f[184] = 52;
    f[188 + 16] = 66;
    f[188 + 20] = 25;
    f[188 + 40] = 35;
    f[188 + 52] = 9; // past the shared file table
    auto objects = parse_cntc_objects(f, 10, {1200313});
    CHECK_EQ(objects.size(), size_t{1});
    CHECK_EQ(objects.front().id, 25u);
    CHECK_EQ(objects.front().data_id, 35u);
    CHECK_EQ(objects.front().assets.size(), size_t{1});
    CHECK_EQ(objects.front().assets.front(), 1200313u);
    CHECK_EQ(objects.front().model_file_id, 1200313u);
    CHECK_EQ(objects.front().icon_file_id, 0u);
    auto loose = parse_cntc_objects(f, 10);
    CHECK(loose.front().assets.empty());
    CHECK_EQ(loose.front().model_file_id, 0u);
    f[32 + 6 * 12] = 255;
    CHECK(parse_cntc_objects(f, 10, {1200313}).empty());
}

CM_TEST(cntc, skin_roles_use_the_shared_table_and_preserve_generic_assets) {
    constexpr uint32_t data = 204, size = 312;
    auto f = packfile("cntc", "Main", data - 28 + size);
    f[2] = 5;
    auto write = [&](size_t at, uint32_t v) { std::memcpy(f.data() + at, &v, 4); };
    auto array = [&](uint32_t slot, uint32_t n, uint32_t start) {
        uint32_t field = 32 + slot * 12;
        write(field, n);
        write(field + 4, start - field - 4);
    };
    array(3, 1, 164);
    array(6, 6, 180);
    array(10, size, data);
    write(164, 66);
    write(data + 16, 66);
    write(data + 56, 216);
    write(data + 64, 3);
    write(data + 104, 998570);
    const uint32_t offsets[] = {48, 72, 88, 224, 256, 288};
    for (size_t i = 0; i < 6; ++i) {
        write(180 + 4 * i, offsets[i]);
        write(data + offsets[i], uint32_t(i));
    }
    std::vector<uint32_t> files{21, 22, 23, 24, 24, 21};
    auto obj = parse_cntc_objects(f, 1, files).at(0);
    CHECK_EQ(obj.name_text_id, 998570u);
    CHECK_EQ(obj.model_file_id, 21u);
    CHECK_EQ(obj.icon_file_id, 23u);
    CHECK(obj.additional_model_file_ids == std::vector<uint32_t>{24});
    CHECK(obj.assets == std::vector<uint32_t>({21, 22, 23, 24}));
    files = {0, 22};
    obj = parse_cntc_objects(f, 1, files).at(0);
    CHECK(!obj.icon_file_id && !obj.model_file_id && obj.additional_model_file_ids.empty());
    CHECK(obj.assets == std::vector<uint32_t>{22});
    write(data + 64, UINT32_MAX);
    obj = parse_cntc_objects(f, 1, {21, 22, 23, 24}).at(0);
    CHECK(obj.additional_model_file_ids.empty());
    CHECK_EQ(obj.assets.size(), size_t{4});
}

CM_TEST(star, bounds_checked_sky_chart_and_atlas) {
    for (int ptr : {4, 8}) {
        auto f = packfile("STAR", "STAR", 52);
        f[2] = ptr == 4 ? 1 : 5;
        f[20] = 0;
        f[32] = 1;
        f[36] = 16; // one star at 52
        f[36 + ptr] = uint8_t(40 - ptr); // atlas filename at 76
        f[77] = f[79] = 1;
        const float azimuth = 0.001f;
        std::memcpy(f.data()+52, &azimuth, sizeof(azimuth));
        auto preview = extract_loose_file(f, "");
        CHECK(preview.is_image);
        CHECK_EQ(preview.chart_stars.size(), 1u);
        CHECK_NEAR(preview.chart_stars.front().x, 512.504f, 0.001f);
        CHECK_NEAR(preview.chart_stars.front().y, 8.f, 0.001f);
        CHECK_EQ(preview.chart_stars.front().sigma, .5f);
        CHECK_EQ(preview.preview_pixels.size(), 1024u * 1024u * 4u);
        CHECK(preview.text_preview.find(L"Atlas file ID: 1 ") != std::wstring::npos);
        f[36 + ptr] = 100;
        CHECK_FALSE(extract_loose_file(f, "").is_image);
        f[36 + ptr] = 0;
        CHECK(extract_loose_file(f, "").is_image); // null atlas is allowed
        f[32] = 2; // second star runs off the end of the chunk
        f.resize(128);
        CHECK_FALSE(extract_loose_file(f, "").is_image);
    }
}

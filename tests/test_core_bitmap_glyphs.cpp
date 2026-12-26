#include "test_framework.h"
#include "castlemist/core/bitmap_glyphs.h"

#include <algorithm>

using namespace castlemist::core;

namespace {
std::vector<uint8_t> fixture(uint32_t count) {
    std::vector<uint8_t> bytes;
    for (uint32_t i = 0; i < count; ++i) {
        // Top = 1, 2 x 2: antialias literal followed by a run of 3.
        const uint8_t shade = uint8_t(1 + i % 254);
        bytes.insert(bytes.end(), {1, 1, 1, 1, shade, 255, 2});
    }
    return bytes;
}
}

CM_TEST(afnt, range_slots_and_strict_index) {
    CHECK_EQ(font_range_slot('A'), 0);
    CHECK_EQ(font_range_slot(0x00e9), 1);
    CHECK_EQ(font_range_slot(0x3131), 8);
    CHECK_EQ(font_range_slot(0x4e2d), 10);
    CHECK_EQ(font_range_slot(0x1f600), -1);
    for (size_t slot = 0; slot < font_ranges.size(); ++slot) {
        const auto& r = font_ranges[slot];
        const auto n = r.boundary - r.first;
        GlyphRangeIndex idx;
        auto bytes = fixture(n);
        CHECK(index_font_range(bytes, slot, idx));
        CHECK_EQ(idx.count(), n);
        GlyphBitmap g;
        CHECK(decode_indexed_glyph(bytes, idx, n - 1, g));
        CHECK_EQ(g.top, 1u); CHECK_EQ(g.width, 2u); CHECK_EQ(g.height, 2u);
        CHECK_EQ(g.coverage[0], uint8_t(1 + (n - 1) % 254));
        CHECK(!decode_indexed_glyph(bytes, idx, n, g));
        bytes.pop_back();
        CHECK(!index_font_range(bytes, slot, idx));
        CHECK_EQ(idx.count(), 0u);
        bytes = fixture(n + 1);
        CHECK(index_font_range(bytes, slot, idx));
        CHECK_EQ(idx.count(), n + 1);
    }
    GlyphRangeIndex idx;
    CHECK(!index_font_range(fixture(94), 2, idx));
    CHECK(!index_font_range(fixture(94), font_ranges.size(), idx));
}

CM_TEST(afnt, page_and_text_use_decoded_pixels) {
    auto bytes = fixture(94);
    GlyphRangeIndex idx;
    CHECK(index_font_range(bytes, 0, idx));
    FontRaster page;
    CHECK(render_glyph_page(bytes, idx, 0, page));
    CHECK_EQ(page.rgba[(size_t(3) * page.width + 2) * 4], 1);
    CHECK_EQ(page.rgba[(size_t(3) * page.width + 3) * 4], 255);
    CHECK(!render_glyph_page(bytes, idx, 94, page));
    FontRaster image;
    const auto lookup = [&](uint32_t cp, GlyphBitmap& glyph) {
        return font_range_slot(cp) == 0 && decode_indexed_glyph(bytes, idx, cp - 0x21, glyph);
    };
    CHECK(render_font_text(U"A B\nC\U0001f600", 8, 8, lookup, image));
    CHECK_EQ(image.missing, 1u);
    CHECK_EQ(image.rgba[(size_t(5) * image.width + 4) * 4], 33);
    CHECK_EQ(image.rgba[(size_t(5) * image.width + 11) * 4], 34);
    CHECK_EQ(image.rgba[(size_t(15) * image.width + 4) * 4], 35);
    CHECK_EQ(image.rgba.size(), size_t(image.width) * image.height * 4);
    CHECK(!render_font_text(std::u32string(257, U'A'), 8, 8, lookup, image));
}

CM_TEST(afnt, page_navigation_and_extended_runs) {
    auto bytes = fixture(128);
    GlyphRangeIndex idx;
    CHECK(index_font_range(bytes, 2, idx));
    FontRaster page;
    CHECK(render_glyph_page(bytes, idx, font_page_size, page));
    CHECK_EQ(page.rgba[(size_t(3) * page.width + 2) * 4], 97);
    // 16 x 16, 256 white pixels via continuation 255, then 0.
    std::vector<uint8_t> long_runs;
    for (int i = 0; i < 32; ++i)
        long_runs.insert(long_runs.end(), {0, 15, 15, 255, 255, 0});
    CHECK(index_font_range(long_runs, 5, idx));
    GlyphBitmap glyph;
    CHECK(decode_indexed_glyph(long_runs, idx, 0, glyph));
    CHECK_EQ(glyph.coverage.size(), 256u);
    CHECK(std::all_of(glyph.coverage.begin(), glyph.coverage.end(), [](uint8_t c) { return c == 255; }));
    long_runs[5] = 1;
    CHECK(!index_font_range(long_runs, 5, idx));
}

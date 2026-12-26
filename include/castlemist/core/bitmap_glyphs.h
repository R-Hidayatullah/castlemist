/// @file
/// @brief Standalone run-length encoded glyph ranges referenced by AFNT.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <span>
#include <vector>

namespace castlemist::core {

struct GlyphAtlas {
    uint32_t count = 0, columns = 0, scale = 1;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

// The 13 AFNT reference slots, in client order. The upper value is the
// raw client boundary; stored ranges may contain one fewer glyph. See
// docs/research/gw2-afnt.md. Never infer a Unicode range from count alone.
struct FontRange {
    uint32_t first, boundary;
    const wchar_t* name;
};
inline constexpr std::array<FontRange, 13> font_ranges{{
    {0x0021, 0x007f, L"Basic Latin"},
    {0x00a1, 0x00ff, L"Latin-1"},
    {0x0100, 0x0180, L"Latin Extended-A"},
    {0x0391, 0x0460, L"Greek / Cyrillic"},
    {0x2010, 0x266b, L"Symbols"},
    {0x3000, 0x3020, L"CJK punctuation"},
    {0x3041, 0x3100, L"Kana"},
    {0x3105, 0x312a, L"Bopomofo"},
    {0x3131, 0x318f, L"Hangul compatibility Jamo"},
    {0xac00, 0xd7a4, L"Hangul syllables"},
    {0x4e00, 0x9fa6, L"CJK unified"},
    {0xf900, 0xfa6b, L"CJK compatibility"},
    {0xff01, 0xffe7, L"Halfwidth / fullwidth"},
}};

struct BitmapFont {
    uint32_t width = 0, height = 0;
    std::array<uint32_t, font_ranges.size()> file_ids{};
};

struct GlyphBitmap {
    uint32_t top = 0, width = 0, height = 0;
    std::vector<uint8_t> coverage;
};

// Offsets include an end sentinel; the byte span must outlive the index.
struct GlyphRangeIndex {
    std::vector<uint32_t> offsets;
    uint32_t count() const { return offsets.empty() ? 0 : uint32_t(offsets.size() - 1); }
};

// Validate against the referenced slot, not the standalone file sniffer.
bool index_font_range(std::span<const uint8_t> data, size_t slot, GlyphRangeIndex& index);
bool decode_indexed_glyph(std::span<const uint8_t> data, const GlyphRangeIndex& index,
                          uint32_t glyph, GlyphBitmap& bitmap);
int font_range_slot(uint32_t codepoint);

struct FontRaster {
    uint32_t width = 0, height = 0, missing = 0;
    std::vector<uint8_t> rgba;
    uint32_t columns = 0; // nonzero only for a glyph page
};
inline constexpr uint32_t font_page_size = 96;
bool render_glyph_page(std::span<const uint8_t> data, const GlyphRangeIndex& index,
                       uint32_t first, FontRaster& image);
// A diagnostic layout, not the game's shaping/kerning implementation.
bool render_font_text(std::u32string_view text, uint32_t width, uint32_t height,
                      const std::function<bool(uint32_t, GlyphBitmap&)>& lookup,
                      FontRaster& image);

/// Require a complete glyph range, including exact end of stream. Passing a
/// null atlas only validates the stream and does not allocate pixel buffers.
bool inspect_glyphs(std::span<const uint8_t> data, GlyphAtlas* atlas = nullptr);

} // namespace castlemist::core

/// @file
/// @brief AFNT coverage runs and character ranges. Layout reference:
/// webfussel/gw2rustbrowser, gw2dat/formats/font.rs.
#include "castlemist/core/bitmap_glyphs.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace castlemist::core {
namespace {

// No magic bytes. Require one of the client's character counts as well as
// consistent dimensions, modes and run lengths. Three ranges have 94 glyphs,
// so the count alone cannot tell us which Unicode block a file represents.
constexpr uint32_t counts[] = {32, 37, 94, 128, 191, 207, 230, 363, 1627, 11172, 20902};

struct Glyph {
    uint32_t top, width, height;
};

bool read(std::span<const uint8_t>& src, Glyph& g, uint8_t* pixels) {
    if (src.size() < 5) return false;
    g = {src[0], src[1] + 1u, src[2] + 1u};
    const uint8_t mode = src[3];
    if (mode != 0 && mode != 255 && mode != 1) return false;
    src = src.subspan(4);
    uint8_t value = mode;
    size_t left = g.width * g.height;
    while (left) {
        if (mode == 1) {
            if (src.empty()) return false;
            value = src.front();
            src = src.subspan(1);
        }
        size_t n = 1;
        if (value == 0 || value == 255) {
            uint8_t extra;
            do {
                if (src.empty()) return false;
                extra = src.front();
                src = src.subspan(1);
                n += extra;
                if (n > left) return false;
            } while (extra == 255);
        }
        if (pixels) {
            std::fill_n(pixels, n, value);
            pixels += n;
        }
        left -= n;
        if (mode != 1) value = 255 - value;
    }
    return true;
}

} // namespace

bool inspect_glyphs(std::span<const uint8_t> data, GlyphAtlas* atlas) {
    if (data.size() < counts[0] * 5 || data.size() > 64 * 1024 * 1024) return false;
    auto src = data;
    Glyph g{};
    uint32_t n = 0, w = 0, h = 0;
    size_t area = 0;
    while (!src.empty()) {
        if (++n > counts[std::size(counts) - 1] || !read(src, g, nullptr)) return false;
        w = std::max(w, g.width);
        h = std::max(h, g.top + g.height);
        area += g.width * g.height;
        if (area > 200000000) return false;
    }
    if (w < 2 || h < 2 || std::find(std::begin(counts), std::end(counts), n) == std::end(counts))
        return false;
    if (!atlas) return true;

    // Uniform cells keep the baseline aligned. Reduce the largest CJK sheets
    // to fit a 4096-square texture and keep a one-pixel border around each cell.
    const auto cols = std::min(n, uint32_t(std::ceil(std::sqrt(double(n) * h / w))));
    const auto rows = (n + cols - 1) / cols;
    uint32_t scale = 1;
    auto cell = [&](uint32_t size) { return (size + scale - 1) / scale + 2; };
    while (cols * cell(w) > 4096 || rows * cell(h) > 4096) {
        if (++scale > 512) return false;
    }
    const uint32_t width = cols * cell(w), height = rows * cell(h);
    std::vector<uint8_t> pixels(width * height * 4);
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    std::vector<uint8_t> coverage(w * h);
    for (uint32_t i = 0; i < n; ++i) {
        if (!read(data, g, coverage.data())) return false;
        const auto x0 = i % cols * cell(w) + 1, y0 = i / cols * cell(h) + 1;
        for (uint32_t y = 0; y < g.height; ++y) {
            const auto row = (y0 + (g.top + y) / scale) * width;
            for (uint32_t x = 0; x < g.width; ++x) {
                auto* dst = &pixels[4 * (row + x0 + x / scale)];
                // Retain thin strokes when several source pixels share a texel.
                dst[0] = dst[1] = dst[2] = std::max(dst[0], coverage[y * g.width + x]);
            }
        }
    }
    *atlas = {n, cols, scale, width, height, std::move(pixels)};
    return true;
}

int font_range_slot(uint32_t cp) {
    for (size_t i = 0; i < font_ranges.size(); ++i)
        if (cp >= font_ranges[i].first && cp <= font_ranges[i].boundary)
            return int(i);
    return -1;
}

bool index_font_range(std::span<const uint8_t> data, size_t slot, GlyphRangeIndex& index) {
    index = {};
    if (slot >= font_ranges.size() || data.size() > 64u * 1024 * 1024) return false;
    const auto& range = font_ranges[slot];
    const uint32_t expected = range.boundary - range.first;
    auto src = data;
    GlyphRangeIndex candidate;
    candidate.offsets.reserve(expected + 2);
    size_t area = 0;
    while (!src.empty()) {
        if (candidate.offsets.size() >= expected + 1) return false;
        candidate.offsets.push_back(uint32_t(data.size() - src.size()));
        Glyph g{};
        if (!read(src, g, nullptr)) return false;
        area += g.width * g.height;
        if (area > 200000000) return false;
    }
    // The client allocates an inclusive range, but known standalone files
    // have boundary-first glyphs. Only map indices that actually exist.
    if (candidate.offsets.size() != expected && candidate.offsets.size() != expected + 1)
        return false;
    candidate.offsets.push_back(uint32_t(data.size()));
    index = std::move(candidate);
    return true;
}

bool decode_indexed_glyph(std::span<const uint8_t> data, const GlyphRangeIndex& index,
                          uint32_t glyph, GlyphBitmap& bitmap) {
    if (glyph >= index.count()) return false;
    const auto first = index.offsets[glyph], end = index.offsets[glyph + 1];
    if (first >= end || end > data.size() || end - first < 5) return false;
    auto src = data.subspan(first, end - first);
    Glyph g{};
    std::vector<uint8_t> coverage((src[1] + 1u) * (src[2] + 1u));
    if (!read(src, g, coverage.data()) || !src.empty()) return false;
    bitmap = {g.top, g.width, g.height, std::move(coverage)};
    return true;
}

namespace {
constexpr uint32_t max_side = 4096;
bool make_raster(FontRaster& image, uint32_t w, uint32_t h) {
    if (!w || !h || w > max_side || h > max_side) return false;
    image = {w, h, 0, std::vector<uint8_t>(size_t(w) * h * 4)};
    for (size_t i = 3; i < image.rgba.size(); i += 4) image.rgba[i] = 255;
    return true;
}

bool valid_bitmap(const GlyphBitmap& g) {
    return g.width && g.width <= 256 && g.height && g.height <= 256 && g.top <= 255 &&
           g.coverage.size() == size_t(g.width) * g.height;
}

void blit(FontRaster& image, const GlyphBitmap& g, uint32_t x0, uint32_t y0) {
    for (uint32_t y = 0; y < g.height; ++y)
        for (uint32_t x = 0; x < g.width; ++x) {
            auto* p = &image.rgba[(size_t(y0 + g.top + y) * image.width + x0 + x) * 4];
            p[0] = p[1] = p[2] = g.coverage[size_t(y) * g.width + x];
        }
}
} // namespace

bool render_glyph_page(std::span<const uint8_t> data, const GlyphRangeIndex& index,
                       uint32_t first, FontRaster& image) {
    if (first >= index.count()) return false;
    const uint32_t n = std::min(font_page_size, index.count() - first);
    std::vector<GlyphBitmap> glyphs(n);
    uint32_t w = 0, h = 0;
    for (uint32_t i = 0; i < n; ++i) {
        auto& g = glyphs[i];
        if (!decode_indexed_glyph(data, index, first + i, g)) return false;
        w = std::max(w, g.width); h = std::max(h, g.top + g.height);
    }
    w += 4; h += 4;
    const uint32_t cols = std::min({std::max(12u, (n + max_side / h - 1) / (max_side / h)),
                                    n, max_side / w});
    const uint32_t rows = (n + cols - 1) / cols;
    // Very large glyphs can exceed the page budget; do not allocate an
    // unbounded atlas or silently drop coverage.
    if (!make_raster(image, cols * w, rows * h)) return false;
    image.columns = cols;
    for (uint32_t i = 0; i < n; ++i)
        blit(image, glyphs[i], i % cols * w + 2, i / cols * h + 2);
    return true;
}

bool render_font_text(std::u32string_view text, uint32_t width, uint32_t height,
                      const std::function<bool(uint32_t, GlyphBitmap&)>& lookup,
                      FontRaster& image) {
    if (text.size() > 256 || !lookup || width > 255 || height > 255) return false;
    uint32_t line = std::max(8u, height), space = std::max(2u, width / 2);
    struct Item { GlyphBitmap glyph; uint32_t cp, x = 0, y = 0, advance = 0; bool missing = false; };
    std::vector<Item> items;
    for (char32_t cp : text) {
        if (cp == U'\r') continue;
        Item item{}; item.cp = cp;
        if (cp == U'\n') {}
        else if (cp == U' ' || cp == 0xa0 || cp == U'\t')
            item.advance = cp == U'\t' ? space * 4 : space;
        else if (lookup(cp, item.glyph) && valid_bitmap(item.glyph)) {
            item.advance = item.glyph.width + 1;
            line = std::max(line, item.glyph.top + item.glyph.height);
        } else { item.missing = true; item.advance = std::max(4u, space); }
        items.push_back(std::move(item));
    }
    constexpr uint32_t margin = 4, wrap = 1024;
    line += 2;
    uint32_t x = margin, y = margin, right = margin;
    for (auto& item : items) {
        if (item.cp == U'\n') { x = margin; y += line; continue; }
        if (x + item.advance > wrap && x > margin) { x = margin; y += line; }
        if (y + line + margin > max_side) return false;
        item.x = x; item.y = y; x += item.advance; right = std::max(right, x);
    }
    if (!make_raster(image, right + margin, y + line + margin)) return false;
    for (const auto& item : items) {
        if (item.missing) {
            ++image.missing;
            const auto w = item.advance - 1, h = line - 2;
            for (uint32_t yy = 0; yy < h; ++yy)
                for (uint32_t xx = 0; xx < w; ++xx)
                    if (!xx || !yy || xx + 1 == w || yy + 1 == h) {
                        auto* p = &image.rgba[(size_t(item.y + yy) * image.width + item.x + xx) * 4];
                        p[0] = p[1] = p[2] = 180;
                    }
        } else if (valid_bitmap(item.glyph)) blit(image, item.glyph, item.x, item.y);
    }
    return true;
}

} // namespace castlemist::core

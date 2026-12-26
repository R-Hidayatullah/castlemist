/// @file
/// @brief AFNT coverage runs and character ranges. Layout reference:
/// webfussel/gw2rustbrowser, gw2dat/formats/font.rs.
#include "castlemist/core/bitmap_glyphs.h"

#include <algorithm>
#include <cmath>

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

} // namespace castlemist::core

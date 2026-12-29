#include "internal.h"
#include "castlemist/core/packfile.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace castlemist::extract {

// STAR v0 layout from spjinx/castlemist, gw2model.hpp::parseStars.
// Plot a polar sky chart with the zenith at the centre. Sprite size follows
// the atlas UV extent. This works for loose packfiles without the atlas.
void fill_star_preview(ExtractedEntry& out) {
    out.kind = PreviewKind::Text;
    out.text_preview = L"Missing or malformed STAR chunk.";
    const auto& d = out.decompressed;
    core::PackfileHeader h;
    if (!core::read_header(d, h)) return;
    for (const auto& c : core::chunks(d)) {
        if (std::memcmp(c.name, "STAR", 4)) continue;
        if (c.version != 0) {
            out.text_preview = L"Unsupported STAR version " + std::to_wstring(c.version);
            return;
        }
        const size_t p = c.root, end = c.offset + 8 + c.size;
        if (end > d.size() || end < p + 8 + 2 * h.pointer_size) return;
        core::PackfileReader r(d, h.pointer_size);
        float scale = r.f32(p);
        uint32_t count = r.u32(p + 4);
        size_t stars = r.deref(p + 8), file = p + 8 + h.pointer_size, atlas = r.deref(file);
        if (!std::isfinite(scale) || (count && (stars < p || stars > end || count > (end - stars) / 24)) ||
            (r.sptr(file) != 0 && !atlas) || // invalid non-null pointer, not an absent atlas
            (atlas && (atlas < p || atlas > end - 4))) return;
        out.text_preview = L"STAR sky chart  |  " + std::to_wstring(count) + L" stars\r\nAtlas file ID: " +
                           std::to_wstring(r.fileref(file)) + L"    Scale: " + std::to_wstring(scale) + L"\r\n";
        if (!count) return;

        constexpr int side = ChartStar::side;
        out.preview_width = out.preview_height = side;
        out.preview_pitch = side * 4;
        out.preview_dxgi_format = 28; // RGBA8
        auto& pixels = out.preview_pixels;
        pixels.resize(side * side * 4);
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i] = 5; pixels[i + 1] = 10; pixels[i + 2] = 24; pixels[i + 3] = 255;
        }
        for (size_t i = 0; i < count; ++i) {
            size_t a = stars + i * 24;
            float az = r.f32(a), el = r.f32(a + 4);
            float du = r.f32(a + 12) - r.f32(a + 8), dv = r.f32(a + 20) - r.f32(a + 16);
            float width = std::abs(scale) * (std::abs(du) + std::abs(dv));
            if (!std::isfinite(az) || !std::isfinite(el) || !std::isfinite(width)) continue;
            float radius = (side / 2 - 8) * std::cos(el);
            float x = side / 2 + radius * std::sin(az), y = side / 2 - radius * std::cos(az);
            float sigma = std::clamp(0.5f + width * 26, 0.5f, 2.0f);
            out.chart_stars.push_back({x, y, sigma});
            for (int j = int(y) - 5; j <= int(y) + 5; ++j)
                for (int k = int(x) - 5; k <= int(x) + 5; ++k) {
                    float d2 = (j - y) * (j - y) + (k - x) * (k - x);
                    int light = int(255 * std::exp(-0.5f * d2 / (sigma * sigma)));
                    for (int b = 0; b < 3; ++b) {
                        auto& channel = pixels[4 * (j * side + k) + b];
                        channel = uint8_t(std::min(255, channel + light));
                    }
                }
        }
        out.kind = PreviewKind::Image;
        out.is_image = true;
        return;
    }
}
} // namespace castlemist::extract

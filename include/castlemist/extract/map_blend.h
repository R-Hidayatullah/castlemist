#pragma once
#include "castlemist/extract/map_overlay.h"

namespace castlemist::extract {

// Detail alpha holds unrelated data. In the interactive view only, fade
// the outer edge of the mapped area into the painted background. Measure
// coverage in continent coordinates so the ramp crosses tile boundaries.
// Adjacent zones contribute to the same window and keep a shared edge opaque.
inline void blend_map_edge(PimgPixels& tile, const PimgPage& page, unsigned units,
                           std::span<const MapMark> marks) {
    if (!tile.width || !tile.height) return;
    constexpr float radius = 144;
    const float edge = 512.f * units, left = edge * page.x, top = edge * page.y;
    std::vector<MapClip> nearby;
    for (const auto& mark : marks) {
        if (mark.kind != MapKind::Map || mark.bounds.size() != 2) continue;
        const auto a = mark.bounds[0], b = mark.bounds[1];
        if (a.x >= left+edge+radius || b.x <= left-radius ||
            a.y >= top+edge+radius || b.y <= top-radius) continue;
        if (a.x <= left-radius && b.x >= left+edge+radius &&
            a.y <= top-radius && b.y >= top+edge+radius) {
            for (size_t i=3; i<tile.rgba.size(); i+=4) tile.rgba[i]=255;
            return;
        }
        nearby.push_back({a.x,a.y,b.x,b.y});
    }
    auto overlap = [](float p, float lo, float hi) {
        return std::max(0.f, std::min(hi,p+radius) - std::max(lo,p-radius));
    };
    for (uint32_t y=0; y<tile.height; ++y) {
        const float cy = top + (y+.5f)*edge/tile.height;
        for (uint32_t x=0; x<tile.width; ++x) {
            const float cx = left + (x+.5f)*edge/tile.width;
            float area = 0;
            for (const auto& r : nearby)
                area += overlap(cx,r[0],r[2]) * overlap(cy,r[1],r[3]);
            const float t = std::clamp(area/(2*radius*radius)-1.f,0.f,1.f);
            tile.rgba[(size_t(y)*tile.width+x)*4+3] = uint8_t(255*t*t*(3-2*t)+.5f);
        }
    }
}

} // namespace castlemist::extract

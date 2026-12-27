#pragma once

#include "castlemist/extract/composite.h"
#include "castlemist/render/gw2bgfx_view.h"
#include "castlemist/render/skin_infusion.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string_view>

namespace castlemist::gw2bgfxview::detail {

// Preview colors operate on the diffuse input before AMAT shading. Preserve
// texture detail and coverage. Skin retains the source's warm/cool variation.
inline void recolor(std::span<uint8_t> rgba, COLORREF color, bool skin = false) {
    if (color == CLR_INVALID) return;
    const unsigned rgb[] = {GetRValue(color), GetGValue(color), GetBValue(color)};
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        auto* p = rgba.data() + i;
        unsigned light = std::max({p[0], p[1], p[2]});
        for (int c = 0; c < 3; ++c) {
            unsigned value = skin ? (light + 2 * p[c]) / 3 : light;
            p[c] = uint8_t((value * rgb[c] + 127) / 255);
        }
    }
}

using extract::composite::Catalog;
using extract::composite::Component;
using extract::composite::Region;
using extract::composite::componentName;
using extract::composite::readCatalog;
using extract::composite::regionIndex;

using gw2bgfxview::componentSlot;

// Stable atlas coordinates keep details in place when a piece is re-equipped.
inline unsigned grain(unsigned x, unsigned y) {
    unsigned v = x * 1597334677u + y * 3812015801u;
    v = (v ^ (v >> 16)) * 2246822519u;
    return v ^ (v >> 13);
}

inline void infuse(std::span<uint8_t> row, unsigned x, unsigned y, const SkinInfusion& effect) {
    const float rgb[] = {float(GetRValue(effect.color)), float(GetGValue(effect.color)),
                         float(GetBValue(effect.color))};
    for (size_t i = 0; i < row.size(); i += 4, ++x) {
        auto p = row.data() + i;
        float light = (0.6f * std::max({p[0], p[1], p[2]}) + 0.4f * p[1]) / 255.f;
        float highlight = 0;
        if (effect.pattern == SkinInfusion::Stars) {
            // One soft pinprick per jittered cell over a cloudy background.
            unsigned seed = grain(x / 16, y / 16);
            int dx = int(x % 16) - int(3 + seed % 10);
            int dy = int(y % 16) - int(3 + (seed >> 8) % 10);
            highlight = (seed & 1 ? 255.f : 135.f) / (1 + dx*dx + dy*dy);
            light *= .55f + .26f * std::sin(.04f*x + .06f*y) + .18f * std::sin(.09f*x - .03f*y);
        } else if (effect.pattern == SkinInfusion::Mineral) {
            light *= .82f + .17f * (grain(x, y) & 255) / 255.f
                + .15f * (grain((x+y)/12, (1024+x-y)/10) & 255) / 255.f;
        } else if (effect.pattern == SkinInfusion::Embers) {
            float vein = std::sin(.14f*x + std::sin(.22f*y)) + std::cos(.19f*y + std::sin(.05f*x));
            highlight = 255.f * std::max(0.f, 1.f - 5.f * std::abs(vein));
        }
        for (int c = 0; c < 3; ++c) {
            const float spark = effect.pattern == SkinInfusion::Embers ? (c == 0 ? 1.f : c == 1 ? .39f : .03f) : 1.f;
            p[c] = uint8_t(std::clamp(rgb[c] * light + spark * highlight, 0.f, 255.f));
        }
    }
}

inline void applySkin(std::span<uint8_t> atlas, const std::vector<Region>& regions,
                      COLORREF tone, const SkinInfusion* infusion) {
    if (tone == CLR_INVALID && !infusion) return;
    for (auto r : regions) {
        for (uint32_t y = r.y; y < r.y + r.height; ++y) {
            auto row = atlas.subspan((y * 1024 + r.x) * 4, r.width * 4);
            recolor(row, tone, true);
            if (infusion) infuse(row, r.x, y, *infusion);
        }
    }
}

} // namespace castlemist::gw2bgfxview::detail

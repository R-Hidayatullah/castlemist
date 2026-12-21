#pragma once

#include "castlemist/extract/composite.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <array>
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

inline Slot componentSlot(unsigned type) {
    switch (type) {
    case 5: return Slot::Face;
    case 6: return Slot::Hair;
    case 8: return Slot::Boots;
    case 9: return Slot::Chest;
    case 10: return Slot::Gloves;
    case 11: case 13: return Slot::Head;
    case 12: return Slot::Legs;
    case 14: return Slot::Shoulders;
    default: return Slot::Count;
    }
}

} // namespace castlemist::gw2bgfxview::detail

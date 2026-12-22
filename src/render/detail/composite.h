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

using gw2bgfxview::componentSlot;

} // namespace castlemist::gw2bgfxview::detail

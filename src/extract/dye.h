#pragma once

#include "castlemist/db/index_db.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace castlemist::extract {

// GW2 rotates chroma around the grey axis in BGR space. Combine contrast,
// hue, saturation and lightness once per slot, in byte units.
struct DyeTransform {
    float center, next, previous, offset;

    explicit DyeTransform(const db::DyeShift& shift) {
        const float angle = shift.hue * std::numbers::pi_v<float> / 180;
        const float c = shift.saturation * std::cos(angle);
        const float s = shift.saturation * std::sin(angle) / std::sqrt(3.0f);
        const float grey = (shift.lightness - c) / 3;
        center = (grey + c) * shift.contrast;
        next = (grey - s) * shift.contrast;
        previous = (grey + s) * shift.contrast;
        offset = (2 * shift.brightness + 128 * (1 - shift.contrast)) * shift.lightness;
    }

    void blend(const uint8_t* source, uint8_t* dest, uint8_t mask) const {
        if (!mask) return;
        for (int i = 0; i < 3; ++i) {
            float dyed = center * source[i] + next * source[(i+1)%3] + previous * source[(i+2)%3] + offset;
            float value = dest[i] + (dyed - dest[i]) * (mask / 255.0f);
            dest[i] = uint8_t(std::clamp(value, 0.0f, 255.0f));
        }
    }
};

} // namespace castlemist::extract

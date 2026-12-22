#pragma once

#include "castlemist/db/index_db.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>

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

    // The mount shaders dot each row with normalized (R,G,B,1).
    std::array<float, 4> row(int channel) const {
        std::array<float, 4> values{0, 0, 0, offset / 255.0f};
        values[channel] = center;
        values[(channel + 1) % 3] = next;
        values[(channel + 2) % 3] = previous;
        return values;
    }
};

// Reflected row order varies between materials. The last three names
// really are l/m/n, even on shaders that group their rows by RGB component.
inline int mount_dye_row(std::string_view name) {
    if (name.size() != 6 || !name.starts_with("hsmnt")) return -1;
    auto pos = std::string_view("abcdefghilmn").find(name.back());
    return pos == name.npos ? -1 : int(pos);
}

using DyeColors = std::array<uint32_t, 4>; // RGB in COLORREF order, UINT32_MAX uses the default
constexpr DyeColors original_colors{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};

struct MountDyes {
    db::DyeSlots defaults{};
    DyeColors colors = original_colors;

    std::optional<std::array<float, 4>> row(int index) const {
        const auto slot = index / 3, channel = index % 3;
        if (colors[slot] != UINT32_MAX) {
            // Use the intensity of the red dye base to preserve shading.
            const float scale = float((colors[slot] >> (channel * 8)) & 255) / 255;
            return std::array<float, 4>{scale, 0, 0, 0};
        }
        if (defaults[slot]) return DyeTransform(*defaults[slot]).row(channel);
        return std::nullopt; // retain the material's authored constants
    }
};

} // namespace castlemist::extract

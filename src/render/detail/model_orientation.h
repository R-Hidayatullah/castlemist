#pragma once

#include <cmath>

namespace castlemist::render {

// A rig is the strongest cue. Static props typically have the origin near
// their base and extend along negative Z, the same up axis as the native map.
// Keep positive-Z or centred assets in their original orientation.
inline bool negative_z_up(float low, float high, float headAboveRoot = 0) {
    if (std::abs(headAboveRoot) > 1e-4f) return headAboveRoot < 0;
    return low < 0 && -low > high * 1.25f;
}

} // namespace castlemist::render

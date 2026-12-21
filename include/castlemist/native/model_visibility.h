#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace castlemist::model {

// The ANIM bank stores visibility separately from the Granny transforms.
// Missing tracks are visible. Props often use a single zero key to hide a
// whole version of a prop, shared by several meshes and emitters.
struct Visibility {
    std::unordered_map<uint64_t, std::vector<float>> tracks;

    bool shown(uint64_t token, float phase = 0) const {
        if (!token || tracks.empty()) return true;
        auto track = tracks.find(token);
        if (track == tracks.end() || track->second.empty()) return true;
        const auto& keys = track->second;
        const float t = std::isfinite(phase) ? std::clamp(phase, 0.0f, 1.0f) : 0;
        return keys[std::min(size_t(t * keys.size()), keys.size() - 1)] >= 0.5f;
    }
};

struct VisibilityBank {
    Visibility rest;
    std::vector<Visibility> clips;

    const Visibility& select(int index) const {
        return index >= 0 && size_t(index) < clips.size() ? clips[index] : rest;
    }
};

} // namespace castlemist::model

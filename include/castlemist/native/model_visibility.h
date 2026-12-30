#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace castlemist::model {

inline float clip_time(float seconds, float duration) {
    if (!(duration > 0) || !std::isfinite(seconds)) return 0;
    const float t = std::fmod(seconds, duration);
    return t < 0 ? t + duration : t;
}

// The ANIM bank stores visibility separately from the Granny transforms.
// ModelVisTrackData.keys are toggle times in seconds. A bone starts visible.
// A single zero hides a whole variant, {0, start, end} is a visible interval.
struct Visibility {
    std::unordered_map<uint64_t, std::vector<float>> tracks;

    bool shown(uint64_t token, float seconds = 0) const {
        if (!token || tracks.empty()) return true;
        auto track = tracks.find(token);
        if (track == tracks.end() || track->second.empty()) return true;
        const auto& keys = track->second;
        const float t = std::isfinite(seconds) ? std::max(seconds, 0.f) : 0.f;
        return (std::upper_bound(keys.begin(), keys.end(), t) - keys.begin()) % 2 == 0;
    }

    // Bind pose has no clock. Hold the completed state of an On transition.
    Visibility settled() const {
        Visibility result;
        for (const auto& [bone, keys] : tracks)
            if (keys.size() % 2) result.tracks[bone] = {0};
        return result;
    }
};

// Manual choices are keyed by the original GEOM array slot. Draw order and
// even the number of drawable meshes can differ between preview surfaces.
struct MeshOverrides {
    std::unordered_map<uint32_t, bool> meshes;

    bool shown(uint32_t index, uint64_t bone, const Visibility& authored, float seconds = 0) const {
        auto it = meshes.find(index);
        return it != meshes.end() ? it->second : authored.shown(bone, seconds);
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

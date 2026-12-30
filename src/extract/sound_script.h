#pragma once

#include "castlemist/extract/model_types.h"
#include "castlemist/native/gw2dat.h"

namespace castlemist::extract {

// Filled root-first. A model can replace a shared voice group while using
// the animation markers and handlers of its parent.
struct SoundScript {
    std::unordered_map<uint64_t, std::vector<uint32_t>> samples;
    std::unordered_map<uint64_t, std::vector<ModelSoundEvent>> markers;
    std::unordered_map<uint64_t, uint64_t> handlers;
    std::unordered_map<uint64_t, uint64_t> properties;

    uint64_t resolve(uint64_t cue) const;
    void bind(ModelPreview& model, Gw2Dat& dat) const;
};

} // namespace castlemist::extract

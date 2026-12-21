#pragma once

#include "castlemist/native/gw2_atex.hpp"
#include "castlemist/native/gw2dat.h"

namespace castlemist::extract {

// A material may refer to the mip tail. The optional larger level has its
// own file ID and may be anywhere in the MFT. DDS stays in its native layout.
struct TextureSource {
    uint32_t baseId = 0;
    atex::Texture texture{};
    std::vector<uint8_t> dds;
};

TextureSource load_texture_source(Gw2Dat& dat, uint32_t fileId, bool full);

} // namespace castlemist::extract

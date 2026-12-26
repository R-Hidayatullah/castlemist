/// @file
/// @brief Standalone run-length encoded glyph ranges referenced by AFNT.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace castlemist::core {

struct GlyphAtlas {
    uint32_t count = 0, columns = 0, scale = 1;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

/// Require a complete glyph range, including exact end of stream. Passing a
/// null atlas only validates the stream and does not allocate pixel buffers.
bool inspect_glyphs(std::span<const uint8_t> data, GlyphAtlas* atlas = nullptr);

} // namespace castlemist::core

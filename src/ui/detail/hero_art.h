#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace castlemist::ui::hero_art {

// Encoded file references recovered from Gw2-64.exe (see the manifest under
// tools/hero_ui). Native equipment enums are NOT CastleMist Slot values.
// These are selectable candidates, not a verified slot-to-art mapping.
inline constexpr uint32_t candidates[] = {
    156308, 156293, 156297, 156300, 156306, 156307, 156309, 156311,
    156298, 156299, 156301, 156302, 156310, 156313, 156316, 156320,
    156312, 156303, 156304, 156305, 2630951, 2630952, 2630953, 2630946,
    2630947, 2630948, 2630949, 3126780, 156314, 156315, 156317, 156318,
    156321, 156322,
};
inline constexpr unsigned side = 128;
inline constexpr unsigned anchorBegin = 37, anchorEnd = 91;

struct Image {
    uint32_t baseId = 0;
    std::vector<uint8_t> rgba;
    bool ready() const { return rgba.size() == side * side * 4; }
};

// Normalize decoded RGBA8 to authored coordinates. Honor row pitch, and
// preserve straight alpha until composition. Only retain the small image.
inline std::vector<uint8_t> normalize(std::span<const uint8_t> pixels,
                                      uint32_t width, uint32_t height, uint32_t pitch) {
    if (!width || !height || width > 2048 || height > 2048 ||
        uint64_t(pitch) < uint64_t(width) * 4 ||
        uint64_t(height - 1) * pitch + uint64_t(width) * 4 > pixels.size()) return {};
    std::vector<uint8_t> out(side * side * 4);
    for (unsigned y = 0; y < side; ++y) {
        for (unsigned x = 0; x < side; ++x) {
            const auto src = size_t(y * height / side) * pitch + (x * width / side) * 4;
            const auto dst = (y * side + x) * 4;
            for (unsigned c = 0; c < 4; ++c) out[dst + c] = pixels[src + c];
        }
    }
    return out;
}

// Composite straight-alpha RGBA over opaque 0x00RRGGBB (a top-down 32-bit
// Win32 BI_RGB DIB is BGRA in memory). The background may be the current
// selected/unselected system color; transparent pixels must not turn black.
inline uint32_t over(uint32_t dst, const uint8_t* src) {
    const unsigned a = src[3];
    auto mix = [&](unsigned c, unsigned shift) {
        return (unsigned(src[c]) * a + ((dst >> shift) & 255u) * (255u - a) + 127u) / 255u;
    };
    return (mix(0, 16) << 16) | (mix(1, 8) << 8) | mix(2, 0);
}

inline std::vector<uint32_t> compose(const Image& art, const Image& icon, uint32_t background) {
    std::vector<uint32_t> out(side * side, background & 0xffffffu);
    if (art.ready()) {
        for (size_t i = 0; i < out.size(); ++i) out[i] = over(out[i], &art.rgba[i * 4]);
    }
    if (icon.ready()) {
        // Fit the worn item inside the recovered 54x54 reference rectangle.
        // With no usable artwork, enlarge the icon for a readable fallback.
        const unsigned begin = art.ready() ? anchorBegin : 16;
        const unsigned end = art.ready() ? anchorEnd : side - 16;
        for (unsigned y = begin; y < end; ++y) {
            for (unsigned x = begin; x < end; ++x) {
                const auto p = ((y - begin) * side / (end - begin) * side +
                                (x - begin) * side / (end - begin)) * 4;
                auto& dst = out[y * side + x];
                dst = over(dst, &icon.rgba[p]);
            }
        }
    }
    return out;
}

} // namespace castlemist::ui::hero_art

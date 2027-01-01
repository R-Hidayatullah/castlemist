#ifndef GW2_WIC_IMAGE_H
#define GW2_WIC_IMAGE_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace castlemist::wic {

/// @brief An image decoded by the Windows Imaging Component.
struct WicImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba; // tightly packed, pitch == width * 4, DXGI_FORMAT_R8G8B8A8_UNORM order
};

/// Decodes an in-memory PNG/JPEG/BMP/GIF/TIFF buffer via the Windows Imaging
/// Component (wincodec.h) -- ships with Windows, no third-party library.
/// Returns std::nullopt if WIC can't decode this buffer.
std::optional<WicImage> decode(const uint8_t* data, size_t size);

/// Save a top-down BGRA8 framebuffer, ignoring the swapchain's alpha channel.
bool save_opaque_png(const wchar_t* path, int width, int height, std::vector<uint32_t> pixels);

/// Preserve transparency or full 16-bit grayscale values in data rasters.
bool save_bgra_png(const wchar_t* path, int width, int height, std::vector<uint32_t> pixels);
bool save_gray16_png(const wchar_t* path, int width, int height, std::vector<uint16_t> pixels);

/// Encode the same opaque BGRA8 image in memory. Empty on failure.
std::vector<uint8_t> encode_opaque_png(int width, int height, std::vector<uint32_t> pixels);

} // namespace castlemist::wic

#endif // GW2_WIC_IMAGE_H

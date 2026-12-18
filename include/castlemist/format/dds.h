#ifndef GW2_DDS_H
#define GW2_DDS_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace castlemist::dds {

/// Just enough info to hand a decoded block off to Direct3D 11: the texture
/// dimensions actually used by the GPU, the DXGI format, the byte offset of
/// pixel data inside the buffer, and the D3D11 SysMemPitch (bytes per row of
/// blocks -- NOT the same as a DDS file's dwPitchOrLinearSize field, which for
/// block-compressed textures holds the *total* mip size instead).
struct DdsInfo {
    uint32_t dxgi_format = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t sys_mem_pitch = 0;
    size_t data_offset = 0;
};

/// Parses a standalone "DDS " file buffer (a real DDS stored directly in the
/// archive) into a DdsInfo for recognized BC and uncompressed pixel formats.
/// This header parser leaves payload validation to the caller.
std::optional<DdsInfo> parse_dds(const uint8_t* data, size_t size);

struct DdsMip {
    uint32_t width;
    uint32_t height;
    size_t offset;
    size_t row_pitch;
};

struct DdsTexture2D {
    DdsInfo info;
    std::vector<DdsMip> mips;
    bool block_compressed = false;
    bool force_opaque = false;
    bool srgb = false;
};

bool has_signature(std::span<const uint8_t> bytes);

/// Validate the stored mip chain of a single 2D BC or 32-bit RGB(A) texture.
std::optional<DdsTexture2D> parse_texture_2d(std::span<const uint8_t> bytes);

/// Copy a validated 32-bit mip to tightly packed RGBA8.
std::vector<uint8_t> rgba8_mip(std::span<const uint8_t> bytes, const DdsTexture2D& texture, size_t level);

} // namespace castlemist::dds

#endif // GW2_DDS_H

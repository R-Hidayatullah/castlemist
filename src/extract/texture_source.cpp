/// @file
/// @brief Reading and decoding model textures out of the archive.

#include "internal.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <dxgiformat.h>
#include <span>
#include <string>

#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/extract/texture_source.h"
#include "castlemist/format/dds.h"

namespace castlemist::extract {

static std::atomic<bool> g_tex_full_res{true};

TextureSource load_texture_source(Gw2Dat& dat, uint32_t fileId, bool full) {
    auto read = [&](uint32_t base) {
        const auto& entry = dat.mft_data_list.at(base - 1);
        auto bytes = cmp::decode_archive_payload_with_policy(read_entry_bytes(dat.file_info.file_path, entry),
                                       entry.extra_bytes());
        return bytes;
    };
    TextureSource source;
    source.baseId = get_by_base_id(dat, fileId);
    if (!source.baseId || source.baseId > dat.mft_data_list.size())
        throw std::runtime_error("texture file ID missing");
    auto bytes = read(source.baseId);
    if (dds::has_signature(bytes)) {
        source.dds = std::move(bytes);
        return source;
    }
    auto& t = source.texture;
    t = atex::parse(bytes.data(), bytes.size());
    // A full member stores just the top level. A multi-mip reference is
    // already reduced. Never substitute a physically adjacent archive row.
    if ((!full && (fileId <= 1 || t.mips.size() > 1)) || (full && fileId == UINT32_MAX))
        return source;
    auto sibling = get_by_base_id(dat, full ? fileId + 1 : fileId - 1);
    if (!sibling || sibling == source.baseId || sibling > dat.mft_data_list.size()) return source;
    try {
        auto other = read(sibling);
        if (other.size() < 12 || !gw2atex::is_magic(other.data(), other.size()) ||
            (bytes[0] & 0xF9) != (other[0] & 0xF9) ||
            std::memcmp(bytes.data() + 1, other.data() + 1, 7)) return source;
        int w = other[8] | (other[9] << 8), h = other[10] | (other[11] << 8);
        if (full ? (w != 2*t.width || h != 2*t.height) : (2*w != t.width || 2*h != t.height))
            return source;
        auto paired = atex::parse(other.data(), other.size());
        if (paired.mips.empty() || paired.mips[0].width != w || paired.mips[0].height != h ||
            (full && paired.mips.size() != 1)) return source;
        source.baseId = sibling;
        t = std::move(paired);
    } catch (const std::exception&) {
        // An incomplete optional level must not erase a valid material.
    }
    return source;
}

// Does this texture's alpha channel act as GW2's alpha-test coverage mask?
//
// The game's opaque material (and normal-prepass) pixel shaders discard where the
// diffuse alpha is below 0.25 -- they spell it `saturate(2a) < 0.5`. Applying that
// blindly is unsafe: plenty of opaque materials ship a diffuse whose alpha is
// uniformly 0 because the shader variant they use never reads it, and cutting those
// out would erase the mesh. So require the alpha channel to genuinely partition the
// image: a real-but-minority set of texels below the threshold, and a solid majority
// above it. Fully-opaque maps (the common case) return false and cost nothing.
bool compute_alpha_cutout(const std::vector<uint8_t>& rgba) {
    if (rgba.size() < 4) return false;
    size_t n = rgba.size() / 4;
    size_t step = n > 65536 ? n / 65536 : 1;   // cap the scan at ~64k samples
    size_t below = 0, sampled = 0;
    for (size_t p = 0; p < n; p += step) {
        if (rgba[p * 4 + 3] < 64) below++;      // 64/255 ~= the 0.25 threshold
        sampled++;
    }
    if (sampled == 0) return false;
    double frac = static_cast<double>(below) / static_cast<double>(sampled);
    return frac > 0.005 && frac < 0.95;
}

// Which channels of the decoded RGBA actually carry information.
//
// The container format is only an upper bound: every BCn decode lands in an
// RGBA8888 buffer, and plenty of DXT5 diffuses ship a uniformly-opaque alpha, so
// "DXT5" alone would report RGBA for what is really an RGB texture. Measure it
// from the pixels instead, with one format-driven exception: a BC5/3Dc normal map
// stores only two channels and the decoder *synthesises* blue, so reporting RGB
// for it would be a lie about the file.
//
// Alpha counts as a channel only when it varies. A constant alpha -- all 255
// (opaque) or all 0 (the "shader never reads it" case that `compute_alpha_cutout`
// also guards against) -- carries nothing.
static std::string compute_channels(const std::vector<uint8_t>& rgba, bool isNormal) {
    if (rgba.size() < 4) return "";
    size_t n = rgba.size() / 4;
    size_t step = n > 65536 ? n / 65536 : 1;   // cap the scan at ~64k samples
    bool colored = false;
    uint8_t aMin = 255, aMax = 0;
    for (size_t p = 0; p < n; p += step) {
        const uint8_t* t = &rgba[p * 4];
        if (t[0] != t[1] || t[1] != t[2]) colored = true;
        aMin = std::min(aMin, t[3]);
        aMax = std::max(aMax, t[3]);
    }
    std::string ch = isNormal ? "RG" : (colored ? "RGB" : "R");
    if (aMin != aMax) ch += "A";
    return ch;
}

// The software preview needs RGBA pixels even for a DDS that Game 1:1
// can upload directly. The DDS parser validates all pitches and byte ranges.
// Keep the nearest available mip at or above the requested preview size.
static size_t preview_mip(const auto& mips, int maxEdge) {
    size_t level=0;
    if (maxEdge>0)
        while (level+1<mips.size() && int(std::max(mips[level+1].width,mips[level+1].height))>=maxEdge)
            ++level;
    return level;
}

static bool decode_dds(std::span<const uint8_t> bytes, ModelTextureCPU& out, int maxEdge) {
    auto ddsTex = dds::parse_texture_2d(bytes);
    if (!ddsTex) return false;
    const size_t level = preview_mip(ddsTex->mips,maxEdge);
    const auto& top = ddsTex->mips[level];
    out.width = int(top.width);
    out.height = int(top.height);
    out.mipCount = int(ddsTex->mips.size());
    out.isNormal = false;
    if (!ddsTex->block_compressed) {
        out.rgba = dds::rgba8_mip(bytes, *ddsTex, level);
        out.fmt = "DDS RGBA8";
        return true;
    }
    int format;
    switch (ddsTex->info.dxgi_format) {
    case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB: format = 22; break;
    case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB: format = 24; break;
    case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB: format = 26; break;
    case DXGI_FORMAT_BC4_UNORM: format = 27; break;
    case DXGI_FORMAT_BC5_UNORM: format = 31; out.isNormal = true; break;
    case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: format = 32; break;
    default: return false;
    }
    out.fmt = std::string("DDS ") + atex::format_name(format);
    auto surface = bytes.subspan(top.offset, top.row_pitch * ((top.height + 3) / 4));
    out.rgba = atex::decode_surface(format, surface.data(), surface.size(), out.width, out.height).rgba;
    return true;
}

bool decode_texture_by_fileid(Gw2Dat& dat, uint32_t fileId, ModelTextureCPU& out, int maxEdge) {
    try {
        auto source = load_texture_source(dat, fileId, !maxEdge && g_tex_full_res.load());
        if (!source.dds.empty()) {
            if (!decode_dds(source.dds, out, maxEdge)) return false;
        } else {
            const auto& t = source.texture;
            auto im = atex::decode(t, int(preview_mip(t.mips,maxEdge)));
            if (im.width <= 0 || im.height <= 0 || im.rgba.empty()) return false;
            out.width = im.width;
            out.height = im.height;
            out.fmt = t.fmt_name;
            out.mipCount = static_cast<int>(t.mips.size());
            out.rgba = std::move(im.rgba);
            out.isNormal = is_normal_format(t.fmt_name);
        }
        int edge=std::max(out.width,out.height);
        if (maxEdge>0 && edge>maxEdge) {
            auto scaled=resize_pimg_page({uint32_t(out.width),uint32_t(out.height),std::move(out.rgba)},
                                         std::max(1,out.width*maxEdge/edge),std::max(1,out.height*maxEdge/edge));
            out.width=int(scaled.width); out.height=int(scaled.height);
            out.rgba=std::move(scaled.rgba);
        }
        out.baseId = source.baseId;
        out.fileId = fileId;
        out.channels = compute_channels(out.rgba, out.isNormal);
        out.hasCutout = !out.isNormal && compute_alpha_cutout(out.rgba);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace castlemist::extract

// ---- public API (declared in castlemist/extract/entry_extractor.h) ----

using namespace castlemist::extract;

void set_texture_full_res(bool full) { g_tex_full_res.store(full); }
bool texture_full_res() { return g_tex_full_res.load(); }

#pragma once
#include "hero_surface.h"
#include "castlemist/extract/entry_extractor.h"
#include "castlemist/format/dds.h"
#include "castlemist/native/gw2_atex.hpp"
#include <dxgiformat.h>

namespace castlemist::ui::hero_surface {
// Exact reference, no adjacent mip guessing. DDS passthrough in ExtractedEntry
// must be decoded before CPU compositing. ATEX and PIMG already supply RGBA8.
inline Texture load(Gw2Dat& dat, uint32_t file, int maxSide = 2048) {
    Texture out;
    if (!file) return out;
    out.baseId=get_by_base_id(dat,file);
    if (!out.baseId || out.baseId>dat.mft_data_list.size()) return out;
    try {
        auto e=extract_entry(dat.file_info.file_path,dat.mft_data_list[out.baseId-1]);
        if (!e.is_image || !e.preview_width || !e.preview_height || e.preview_width>4096 || e.preview_height>4096) return out;
        int w=int(e.preview_width), h=int(e.preview_height);
        std::vector<uint8_t> px;
        if (auto d=dds::parse_texture_2d(e.decompressed)) {
            const auto& m=d->mips.front();
            if (!d->block_compressed) px=dds::rgba8_mip(e.decompressed,*d,0);
            else {
                int fmt=0;
                switch(d->info.dxgi_format) {
                case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB: fmt=22; break;
                case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB: fmt=24; break;
                case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB: fmt=26; break;
                case DXGI_FORMAT_BC4_UNORM: fmt=27; break;
                case DXGI_FORMAT_BC5_UNORM: fmt=31; break;
                case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: fmt=32; break;
                default: break;
                }
                if (fmt) {
                    auto data=std::span<const uint8_t>(e.decompressed).subspan(m.offset,m.row_pitch*((m.height+3)/4));
                    px=atex::decode_surface(fmt,data.data(),data.size(),w,h).rgba;
                }
            }
        } else if (e.preview_dxgi_format==DXGI_FORMAT_R8G8B8A8_UNORM || e.preview_dxgi_format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                   e.preview_dxgi_format==DXGI_FORMAT_B8G8R8A8_UNORM || e.preview_dxgi_format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                   e.preview_dxgi_format==DXGI_FORMAT_B8G8R8X8_UNORM) {
            if (e.preview_pitch<uint32_t(w)*4 || uint64_t(h-1)*e.preview_pitch+uint64_t(w)*4>e.preview_pixels.size()) return out;
            px.resize(size_t(w)*h*4);
            const bool bgra=e.preview_dxgi_format!=DXGI_FORMAT_R8G8B8A8_UNORM && e.preview_dxgi_format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
                auto p=e.preview_pixels.data()+size_t(y)*e.preview_pitch+4*x;
                auto q=px.data()+4*(size_t(y)*w+x);
                q[0]=p[bgra?2:0]; q[1]=p[1]; q[2]=p[bgra?0:2]; q[3]=e.preview_dxgi_format==DXGI_FORMAT_B8G8R8X8_UNORM?255:p[3];
            }
        }
        if (px.size()!=size_t(w)*h*4) return out;
        out.w=std::max(1,w*std::min(maxSide,std::max(w,h))/std::max(w,h));
        out.h=std::max(1,h*std::min(maxSide,std::max(w,h))/std::max(w,h));
        if(out.w==w && out.h==h) out.rgba=std::move(px);
        else {
            out.rgba.resize(size_t(out.w)*out.h*4);
            for(int y=0;y<out.h;++y) for(int x=0;x<out.w;++x)
                std::copy_n(px.data()+4*(size_t(y*h/out.h)*w+x*w/out.w),4,out.rgba.data()+4*(size_t(y)*out.w+x));
        }
    } catch(const std::exception&) { out.w=out.h=0; out.rgba.clear(); }
    return out;
}
} // namespace castlemist::ui::hero_surface

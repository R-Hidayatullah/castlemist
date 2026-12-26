/// Decode individual referenced PIMG pages; no material sibling probing.
#include "castlemist/extract/pimg.h"
#include "castlemist/native/gw2_atex.hpp"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/format/dds.h"
#include <dxgiformat.h>
#include <stdexcept>

namespace castlemist::extract {
// Area averaging in premultiplied space avoids black halos when shrinking
// transparent map overlays. Keep RGB values for fully transparent pixels.
PimgPixels resize_pimg_page(PimgPixels src, uint32_t w, uint32_t h) {
    if (!w || !h || w>8192 || h>8192 || !src.width || !src.height || src.width>8192 || src.height>8192 ||
        src.rgba.size()!=size_t(src.width)*src.height*4) throw std::runtime_error("invalid PIMG resize dimensions");
    if (src.width==w && src.height==h) return src;
    PimgPixels dst{w,h,std::vector<uint8_t>(size_t(w)*h*4)};
    for (uint32_t y=0;y<h;++y) {
        uint32_t y0=uint32_t(uint64_t(y)*src.height/h);
        uint32_t y1=std::max(y0+1,uint32_t(uint64_t(y+1)*src.height/h));
        for (uint32_t x=0;x<w;++x) {
            uint32_t x0=uint32_t(uint64_t(x)*src.width/w);
            uint32_t x1=std::max(x0+1,uint32_t(uint64_t(x+1)*src.width/w));
            uint64_t a=0,rgb[3]{},straight[3]{},n=0;
            for (uint32_t sy=y0;sy<y1;++sy) for (uint32_t sx=x0;sx<x1;++sx) {
                const auto* p=&src.rgba[(size_t(sy)*src.width+sx)*4];
                a+=p[3]; ++n;
                for (int k=0;k<3;++k) { rgb[k]+=uint64_t(p[k])*p[3]; straight[k]+=p[k]; }
            }
            auto* p=&dst.rgba[(size_t(y)*w+x)*4];
            for (int k=0;k<3;++k) p[k]=uint8_t(a?rgb[k]/a:straight[k]/n);
            p[3]=uint8_t((a+n/2)/n);
        }
    }
    return dst;
}

namespace {
int dds_format(uint32_t f) {
    switch (f) {
    case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB: return 22;
    case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB: return 24;
    case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB: return 26;
    case DXGI_FORMAT_BC4_UNORM: return 27;
    case DXGI_FORMAT_BC5_UNORM: return 31;
    case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: return 32;
    default: throw std::runtime_error("unsupported PIMG DDS page format");
    }
}

template<class Levels> size_t choose_mip(const Levels& levels, uint32_t target) {
    size_t chosen=0;
    for (size_t i=1;i<levels.size();++i) {
        if (uint32_t(std::max(levels[i].width,levels[i].height))<target) break;
        chosen=i;
    }
    return chosen;
}
}

PimgPixels decode_pimg_page(const std::string& path,const MftData& entry,uint32_t target) {
    target=std::clamp(target,1u,8192u);
    // Archive policy (fast/reference/compare and CRC) still applies to page reads.
    if(entry.size>64u*1024*1024) throw std::runtime_error("PIMG page stored size limit");
    auto bytes=cmp::decode_archive_bytes(read_entry_bytes(path,entry),entry.compression_flag!=0,64u*1024*1024);
    PimgPixels out;
    if (dds::has_signature(bytes)) {
        auto d=dds::parse_texture_2d(bytes);
        if (!d || d->mips.empty()) throw std::runtime_error("invalid PIMG DDS page");
        size_t i=choose_mip(d->mips,target);
        const auto& m=d->mips[i];
        if (!m.width || !m.height || m.width>8192 || m.height>8192) throw std::runtime_error("PIMG page dimensions");
        out.width=m.width; out.height=m.height;
        if (!d->block_compressed) out.rgba=dds::rgba8_mip(bytes,*d,i);
        else {
            auto im=atex::decode_surface(dds_format(d->info.dxgi_format),bytes.data()+m.offset,
                m.row_pitch*((m.height+3)/4),int(m.width),int(m.height));
            out.rgba=std::move(im.rgba);
        }
    } else {
        if (bytes.size()<12 || !gw2atex::is_magic(bytes.data(),bytes.size()))
            throw std::runtime_error("unsupported PIMG page texture");
        uint32_t w=bytes[8]|uint32_t(bytes[9])<<8, h=bytes[10]|uint32_t(bytes[11])<<8;
        if (!w || !h || w>8192 || h>8192) throw std::runtime_error("PIMG page dimensions");
        // Inflate the native chain, but convert only the selected mip to RGBA.
        // ATEX inflation can require reading earlier levels; no random-access
        // claim is made. No material sibling probing, no forced alpha conversion.
        auto tex=atex::parse(bytes.data(),bytes.size());
        if (tex.mips.empty()) throw std::runtime_error("empty PIMG page mip chain");
        auto im=atex::decode(tex,int(choose_mip(tex.mips,target)));
        out.width=uint32_t(im.width); out.height=uint32_t(im.height); out.rgba=std::move(im.rgba);
    }
    if (!out.width || !out.height || out.rgba.size()!=size_t(out.width)*out.height*4)
        throw std::runtime_error("invalid PIMG page pixels");
    const uint32_t edge=std::max(out.width,out.height);
    if (edge<=target) return out;
    const uint32_t w=std::max(1u,uint32_t(uint64_t(out.width)*target/edge));
    const uint32_t h=std::max(1u,uint32_t(uint64_t(out.height)*target/edge));
    return resize_pimg_page(std::move(out),w,h);
}

} // namespace castlemist::extract

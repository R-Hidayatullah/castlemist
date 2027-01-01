#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include "castlemist/native/gw2dat.h"

namespace castlemist::extract {

using MapClip = std::array<float, 4>; // left, top, right, bottom in local tile UV

struct PimgPage {
    uint32_t x = 0, y = 0, fileId = 0, flags = 0;
    uint32_t rgba = 0; // packed little endian RGBA
    bool raw = false;
    // The client uses flags bit 0 (not a null filename) for stripped solids.
    bool is_solid() const { return (flags & 1u) != 0; }
};
struct PimgView {
    uint32_t layer = 0, tileW = 0, tileH = 0, format = 0;
    uint32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
    uint32_t rawFormat = 0, strippedFormat = 0, diskFormat = 0;
    std::string label;
    std::vector<PimgPage> pages;
    uint32_t source_base = 0;
    std::vector<std::vector<MapClip>> clips; // only for registered world detail previews
    uint32_t width() const { return (maxX - minX + 1) * tileW; }
    uint32_t height() const { return (maxY - minY + 1) * tileH; }
};
struct PimgImage {
    std::vector<PimgView> views;
    uint32_t flags = 0;
};

// PGTB v3: layers, raw pages, stripped pages, flags. Pointer sizes follow
// the PF header. Validate complete arrays before walking them. Solid colors
// are BGRA; a missing file reference is not by itself evidence of a solid.
inline bool parse_pimg(std::span<const uint8_t> d, PimgImage& out) {
    out = {};
    auto fits = [&](size_t p, size_t n) { return p <= d.size() && n <= d.size() - p; };
    auto u16 = [&](size_t p) { return uint32_t(d[p]) | uint32_t(d[p+1]) << 8; };
    auto u32 = [&](size_t p) { return u16(p) | u16(p+2) << 16; };
    if (!fits(0,12) || d[0]!='P' || d[1]!='F' || std::memcmp(d.data()+8,"PIMG",4)) return false;
    const size_t ptr = (u16(2)&4) ? 8 : 4;
    size_t p = u16(6), end = 0;
    if (p < 12) return false;
    while (fits(p,16)) {
        const uint32_t size = u32(p+4);
        if (size < 8 || !fits(p+8,size)) return false;
        end = p+8+size;
        if (!std::memcmp(d.data()+p,"PGTB",4)) break;
        p = end;
    }
    if (!fits(p,16) || std::memcmp(d.data()+p,"PGTB",4) || u16(p+8)!=3) return false;
    const size_t start = p + u16(p+10), field = 4+ptr;
    if (start < p+16 || start > end || 3*field+4 > end-start) return false;
    auto in_chunk = [&](size_t q, size_t n) { return q >= start && q <= end && n <= end-q; };
    auto follow = [&](size_t q, size_t& target) {
        if (!in_chunk(q,ptr)) return false;
        uint64_t bits = u32(q);
        if (ptr==8) bits |= uint64_t(u32(q+4)) << 32;
        else if (bits & 0x80000000ull) bits |= 0xffffffff00000000ull;
        if (!bits) { target = 0; return true; }
        // Signed relative offset, with overflow-safe unsigned arithmetic.
        if (bits >> 63) {
            uint64_t distance = ~bits + 1;
            if (distance > q) return false;
            target = q - size_t(distance);
        } else {
            if (bits > end-q) return false;
            target = q + size_t(bits);
        }
        return in_chunk(target,1);
    };
    auto array = [&](size_t q, size_t stride, uint32_t limit, size_t& first, uint32_t& count) {
        if (!in_chunk(q,field)) return false;
        count = u32(q);
        if (count > limit) return false;
        if (!count) { first = 0; return true; }
        return follow(q+4,first) && first && count <= (end-first)/stride;
    };
    struct Layer { uint32_t rw,rh,w,h,rf,f,df; std::vector<PimgPage> raw, stripped; };
    size_t first; uint32_t count;
    if (!array(start,28,64,first,count) || !count) return false;
    std::vector<Layer> layers;
    for (uint32_t i=0;i<count;++i) {
        size_t q=first+28*i;
        layers.push_back({u32(q),u32(q+4),u32(q+8),u32(q+12),u32(q+16),u32(q+20),u32(q+24),{}, {}});
    }
    const size_t stride=20+ptr;
    for (unsigned list=0;list<2;++list) {
        if (!array(start+(list+1)*field,stride,500000,first,count)) return false;
        for (uint32_t i=0;i<count;++i) {
            size_t q=first+stride*i, ref;
            uint32_t layer=u32(q);
            if (layer>=layers.size() || !follow(q+12,ref)) return false;
            PimgPage page; page.x=u32(q+4); page.y=u32(q+8); page.raw=(list==0);
            if (ref) {
                if (!in_chunk(ref,6)) return false;
                uint32_t lo=u16(ref), hi=u16(ref+2);
                if (lo>=0x100 && hi>=0x100)
                    page.fileId=0xff00u*(hi-0x100u)+(lo-0x100u)+1;
            }
            page.flags=u32(q+12+ptr);
            uint32_t bgra=u32(q+16+ptr);
            page.rgba=(bgra&0xff00ff00u)|((bgra&0xffu)<<16)|((bgra>>16)&0xffu);
            (list==0 ? layers[layer].raw : layers[layer].stripped).push_back(page);
        }
    }
    PimgImage image; image.flags=u32(start+3*field);
    for (uint32_t i=0;i<layers.size();++i) {
        auto& l=layers[i];
        auto add=[&](const char* suffix,uint32_t w,uint32_t h,uint32_t f,const std::vector<PimgPage>& pages) {
            if (!w || !h || w>8192 || h>8192) return;
            // Raw and stripped lists are separate representations, potentially
            // with different dimensions/formats. Never mix them into one view.
            std::map<std::pair<uint32_t,uint32_t>,PimgPage> cells;
            for (const auto& pg:pages) cells[{pg.y,pg.x}]=pg;
            if (cells.empty()) return;
            PimgView v; v.layer=i; v.tileW=w; v.tileH=h; v.format=f;
            v.rawFormat=l.rf; v.strippedFormat=l.f; v.diskFormat=l.df;
            v.label="Layer "+std::to_string(i)+suffix;
            v.minX=v.minY=UINT32_MAX;
            for (const auto& item:cells) {
                const auto& pg=item.second;
                v.minX=std::min(v.minX,pg.x); v.maxX=std::max(v.maxX,pg.x);
                v.minY=std::min(v.minY,pg.y); v.maxY=std::max(v.maxY,pg.y);
                v.pages.push_back(pg);
            }
            // Bound coordinates before multiplying or converting to float.
            if ((uint64_t(v.maxX)-v.minX+1)*w>16777216 ||
                (uint64_t(v.maxY)-v.minY+1)*h>16777216) return;
            image.views.push_back(std::move(v));
        };
        if (!l.stripped.empty()) add(" (stripped)",l.w,l.h,l.f,l.stripped);
        if (!l.raw.empty()) add(" (raw)",l.rw?l.rw:l.w,l.rh?l.rh:l.h,l.rf?l.rf:l.f,l.raw);
    }
    if (image.views.empty()) return false;
    // The runtime selects stripped pages. Raw views are for inspection.
    std::stable_partition(image.views.begin(),image.views.end(),[](const PimgView& v) {
        return !v.pages.front().raw;
    });
    out=std::move(image); return true;
}

// Independent page pixels (never substitute material texture siblings).
struct PimgPixels {
    uint32_t width=0,height=0;
    std::vector<uint8_t> rgba;
};
// Target is the requested longest page edge. Select an available native mip
// at least that large, then downfilter if necessary. Throws on corrupt pages.
PimgPixels resize_pimg_page(PimgPixels src,uint32_t w,uint32_t h);
PimgPixels decode_pimg_page(const std::string& path,const MftData& entry,uint32_t target);

// Power-of-two request buckets avoid reloading at every wheel notch.
inline uint32_t pimg_page_target(double screenEdge,uint32_t nativeEdge) {
    uint32_t size=std::min(8u,nativeEdge);
    if (!size) return 0;
    while (size<nativeEdge && double(size)<screenEdge) size=std::min(nativeEdge,size*2);
    return size;
}

} // namespace castlemist::extract

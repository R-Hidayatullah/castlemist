#pragma once

#include "hero_art.h"
#include <algorithm>
#include <cstdint>
#include <span>
#include <iterator>
#include <vector>

namespace castlemist::ui::hero_surface {

struct Rect {
    int x, y, w, h;
    bool contains(int px, int py) const { return px >= x && py >= y && px < x+w && py < y+h; }
};
struct Texture {
    uint32_t baseId = 0;
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    bool ready() const { return w > 0 && h > 0 && rgba.size() == size_t(w)*h*4; }
};
inline constexpr int width = 1120, height = 800;
inline constexpr Rect viewport{468, 116, 420, 620};
inline constexpr Rect inventory{70, 166, 304, 552};
inline constexpr int cell = 72, gap = 4, columns = 4, rows = 7;
inline constexpr Rect search{70, 121, 233, 31};
// Indexed by CastleMist Slot (asserted in character_dialog.cpp), NOT the
// executable's native equipment enum. Zero-size means not on Equipment.
inline constexpr Rect slotRects[] = {
    {393, 608, 64, 64}, {393, 678, 64, 64}, {0,0,0,0}, {908, 116, 64, 64},
    {393, 116, 64, 64}, {0,0,0,0}, {0,0,0,0}, {393, 186, 64, 64},
    {393, 256, 64, 64}, {393, 326, 64, 64}, {393, 396, 64, 64}, {393, 466, 64, 64},
    {0,0,0,0}, {0,0,0,0}
};
inline constexpr bool equipmentSlot(unsigned i) {
    return i < std::size(slotRects) && (slotRects[i].w > 0 || i == 2);
}
inline constexpr unsigned displayedSlot(unsigned i) { return i == 2 ? 1 : i; }
inline constexpr bool sameEquipmentSlot(unsigned a, unsigned b) {
    return equipmentSlot(a) && equipmentSlot(b) && displayedSlot(a) == displayedSlot(b);
}
// No guessed weapon/back/appearance silhouettes. Keep the earlier armor
// candidates selectable (still unverified); every slot supports item icons.
inline constexpr uint32_t defaultSlotArt[] = {
    0, 0, 0, 0, 156297, 0, 0,
    156300, 156306, 156307, 156309, 156302, 0, 0
};
inline constexpr uint32_t pageArt = 784279;
inline int maxScroll(size_t count) {
    return std::max(0, int((count + columns - 1) / columns) - rows);
}
inline int indexAt(int x, int y, int scroll, size_t count) {
    if (!inventory.contains(x,y)) return -1;
    int dx=x-inventory.x, dy=y-inventory.y;
    int col=dx/(cell+gap), row=dy/(cell+gap);
    if (col>=columns || row>=rows || dx%(cell+gap)>=cell || dy%(cell+gap)>=cell) return -1;
    const auto i = size_t(scroll+row)*columns+col;
    return i<count ? int(i) : -1;
}
inline Rect itemRect(int i) { return {inventory.x+i%columns*(cell+gap), inventory.y+i/columns*(cell+gap), cell,cell}; }
inline Rect artworkRect(Rect r) {
    // Original 128px artwork with a 54px logical anchor.
    return {r.x - r.w*37/54, r.y - r.h*37/54, r.w*128/54, r.h*128/54};
}

struct Surface {
    int w,h;
    std::vector<uint32_t> pixels; // opaque 0x00RRGGBB, BI_RGB top-down
    Surface(int width, int height, uint32_t rgb) : w(width),h(height),pixels(size_t(w)*h,rgb) {}
    Rect clip(Rect r) const {
        int x0=std::clamp(r.x,0,w), y0=std::clamp(r.y,0,h);
        int x1=std::clamp(r.x+r.w,0,w), y1=std::clamp(r.y+r.h,0,h);
        return {x0,y0,std::max(0,x1-x0),std::max(0,y1-y0)};
    }
    void fill(Rect r,uint32_t rgb) {
        r=clip(r);
        for(int y=r.y;y<r.y+r.h;++y) std::fill_n(pixels.begin()+size_t(y)*w+r.x,r.w,rgb);
    }
    void frame(Rect r,uint32_t rgb) {
        fill({r.x,r.y,r.w,1},rgb); fill({r.x,r.y+r.h-1,r.w,1},rgb);
        fill({r.x,r.y,1,r.h},rgb); fill({r.x+r.w-1,r.y,1,r.h},rgb);
    }
    void blit(const Texture& t,Rect dst,Rect src,int opacity=255,Rect scissor={0,0,0,0}) {
        if (!t.ready() || dst.w<=0 || dst.h<=0 || src.w<=0 || src.h<=0 ||
            src.x<0 || src.y<0 || src.x+src.w>t.w || src.y+src.h>t.h) return;
        auto r=clip(dst);
        if(scissor.w>0 && scissor.h>0) {
            int x0=std::max(r.x,scissor.x), y0=std::max(r.y,scissor.y);
            int x1=std::min(r.x+r.w,scissor.x+scissor.w), y1=std::min(r.y+r.h,scissor.y+scissor.h);
            r={x0,y0,std::max(0,x1-x0),std::max(0,y1-y0)};
        }
        for(int y=r.y;y<r.y+r.h;++y) for(int x=r.x;x<r.x+r.w;++x) {
            const auto* p=t.rgba.data()+4*(size_t(src.y+(y-dst.y)*src.h/dst.h)*t.w+src.x+(x-dst.x)*src.w/dst.w);
            uint8_t c[]{p[0],p[1],p[2],uint8_t(unsigned(p[3])*std::clamp(opacity,0,255)/255)};
            auto& v=pixels[size_t(y)*w+x]; v=hero_art::over(v,c);
        }
    }
    void blit(const Texture& t,Rect dst,int opacity=255) { blit(t,dst,{0,0,t.w,t.h},opacity); }
    std::vector<uint8_t> cropRgba(Rect r) const {
        r=clip(r); std::vector<uint8_t> out(size_t(r.w)*r.h*4);
        size_t i=0;
        for(int y=r.y;y<r.y+r.h;++y) for(int x=r.x;x<r.x+r.w;++x) {
            auto v=pixels[size_t(y)*w+x]; out[i++]=uint8_t(v>>16); out[i++]=uint8_t(v>>8); out[i++]=uint8_t(v); out[i++]=255;
        }
        return out;
    }
};
} // namespace castlemist::ui::hero_surface

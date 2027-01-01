/// Legacy bounded bitmap path for non-interactive PIMG consumers.
#include "internal.h"
#include <dxgiformat.h>

namespace castlemist::extract {
std::string composite_pimg(const PimgView& a,Gw2Dat& dat,ExtractedEntry& result) {
    // Non-GUI bitmap compatibility only. GUI never enters this function.
    const uint32_t fullW=a.width(),fullH=a.height();
    const double scale=std::min(1.,2048./std::max(fullW,fullH));
    const uint32_t w=std::max(1u,uint32_t(fullW*scale)),h=std::max(1u,uint32_t(fullH*scale));
    result.preview_pixels.assign(size_t(w)*h*4,0);
    const uint32_t cols=a.maxX-a.minX+1,rows=a.maxY-a.minY+1;
    for (size_t index=0; index<a.pages.size(); ++index) {
        const auto& pg=a.pages[index];
        uint32_t x0=uint32_t(uint64_t(pg.x-a.minX)*w/cols),x1=uint32_t(uint64_t(pg.x-a.minX+1)*w/cols);
        uint32_t y0=uint32_t(uint64_t(pg.y-a.minY)*h/rows),y1=uint32_t(uint64_t(pg.y-a.minY+1)*h/rows);
        if (x0==x1 || y0==y1) continue;
        PimgPixels tile;
        try {
            if (!pg.is_solid()) {
                if (!pg.fileId) continue;
                uint32_t base=get_by_base_id(dat,pg.fileId);
                if (!base || base>dat.mft_data_list.size()) continue;
                tile=decode_pimg_page(dat.file_info.file_path,dat.mft_data_list[base-1],std::max(x1-x0,y1-y0));
                tile=resize_pimg_page(std::move(tile),x1-x0,y1-y0);
            } else {
                tile={x1-x0,y1-y0,std::vector<uint8_t>(size_t(x1-x0)*(y1-y0)*4)};
                for(size_t p=0;p<tile.rgba.size();p+=4)
                    for(int k=0;k<4;++k) tile.rgba[p+k]=uint8_t(pg.rgba>>(8*k));
            }
            auto copy = [&](const MapClip& r) {
                auto x = [&](float u) { return uint32_t(u*tile.width+.5f); };
                auto y = [&](float v) { return uint32_t(v*tile.height+.5f); };
                for (auto row=y(r[1]); row<y(r[3]); ++row)
                    std::memcpy(result.preview_pixels.data()+(size_t(y0+row)*w+x0+x(r[0]))*4,
                                tile.rgba.data()+(size_t(row)*tile.width+x(r[0]))*4,
                                (x(r[2])-x(r[0]))*4);
            };
            if (a.clips.empty()) copy({0,0,1,1});
            else for (const auto& r : a.clips[index]) copy(r);
        } catch (const std::exception&) { continue; }
    }
    result.preview_dxgi_format=DXGI_FORMAT_R8G8B8A8_UNORM;
    result.preview_width=w; result.preview_height=h; result.preview_pitch=w*4;
    result.preview_format_label="PIMG bitmap: "+a.label;
    return result.preview_format_label;
}
} // namespace castlemist::extract

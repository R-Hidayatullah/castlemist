#pragma once
#include "castlemist/extract/pimg.h"
#include "castlemist/extract/map_overlay.h"
#include <cmath>

namespace castlemist::gfx::detail {
struct PimgRect { double x0,y0,x1,y1; };
// Coordinates in screen pixels; same fit, pan and quarter-turn convention
// as the existing single-texture shader. Shared edges are transformed once
// mathematically, not by rounding each tile width separately.
struct PimgTransform {
    double width,height,clientW,clientH,scale,centerX,centerY;
    int quarter;
    PimgTransform(double w,double h,int cw,int ch,double zoom,double panX,double panY,int q)
        : width(w),height(h),clientW(std::max(1,cw)),clientH(std::max(1,ch)),
          scale(zoom*std::min(clientW/((q%2)?h:w),clientH/((q%2)?w:h))),
          centerX(clientW*(0.5-panX*zoom)),centerY(clientH*(0.5-panY*zoom)),quarter(q) {}
    PimgRect rect(double x0,double y0,double x1,double y1) const {
        x0=(x0-width*.5)*scale; x1=(x1-width*.5)*scale;
        y0=(y0-height*.5)*scale; y1=(y1-height*.5)*scale;
        switch(quarter) {
        case 1: return {centerX+y0,centerY-x1,centerX+y1,centerY-x0};
        case 2: return {centerX-x1,centerY-y1,centerX-x0,centerY-y0};
        case 3: return {centerX-y1,centerY+x0,centerX-y0,centerY+x1};
        default: return {centerX+x0,centerY+y0,centerX+x1,centerY+y1};
        }
    }
    PimgRect page(const extract::PimgView& v,const extract::PimgPage& p, unsigned span=1) const {
        double x=double(p.x-v.minX)*v.tileW,y=double(p.y-v.minY)*v.tileH;
        return rect(x,y,x+span*v.tileW,y+span*v.tileH);
    }
    PimgRect continent(const extract::PimgView& v, unsigned units, extract::MapPoint p) const {
        const double x = double(p.x)/units - double(v.minX)*v.tileW;
        const double y = double(p.y)/units - double(v.minY)*v.tileH;
        return rect(x, y, x, y);
    }
    bool visible(const PimgRect& r) const { return r.x1>0 && r.y1>0 && r.x0<clientW && r.y0<clientH; }
};
} // namespace castlemist::gfx::detail

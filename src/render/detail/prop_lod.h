#pragma once
#include "detail/map_fly.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace castlemist::render {

// Distant fly props often have thousands of triangles even at their lowest
// authored LOD. Cluster nearby vertices and keep a real vertex (with its AO
// and normal) per occupied cell. The extra ranges reuse the original VB.
inline std::vector<uint32_t> cluster_prop(std::span<const MapVtx> verts,
                                          std::span<const uint32_t> source, int cells) {
    if (source.empty() || verts.empty() || cells<2 || cells>32) return {};
    Vec3 lo{1e30f,1e30f,1e30f}, hi{-1e30f,-1e30f,-1e30f};
    for (const auto& v:verts) {
        if (!std::isfinite(v.px) || !std::isfinite(v.py) || !std::isfinite(v.pz)) return {};
        lo={std::min(lo.x,v.px),std::min(lo.y,v.py),std::min(lo.z,v.pz)};
        hi={std::max(hi.x,v.px),std::max(hi.y,v.py),std::max(hi.z,v.pz)};
    }
    auto coord=[&](float x,float a,float b) {
        return int(std::clamp((x-a)/std::max(b-a,1e-5f),0.f,1.f)*(cells-1)+.5f);
    };
    std::vector<uint32_t> reps(size_t(cells)*cells*cells,UINT32_MAX), remap(verts.size());
    for (uint32_t i=0;i<verts.size();++i) {
        const auto& v=verts[i];
        int x=coord(v.px,lo.x,hi.x), y=coord(v.py,lo.y,hi.y), z=coord(v.pz,lo.z,hi.z);
        auto& rep=reps[(z*cells+y)*cells+x];
        if (rep==UINT32_MAX) rep=i;
        remap[i]=rep;
    }
    std::vector<uint32_t> out;
    for (size_t i=0;i+2<source.size();i+=3) {
        if (source[i]>=verts.size() || source[i+1]>=verts.size() || source[i+2]>=verts.size()) continue;
        auto a=remap[source[i]], b=remap[source[i+1]], c=remap[source[i+2]];
        if (a==b || b==c || c==a) continue;
        out.push_back(a); out.push_back(b); out.push_back(c);
    }
    return out;
}

} // namespace castlemist::render

#pragma once

#include "castlemist/extract/terrain.h"
#include "detail/math.h"

#include <algorithm>
#include <vector>

namespace castlemist::render {

struct TerrainStats {
    unsigned chunks=0, draws=0, triangles=0;
};

bool upload_terrain(const MapTerrainSurface& grid);
void clear_terrain();
TerrainStats draw_terrain(const Mat4& vp, Vec3 eye, float focalPixels, float exposure,
                          bool textured, bool fly, bool wire);

// Every LOD uses every vertex on all four outer edges, so two independently
// selected LODs cannot open cracks. Fan only the cells touching an outer edge.
inline std::vector<uint16_t> terrain_indices(int lod) {
    constexpr int n=MapTerrainSurface::tiles, pitch=n+1;
    const int step=1<<lod;
    std::vector<uint16_t> indices;
    auto tri=[&](int a,int b,int c) {
        indices.push_back(uint16_t(a)); indices.push_back(uint16_t(b)); indices.push_back(uint16_t(c));
    };
    for (int y=0;y<n;y+=step)
        for (int x=0;x<n;x+=step) {
            int a=y*pitch+x, b=a+step, c=a+pitch*step, d=c+step;
            if (step==1 || (x && y && x+step<n && y+step<n)) {
                tri(a,c,b); tri(b,c,d);
                continue;
            }
            auto edge=[&](int start,int delta,bool outer) {
                const int stride=outer ? 1 : step;
                for (int k=0;k<step;k+=stride)
                    tri((a+d)/2,start+k*delta,start+(k+stride)*delta);
            };
            edge(a,pitch,x==0); edge(c,1,y+step==n);
            edge(d,-pitch,x+step==n); edge(b,-1,y==0);
        }
    return indices;
}

inline int terrain_lod(Vec3 center, Vec3 half, Vec3 eye, float focalPixels, float farDistance,
                       const float planes[6][4]) {
    for (int i=0;i<6;++i) {
        const auto* p=planes[i];
        float r=std::abs(p[0])*half.x+std::abs(p[1])*half.y+std::abs(p[2])*half.z;
        if (center.x*p[0]+center.y*p[1]+center.z*p[2]+p[3] < -r) return -1;
    }
    Vec3 d=sub(center,eye);
    d={std::max(0.f,std::abs(d.x)-half.x),std::max(0.f,std::abs(d.y)-half.y),
       std::max(0.f,std::abs(d.z)-half.z)};
    const float dist2=dot(d,d);
    if (dist2>farDistance*farDistance) return -1;
    const float pixels=2*std::max(half.x,half.y)*focalPixels/std::sqrt(std::max(dist2,1.f));
    return pixels>192 ? 0 : pixels>96 ? 1 : pixels>48 ? 2 : 3;
}

// The orbit rotates the scene about its centre. Undo that rotation on the
// camera for distance-based LOD, leaving height sampling in map coordinates.
inline Vec3 orbit_eye(Vec3 center, float distance, const Mat4& rotation) {
    return {center.x-distance*rotation.m[2],center.y-distance*rotation.m[6],
            center.z-distance*rotation.m[10]};
}

} // namespace castlemist::render

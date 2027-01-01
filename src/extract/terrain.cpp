/// MAPC height samples, trn v14/v15 material tables and PIMG page bindings.
#include "internal.h"
#include "castlemist/core/packfile.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <cmath>
#include <cstring>
#include <map>

namespace castlemist::extract {

std::shared_ptr<MapTerrainSurface> build_terrain_grid(const model::Extractor::MapTerrain& t) {
    constexpr auto side = MapTerrainSurface::tiles;
    const size_t n = t.heights.size();
    if (!t.present || n < 4 || n > 16u*1024*1024) return {};
    auto grid = std::make_shared<MapTerrainSurface>();
    auto& g = *grid;
    // Source blocks are independent of the 32-tile GPU LOD grid. Validate
    // their declared dimensions and padded sample count instead of a whitelist.
    const uint32_t native = t.vertsPerChunkSide ? t.vertsPerChunkSide : side;
    const uint32_t cols = t.dimX / native, rows = t.dimY / native;
    const uint64_t blocks = uint64_t(cols) * rows;
    const uint32_t pitch = blocks ? uint32_t(std::sqrt(double(n / blocks))) : 0;
    if (blocks && !(t.dimX % native) && !(t.dimY % native) && pitch > native &&
        pitch-native <= 3 && blocks*pitch*pitch == n) {
        if (t.dimX >= 16384 || t.dimY >= 16384) return {};
        g.sourceChunkTiles = native;
        // Fully padded blocks store one neighbour on either side of the
        // shared vertices. Take shared edges once.
        const unsigned border = (pitch - native - 1) / 2;
        g.width = t.dimX+1;
        g.height = t.dimY+1;
        g.heights.resize(size_t(g.width)*g.height);
        for (unsigned y=0; y<rows; ++y)
            for (unsigned x=0; x<cols; ++x) {
                const float* block = t.heights.data() + (size_t(y)*cols+x)*pitch*pitch + border*(pitch+1);
                for (unsigned j=0; j<native+(y+1==rows); ++j)
                    std::copy_n(block+j*pitch, native+(x+1==cols),
                                g.heights.data()+size_t(y*native+j)*g.width+x*native);
            }
    } else {
        const auto size = uint32_t(std::sqrt(double(n)));
        if (size_t(size)*size != n) return {};
        g.width = g.height = size;
        g.heights = t.heights;
    }
    float w = t.rect[2]-t.rect[0], h = t.rect[3]-t.rect[1];
    if (t.hasRect && std::isfinite(w) && std::isfinite(h) && w>0 && h>0) {
        g.x0 = t.rect[0]; g.y0 = t.rect[1];
    } else {
        g.x0 = g.y0 = -3072; w = h = 6144;
    }
    g.dx = w/(g.width-1); g.dy = h/(g.height-1);
    if (!(g.dx>0 && g.dy>0)) return {};
    // Reject non-finite/sentinel samples without clipping real mountain ranges.
    for (auto& z : g.heights) if (!std::isfinite(z) || std::abs(z)>1e6f) z=0;
    g.minZ = g.maxZ = g.heights[0];
    for (uint32_t y=0; y<g.height-1; y+=side)
        for (uint32_t x=0; x<g.width-1; x+=side) {
            auto& c = g.chunks.emplace_back();
            c.x=x; c.y=y;
            c.minZ = c.maxZ = g.heights[y*g.width+x];
            for (uint32_t j=y; j<=std::min(y+side,g.height-1); ++j)
                for (uint32_t i=x; i<=std::min(x+side,g.width-1); ++i) {
                    float z=g.heights[j*g.width+i];
                    c.minZ=std::min(c.minZ,z); c.maxZ=std::max(c.maxZ,z);
                }
            g.minZ=std::min(g.minZ,c.minZ); g.maxZ=std::max(g.maxZ,c.maxZ);
        }
    return grid;
}

bool sample_terrain_height(const MapTerrainSurface& g, float wx, float wy, float& out) {
    float x=(wx-g.x0)/g.dx, y=(wy-g.y0)/g.dy;
    if (!(x>=0 && y>=0 && x<=g.width-1 && y<=g.height-1)) return false;
    // TRN stores row zero at max world Y. Keep source order for PIMG pages.
    y = float(g.height-1)-y;
    auto i=uint32_t(x), j=uint32_t(y);
    auto row = [&](unsigned r) {
        const float* p=g.heights.data()+r*g.width;
        return std::lerp(p[i],p[std::min(i+1,g.width-1)],x-i);
    };
    out=std::lerp(row(j),row(std::min(j+1,g.height-1)),y-j);
    return true;
}

namespace {
struct Table {
    std::vector<TerrainSource>& sources;
    std::map<uint64_t,uint32_t> slots;
    uint32_t add(Gw2Dat& dat, uint32_t file, bool solid=false, uint32_t color=0) {
        if (!solid && !file) return 0;
        const uint64_t key=solid ? (1ull<<32)|color : file;
        if (auto it=slots.find(key); it!=slots.end()) return it->second;
        // D3D11 texture array limit, reserving two fallback slices.
        if (sources.size()>=2046) return 0;
        TerrainSource src;
        if (solid) src.rgba=color;
        else {
            auto base=get_by_base_id(dat,file);
            if (!base || base>dat.mft_data_list.size()) return 0;
            src.fileId=file;
            src.entry=dat.mft_data_list[base-1];
        }
        sources.push_back(src);
        return slots[key]=uint32_t(sources.size());
    }
};

PimgImage load_pages(Gw2Dat& dat,uint32_t id) {
    PimgImage image;
    uint32_t base=get_by_base_id(dat,id);
    if (!base || base>dat.mft_data_list.size()) return image;
    const auto& e=dat.mft_data_list[base-1];
    constexpr unsigned limit=32u*1024*1024;
    if (e.size>limit) return image;
    try {
        auto bytes=cmp::decode_archive_payload_with_policy(read_entry_bytes(dat.file_info.file_path,e),e.extra_bytes(),limit);
        parse_pimg(bytes,image);
    } catch (const std::exception&) {} // Missing controls must not hide the heightfield.
    return image;
}

// FlagsPair is a chunk coordinate in a layer, not a PGTB page coordinate.
// On 355223 a 512px page holds 4x4 128px control maps. Keep absolute PGTB
// coordinates even for sparse layers. parse_pimg lists stripped views first.
TerrainPage page_at(const PimgImage& image,uint32_t layer,uint32_t x,uint32_t y,
                    Table& table,Gw2Dat& dat) {
    for (const auto& v:image.views) {
        if (v.layer!=layer) continue;
        const auto nx=std::max(1u,v.tileW/128), ny=std::max(1u,v.tileH/128);
        auto key=std::pair{y/ny,x/nx};
        auto it=std::lower_bound(v.pages.begin(),v.pages.end(),key,[](const PimgPage& p,auto k) {
            return std::pair{p.y,p.x}<k;
        });
        if (it==v.pages.end() || it->y!=key.first || it->x!=key.second) continue;
        auto slice=table.add(dat,it->fileId,it->is_solid(),it->rgba);
        if (slice) return {slice,float(x%nx)/nx,float(y%ny)/ny,1.f/nx,1.f/ny};
    }
    return {};
}
} // namespace

void bind_terrain_materials(MapTerrainSurface& g,const std::vector<uint8_t>& bytes,Gw2Dat& dat) {
    core::PackfileHeader header;
    if (!core::read_header(bytes,header) || header.header_size<12) return;
    core::PackfileReader r(bytes,header.pointer_size);
    const size_t ptr=r.pointer_size(), arr=r.array_ptr_size();
    for (const auto& chunk:core::chunks(bytes)) {
        if (std::memcmp(chunk.name,"trn\0",4) || (chunk.version!=14 && chunk.version!=15)) continue;
        const size_t end=chunk.end, root=chunk.root;
        auto fits=[&](size_t p,size_t n){return p>=root && p<=end && n<=end-p;};
        auto file=[&](size_t p){return fits(r.deref(p),6) ? r.fileref(p) : 0u;};
        auto array=[&](size_t p,size_t stride,size_t& base) {
            base=r.deref(p+4);
            uint32_t n=r.u32(p);
            return fits(base,1) && n<=(end-base)/stride ? n : 0u;
        };
        if (!fits(root,12+3*arr+ptr) || r.u32(root)!=g.width-1 || r.u32(root+4)!=g.height-1) return;
        const size_t m=r.deref(root+12+3*arr);
        if (!fits(m,ptr+3*arr)) return;
        const size_t texSize=20+ptr, matSize=ptr+4+2*arr, stride=3+3*matSize+ptr;
        size_t tex,records;
        uint32_t nt=array(m+ptr+arr,texSize,tex);
        uint32_t count=array(m+ptr+2*arr,stride,records);
        if (!nt || !count) return;
        // Older maps have one material per 32-tile patch. A larger native
        // block may instead share one material across its GPU patches.
        // Do not guess a layout when neither count matches.
        const uint32_t native = g.sourceChunkTiles;
        if (!native) return;
        const uint32_t cols=(g.width-1)/native, rows=(g.height-1)/native;
        const bool perNative = count!=g.chunks.size() && native%MapTerrainSurface::tiles==0 &&
            !( (g.width-1)%native || (g.height-1)%native ) &&
            uint64_t(cols)*rows==count;
        if (count!=g.chunks.size() && !perNative) return;
        const uint32_t split=perNative ? native/MapTerrainSurface::tiles : 1;
        g.pimgFileId=file(m);
        g.path=dat.file_info.file_path;
        auto image=load_pages(dat,g.pimgFileId);
        Table pages{g.pages,{}}, details{g.details,{}};
        constexpr uint32_t color[]={809947586,816383929,822820272,829256615};
        constexpr uint32_t normal[]={869812410,1017848299,1165884188,1313920077};
        for (size_t i=0;i<g.chunks.size();++i) {
            auto& c=g.chunks[i];
            const size_t materialIndex=perNative ? size_t(c.y/native)*cols+c.x/native : i;
            if (materialIndex>=count) continue;
            const size_t rec=records+materialIndex*stride;
            // Prefer the high material, falling back to the low material.
            size_t mat=rec+3;
            if (!file(mat)) mat+=matSize;
            size_t indices;
            auto n=array(mat+ptr+4+arr,4,indices);
            if (!n || n>64) continue;
            c.material=file(mat);
            auto tiling=r.u8(rec+1);
            c.repeats=float(tiling ? tiling : 8)/float(split);
            for (unsigned j=0;j<n;++j) {
                uint32_t index=r.u32(indices+4*j);
                if (index>=nt) continue;
                const size_t p=tex+index*texSize;
                uint32_t token=r.u32(p), flags=r.u32(p+4);
                if (flags & 4) {
                    if (token!=806294242 && token!=805563772) continue;
                    auto& page=token==806294242 ? c.blend : c.modx;
                    page=page_at(image,r.u32(p+16+ptr),r.u32(p+8+ptr),r.u32(p+12+ptr),pages,dat);
                    if (page.slice && split>1)
                        page=terrain_subpage(page,(c.x/MapTerrainSurface::tiles)%split,
                                                  (c.y/MapTerrainSurface::tiles)%split,split);
                } else if (flags & 1) {
                    for (int k=0;k<4;++k) {
                        if (token==color[k]) c.colors[k]=details.add(dat,file(p+8));
                        if (token==normal[k]) c.normals[k]=details.add(dat,file(p+8));
                    }
                }
            }
        }
        return;
    }
}
} // namespace castlemist::extract

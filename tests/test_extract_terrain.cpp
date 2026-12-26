#include "test_framework.h"
#include "internal.h"

#include <limits>

using namespace castlemist;

CM_TEST(terrain, shared_grid_border_and_zone_sampling) {
    model::Extractor::MapTerrain t;
    t.present=t.hasRect=true;
    t.dimX=64; t.dimY=32;
    t.rect[2]=640; t.rect[3]=320;
    for (int b=0;b<2;++b)
        for (int y=-1;y<=33;++y)
            for (int x=-1;x<=33;++x)
                t.heights.push_back(float((x+32*b)*300+y));
    auto g=extract::build_terrain_grid(t);
    CHECK(g);
    CHECK_EQ(g->width,65u);
    CHECK_EQ(g->height,33u);
    CHECK_EQ(g->chunks.size(),size_t(2));
    CHECK_EQ(g->heights.front(),0.f);
    CHECK_EQ(g->heights.back(),19232.f);
    CHECK_EQ(g->chunks[0].maxZ,9632.f);
    CHECK_EQ(g->chunks[1].minZ,9600.f);
    float h=0;
    CHECK(extract::sample_terrain_height(*g,315,15,h));
    CHECK_NEAR(h,9451.5f,.01f);
    CHECK(extract::sample_terrain_height(*g,640,320,h));
    CHECK_EQ(h,19232.f);
    CHECK_FALSE(extract::sample_terrain_height(*g,641,320,h));
    CHECK_FALSE(extract::sample_terrain_height(*g,std::numeric_limits<float>::quiet_NaN(),0,h));
    t.heights.pop_back();
    CHECK_FALSE(extract::build_terrain_grid(t));
}

CM_TEST(terrain, packed_material_indices_and_bounded_references) {
    for (size_t ptr:{4u,8u}) {
        const size_t root=28, arr=4+ptr, m=100, tex=200, rec=320, idx=500;
        std::vector<uint8_t> b(540);
        auto put=[&](size_t pos,uint64_t bits,size_t n=4) {
            for (size_t i=0;i<n;++i) b.at(pos+i)=uint8_t(bits>>(8*i));
        };
        auto rel=[&](size_t pos,size_t target){put(pos,target-pos,ptr);};
        auto array=[&](size_t pos,size_t count,size_t data){put(pos,count);rel(pos+4,data);};
        std::memcpy(b.data(),"PF",2);
        put(2,ptr==8 ? 5 : 1,2); put(6,12,2);
        std::memcpy(b.data()+8,"mapctrn",7);
        put(16,b.size()-20); put(20,ptr==8 ? 15 : 14,2); put(22,16,2);
        put(root,32); put(root+4,32); rel(root+12+3*arr,m);
        put(170,0x01000101); // fileId 2
        rel(m,170);
        array(m+ptr+arr,2,tex); array(m+ptr+2*arr,1,rec);
        put(tex,829256615); put(tex+4,1); rel(tex+8,170); // colord
        size_t other=tex+20+ptr;
        put(other,869812410); put(other+4,1); rel(other+8,170); // normal
        put(rec+1,4,1);
        rel(rec+3,170); array(rec+3+ptr+4+arr,3,idx);
        put(idx,1); put(idx+4,UINT32_MAX); put(idx+8,0);

        Gw2Dat dat;
        dat.mft_file_id_data_list.push_back({2,1});
        dat.mft_data_list.resize(1);
        auto bind=[&] {
            MapTerrainSurface g;
            g.width=g.height=33;
            g.chunks.emplace_back();
            extract::bind_terrain_materials(g,b,dat);
            return g;
        };
        auto g=bind();
        CHECK_EQ(g.pimgFileId,2u);
        CHECK_EQ(g.details.size(),size_t(1));
        CHECK_EQ(g.chunks.front().colors[3],1u);
        CHECK_EQ(g.chunks.front().normals[0],1u);
        CHECK_EQ(g.chunks.front().repeats,4u);
        CHECK_EQ(g.chunks.front().blend.slice,0u);
        put(16,idx-20); // index array now outside trn, still inside the file
        CHECK(bind().details.empty());
        put(16,UINT32_MAX);
        CHECK(bind().details.empty());
    }
}

#include "test_framework.h"
#include "internal.h"
#include "topography_models.h"

#include <limits>

using namespace castlemist;

CM_TEST(terrain, zone_grid_decodes_dense_cells_runs_variants_and_collision_transforms) {
    const auto schema = nlohmann::json::parse(R"({
        "fileTypes":{"mapc":{"parm":{"0":"Bounds"},"zon2":{"22":"Zones"},"havk":{"16":"Collision"}}},
        "types":{
            "Bounds":{"fields":[{"name":"rect","kind":"float4"}]},
            "Zones":{"fields":[{"name":"zoneDefArray","kind":"array_ptr","element":{"struct":"Def"}},
                               {"name":"zoneArray","kind":"array_ptr","element":{"struct":"Zone"}}]},
            "Def":{"fields":[{"name":"token","kind":"dword"},
                             {"name":"layerDefArray","kind":"array_ptr","element":{"struct":"Layer"}}]},
            "Layer":{"fields":[{"name":"modelArray","kind":"array_ptr","element":{"struct":"Model"}}]},
            "Model":{"fields":[{"name":"filename","kind":"filename"}]},
            "Zone":{"fields":[{"name":"vertRect","kind":"dword4"},{"name":"defToken","kind":"dword"},
                              {"name":"flags","kind":"array_ptr"},{"name":"encodeData","kind":"array_ptr"}]},
            "Collision":{"fields":[{"name":"zoneModels","kind":"array_ptr","element":{"struct":"Transform"}}]},
            "Transform":{"fields":[{"name":"scale","kind":"float"},{"name":"translate","kind":"float3"},
                                   {"name":"rotate","kind":"float3"}]}
        }})");
    std::vector<uint8_t> b(260);
    auto put = [&](size_t offset, uint32_t v) { std::memcpy(b.data()+offset,&v,4); };
    auto array = [&](size_t at, uint32_t count, uint32_t dest) {
        put(at,count);
        put(at+4,dest-at-4);
    };
    auto chunk = [&](size_t at, const char* name, unsigned version, size_t end) {
        std::memcpy(b.data()+at,name,4);
        put(at+4,end-at-8);
        put(at+8,version | (16u<<16));
    };
    std::memcpy(b.data(),"PF",2);
    b[2]=1; b[6]=12;
    std::memcpy(b.data()+8,"mapc",4);
    chunk(12,"parm",0,44);
    chunk(44,"zon2",22,208);
    array(60,1,76); array(68,2,120);
    put(76,123); array(80,1,88); array(88,2,96);
    put(96,8); put(100,12);
    put(104,0x01000100); put(112,0x01000101); // file IDs 1 and 2
    put(128,3); put(132,1); put(136,123); array(140,3,192);
    put(160,1); put(164,5); put(168,2); put(172,123);
    array(176,6,196); array(184,1,204);
    const uint8_t flags[] = {0x11,0,0x13,0, 2,0x13,1,0,2,0x11};
    std::memcpy(b.data()+192,flags,sizeof(flags));
    chunk(208,"havk",16,260);
    array(224,1,232);
    const float transform[] = {1.5f,8,-3,-80,0,0,1.25f};
    std::memcpy(b.data()+232,transform,sizeof(transform));

    const auto zones = model::Extractor(b,schema).parseMapZones();
    CHECK_EQ(zones.size(),6u);
    CHECK(zones[0].hasTransform);
    CHECK_EQ(zones[0].fileId,1u);
    CHECK_EQ(zones[0].pos[2],-80.f);
    CHECK_EQ(zones[0].rot[2],1.25f);
    CHECK_EQ(zones[0].scale,1.5f);
    CHECK_EQ(zones[1].fileId,2u);
    CHECK_EQ(zones[1].pos[0],96.f);
    CHECK_EQ(zones[2].pos[0],0.f);
    CHECK_EQ(zones[3].fileId,2u);
    CHECK_EQ(zones[3].pos[0],48.f);
    CHECK_EQ(zones[4].pos[0],144.f);
    CHECK_EQ(zones[5].fileId,1u);
    CHECK_EQ(zones[5].pos[1],48.f);
    // A second zone at the same cell makes a collision association ambiguous.
    put(160,0); put(168,1);
    const auto overlap = model::Extractor(b,schema).parseMapZones();
    CHECK_EQ(overlap.size(),6u);
    CHECK_FALSE(overlap[0].hasTransform);
    CHECK_FALSE(overlap[2].hasTransform);
}

CM_TEST(terrain, visual_topography_respects_placement_winding_and_height_order) {
    using namespace extract::topography;
    VisualModels meshes;
    auto& model = meshes.models.emplace_back();
    // Two overlapping triangles with opposite winding, like a double-sided canopy.
    model.vertices = {{0,0,-1},{2,0,-1},{0,2,-1}, {0,0,-5},{2,0,-5},{0,2,-5}};
    model.indices = {0,1,2, 3,5,4};
    auto& in = model.instances.emplace_back();
    in.pos[0] = 12;
    in.pos[1] = 22;
    in.pos[2] = -100;
    in.scale = 2;
    in.layer = 3;

    Options options;
    options.gap = 8;
    const std::vector<float> empty(16,std::numeric_limits<float>::quiet_NaN());
    Surface top{4,4,10,20,2,2,options,nullptr,empty};
    meshes.sample(top);
    CHECK(std::isnan(top.samples[0]));
    CHECK_EQ(top.samples[5],110);
    CHECK_EQ(top.samples[10],110);
    CHECK(std::isnan(top.samples[15]));
    Surface below{4,4,10,20,2,2,options,&top.samples,empty};
    meshes.sample(below);
    CHECK_EQ(below.samples[5],102);
    options.gap = 9;
    below.samples = empty;
    meshes.sample(below);
    CHECK(std::isnan(below.samples[5]));
}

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
    CHECK_NEAR(h,9480.5f,.01f);
    CHECK(extract::sample_terrain_height(*g,640,320,h));
    CHECK_EQ(h,19200.f);
    CHECK_FALSE(extract::sample_terrain_height(*g,641,320,h));
    CHECK_FALSE(extract::sample_terrain_height(*g,std::numeric_limits<float>::quiet_NaN(),0,h));
    t.heights.pop_back();
    CHECK_FALSE(extract::build_terrain_grid(t));
}

CM_TEST(terrain, comosus_64_tile_native_blocks_keep_32_tile_gpu_patches) {
    model::Extractor::MapTerrain t;
    t.present=t.hasRect=true;
    t.dimX=832; t.dimY=704; t.vertsPerChunkSide=64;
    t.rect[0]=-18432; t.rect[1]=-15360;
    t.rect[2]=21504; t.rect[3]=18432;
    for (int by=0;by<11;++by)
        for (int bx=0;bx<13;++bx)
            for (int y=-1;y<=65;++y)
                for (int x=-1;x<=65;++x)
                    t.heights.push_back(float(bx*64+x+1000*(by*64+y)));
    CHECK_EQ(t.heights.size(),size_t(641927));
    auto g=extract::build_terrain_grid(t);
    CHECK(g);
    CHECK_EQ(g->sourceChunkTiles,64u);
    CHECK_EQ(g->width,833u); CHECK_EQ(g->height,705u);
    CHECK_EQ(g->heights.size(),size_t(587265));
    CHECK_EQ(g->chunks.size(),size_t(572));
    CHECK_EQ(g->dx,48.f); CHECK_EQ(g->dy,48.f);
    for (uint32_t y=0;y<g->height;++y)
        for (uint32_t x=0;x<g->width;++x)
            CHECK_EQ(g->heights[size_t(y)*g->width+x],float(x+1000*y));
    float h=0;
    CHECK(extract::sample_terrain_height(*g,-18432+63.5f*48,-15360+64.5f*48,h));
    CHECK_EQ(h,639563.5f);
    t.heights.pop_back();
    CHECK_FALSE(extract::build_terrain_grid(t));
}

CM_TEST(terrain, declared_block_sizes_are_independent_of_draw_patches) {
    for (uint32_t side : {16u, 48u, 96u, 128u}) {
        model::Extractor::MapTerrain t;
        t.present = t.hasRect = true;
        t.vertsPerChunkSide = side;
        t.rect[2] = float(t.dimX = side*2);
        t.rect[3] = float(t.dimY = side);
        for (int block = 0; block < 2; ++block)
            for (int y = -1; y <= int(side)+1; ++y)
                for (int x = -1; x <= int(side)+1; ++x)
                    t.heights.push_back(float(block*int(side)+x+1000*y));
        auto grid = extract::build_terrain_grid(t);
        CHECK(grid);
        CHECK_EQ(grid->sourceChunkTiles, side);
        CHECK_EQ(grid->width, 2*side+1);
        CHECK_EQ(grid->height, side+1);
        CHECK_EQ(grid->chunks.size(), size_t((2*side+31)/32)*((side+31)/32));
        for (uint32_t y = 0; y <= side; ++y)
            for (uint32_t x = 0; x <= 2*side; ++x)
                CHECK_EQ(grid->heights[y*grid->width+x], float(x+1000*y));
        t.heights.pop_back();
        CHECK_FALSE(extract::build_terrain_grid(t));
    }
}

CM_TEST(terrain, native_control_page_subdivision) {
    const TerrainPage page{3,.25f,.5f,.25f,.25f};
    for (uint32_t y=0;y<2;++y)
        for (uint32_t x=0;x<2;++x) {
            const auto p=terrain_subpage(page,x,y,2);
            CHECK_EQ(p.slice,3u);
            CHECK_EQ(p.u,.25f+.125f*x); CHECK_EQ(p.v,.5f+.125f*y);
            CHECK_EQ(p.du,.125f); CHECK_EQ(p.dv,.125f);
        }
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
        // One 64-tile native material can cover four 32-tile GPU patches.
        put(root,64); put(root+4,64); put(rec+1,5,1);
        MapTerrainSurface big;
        big.width=big.height=65; big.sourceChunkTiles=64;
        for (uint32_t y=0;y<64;y+=32)
            for (uint32_t x=0;x<64;x+=32) {
                auto& patch=big.chunks.emplace_back(); patch.x=x; patch.y=y;
            }
        extract::bind_terrain_materials(big,b,dat);
        CHECK_EQ(big.pimgFileId,2u);
        CHECK_EQ(big.details.size(),size_t(1));
        for (const auto& c:big.chunks) {
            CHECK_EQ(c.colors[3],1u); CHECK_EQ(c.normals[0],1u);
            CHECK_EQ(c.repeats,2.5f);
        }
        put(root,32); put(root+4,32); put(rec+1,4,1);
        put(16,idx-20); // index array now outside trn, still inside the file
        CHECK(bind().details.empty());
        put(16,UINT32_MAX);
        CHECK(bind().details.empty());
    }
}

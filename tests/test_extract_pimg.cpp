#include "test_framework.h"
#include "castlemist/extract/pimg.h"
#include "castlemist/extract/map_blend.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "../src/render/detail/pimg_view.h"
#include "../src/render/detail/pimg_stream.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
using namespace castlemist::extract;
using namespace castlemist::gfx::detail;

namespace {
void put(std::vector<uint8_t>& b,size_t p,uint64_t value,size_t n=4) {
    for(size_t i=0;i<n;++i) b.at(p+i)=uint8_t(value>>(8*i));
}
std::vector<uint8_t> fixture(bool wide) {
    const size_t ptr=wide?8:4, field=4+ptr, root=28;
    const size_t layers=root+3*field+4, refs=layers+56, raw=refs+12, page=20+ptr, stripped=raw+2*page;
    std::vector<uint8_t> b(stripped+3*page);
    std::memcpy(b.data(),"PF",2); put(b,2,wide?4:0,2); put(b,6,12,2);
    std::memcpy(b.data()+8,"PIMGPGTB",8); put(b,16,b.size()-20); put(b,20,3,2); put(b,22,16,2);
    auto rel=[&](size_t p,size_t target){put(b,p,uint64_t(int64_t(target)-int64_t(p)),ptr);};
    auto arr=[&](size_t p,uint32_t n,size_t target){put(b,p,n);rel(p+4,target);};
    arr(root,2,layers); arr(root+field,2,raw); arr(root+2*field,3,stripped); put(b,root+3*field,9);
    for(size_t i=0;i<2;++i) {
        size_t p=layers+i*28; put(b,p,256);put(b,p+4,256);put(b,p+8,512);put(b,p+12,512);
        std::memcpy(b.data()+p+16,"DXT5DXT5DXT5",12);
    }
    put(b,refs,0x100,2);put(b,refs+2,0x100,2); // id 1, negative rel pointers
    put(b,refs+6,0x101,2);put(b,refs+8,0x100,2); // id 2
    auto pg=[&](size_t p,uint32_t layer,uint32_t x,uint32_t y,size_t ref,uint32_t color) {
        put(b,p,layer);put(b,p+4,x);put(b,p+8,y); if(ref)rel(p+12,ref);
        put(b,p+12+ptr,ref?6u:7u);put(b,p+16+ptr,color);
    };
    pg(raw,0,3,5,refs,0); pg(raw+page,0,3,6,refs,0);
    pg(stripped,0,3,5,refs+6,0);pg(stripped+page,0,4,5,0,0x7f112233);
    pg(stripped+2*page,1,30,40,0,0xffaabbcc);
    return b;
}
struct TempPage {
    std::filesystem::path path=std::filesystem::temp_directory_path()/
        ("castlemist-pimg-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".bin");
    MftData entry;
    explicit TempPage(std::vector<uint8_t> bytes) {
        uint32_t crc=castlemist::cmp::crc32c(bytes.data(),bytes.size());
        for(int i=0;i<4;++i) bytes.push_back(uint8_t(crc>>(8*i)));
        entry.size=uint32_t(bytes.size());
        std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    }
    ~TempPage(){std::error_code ec;std::filesystem::remove(path,ec);}
};
std::vector<uint8_t> mip_texture() {
    // 8x8 red native top level, 4x4 green native mip (separate raw planes).
    std::vector<uint8_t> b{'A','T','E','P','D','X','T','1',8,0,8,0,40,0,0,0,0,0,0,0};
    for(int i=0;i<4;++i) b.insert(b.end(),{0,0xf8,0,0xf8});
    b.resize(52,0);
    b.insert(b.end(),{16,0,0,0,0,0,0,0,0xe0,7,0xe0,7,0,0,0,0});
    return b;
}
}
CM_TEST(pimg, layers_raw_stripped_solids_and_signed_pointers) {
    for(bool wide:{false,true}) {
        PimgImage im;CHECK(parse_pimg(fixture(wide),im));CHECK_EQ(im.flags,9u);
        CHECK_EQ(im.views.size(),size_t(3));
        auto& stripped=im.views[0];CHECK_EQ(stripped.width(),1024u);CHECK_EQ(stripped.height(),512u);
        CHECK_EQ(stripped.pages.size(),size_t(2));CHECK_EQ(stripped.pages[0].fileId,2u);
        CHECK_FALSE(stripped.pages[0].is_solid());
        CHECK_EQ(stripped.pages[1].fileId,0u);CHECK_EQ(stripped.pages[1].rgba,0x7f332211u);
        CHECK(stripped.pages[1].is_solid());
        CHECK_EQ(im.views[1].layer,1u);CHECK_EQ(im.views[1].width(),512u);
        CHECK_EQ(im.views[1].pages[0].rgba,0xffccbbaau);
        CHECK_EQ(im.views[2].tileW,256u);CHECK_EQ(im.views[2].pages[0].fileId,1u);
        CHECK(im.views[2].pages[0].raw);
        CHECK_EQ(stripped.diskFormat,stripped.format);
    }
}
CM_TEST(pimg, rejects_truncated_and_invalid_arrays) {
    auto b=fixture(false);PimgImage im;
    for(size_t i=0;i<b.size();++i) CHECK_FALSE(parse_pimg(std::span<const uint8_t>(b.data(),i),im));
    put(b,28,0xffffffffu);CHECK_FALSE(parse_pimg(b,im));
}
CM_TEST(pimg, viewport_shared_edges_and_rotation) {
    PimgImage im;CHECK(parse_pimg(fixture(false),im));const auto& v=im.views[0];
    PimgTransform fit(v.width(),v.height(),1001,701,1,0,0,0);
    auto a=fit.page(v,v.pages[0]),b=fit.page(v,v.pages[1]);CHECK(a.x1==b.x0);CHECK(fit.visible(a));
    PimgTransform rotated(v.width(),v.height(),1001,701,1,0,0,1);
    a=rotated.page(v,v.pages[0]);b=rotated.page(v,v.pages[1]);CHECK(a.y0==b.y1);
    PimgTransform off(v.width(),v.height(),1001,701,10,100,100,0);CHECK_FALSE(off.visible(off.page(v,v.pages[0])));
    CHECK_EQ(pimg_page_target(19,512),32u);CHECK_EQ(pimg_page_target(4000,512),512u);
}
CM_TEST(pimg, world_registration_cropped_and_rotated) {
    PimgImage image; CHECK(parse_pimg(fixture(false), image));
    auto& view=image.views.front();
    const uint32_t units = 2;
    for (int quarter=0;quarter<4;++quarter) {
        PimgTransform tx(view.width(),view.height(),901,500,3.5,.3,-.24,quarter);
        auto cell=tx.page(view,view.pages.front());
        auto mark=tx.continent(view,units,{3.5f*1024,5.5f*1024});
        CHECK(std::abs(mark.x0-(cell.x0+cell.x1)/2)<.001);
        CHECK(std::abs(mark.y0-(cell.y0+cell.y1)/2)<.001);
    }
}
CM_TEST(pimg, world_map_keeps_current_footprints_only) {
    PimgView detail, background;
    detail.tileW=detail.tileH=background.tileW=background.tileH=512;
    detail.maxX=87; detail.maxY=118;
    // An older copy 64 columns west and 32 rows north, two mainland
    // tiles and a real western map that a simple half-atlas crop would lose.
    detail.pages={{22,25,1},{86,57,2},{7,118,3},{87,57,4}};
    background.maxX=19; background.maxY=27;
    for (unsigned y=0;y<28;++y) for (unsigned x=0;x<20;++x)
        background.pages.push_back({x,y,1000+y*20+x});
    MapMark mainland, west;
    mainland.kind=west.kind=MapKind::Map;
    mainland.bounds={{86*512+128,57*512+64},{87*512+256,58*512}};
    west.bounds={{7*512,118*512},{8*512,119*512}};
    const MapMark marks[]={mainland,west};
    CHECK(!compose_world(World::Tyria,detail,1,{},marks).background_count);
    CHECK(!compose_world(World::Tyria,detail,1,background,{}).background_count);
    CHECK_EQ(detail.pages.size(),size_t(4));
    const auto layout=compose_world(World::Tyria,detail,1,background,marks);
    CHECK_EQ(detail.width(),81920u); CHECK_EQ(detail.height(),114688u);
    CHECK_EQ(layout.background_count,size_t(560)); CHECK_EQ(layout.background_span,8u);
    CHECK_EQ(detail.pages.size(),size_t(563)); CHECK_EQ(layout.clips.size(),size_t(3));
    CHECK_EQ(detail.pages[560].fileId,2u); CHECK_EQ(detail.pages[561].fileId,3u);
    CHECK_EQ(detail.pages[562].fileId,4u);
    CHECK((layout.clips[0][0]==MapClip{.25f,.125f,1,1}));
    CHECK((layout.clips[1][0]==MapClip{0,0,1,1}));
    CHECK((layout.clips[2][0]==MapClip{0,.125f,.5f,1}));
    PimgTransform tx(detail.width(),detail.height(),901,500,3.5,.3,-.24,1);
    auto a=tx.page(detail,detail.pages[0],layout.background_span);
    auto b=tx.page(detail,detail.pages[1],layout.background_span);
    CHECK_EQ(a.y0,b.y1);
}
CM_TEST(pimg, raw_detail_clips_inside_coarse_pages_and_rebases_bounds) {
    PimgView detail;
    detail.tileW=detail.tileH=512;
    detail.pages={{0,0,100},{2,1,101},{3,1,102}};
    MapMark map;
    map.kind=MapKind::Map;
    map.bounds={{40960,24576},{53248,28672}};
    clip_detail(detail,32,{&map,1});
    CHECK_EQ(detail.pages.size(),size_t(2));
    CHECK_EQ(detail.width(),1024u);
    CHECK_EQ(detail.minX,2u);
    CHECK_EQ(detail.minY,1u);
    CHECK_EQ(detail.pages[0].fileId,101u);
    CHECK((detail.clips[0][0]==MapClip{.5f,.5f,1,.75f}));
    CHECK((detail.clips[1][0]==MapClip{0,.5f,.25f,.75f}));
}
CM_TEST(pimg, world_blending_preserves_shared_edges_and_rgb) {
    PimgPixels pixels{8,1,std::vector<uint8_t>(8*4,41)};
    MapMark a,b;
    a.kind=b.kind=MapKind::Map;
    a.bounds={{512,256},{768,1280}};
    b.bounds={{768,256},{1024,1280}};
    const MapMark zones[]={a,b};
    blend_map_edge(pixels,{1,1,10},1,zones);
    CHECK(pixels.rgba[3]>0 && pixels.rgba[3]<pixels.rgba[7]);
    CHECK_EQ(pixels.rgba[3],pixels.rgba[31]);
    CHECK_EQ(int(pixels.rgba[15]),255);
    CHECK_EQ(int(pixels.rgba[19]),255);
    CHECK_EQ(int(pixels.rgba[0]),41);
}
CM_TEST(pimg, mists_coordinates_and_zoom_bands) {
    auto data=R"({"mists":{"size":[16384,16384],"marks":[
        {"kind":"objective","name":"Castle","coord":[10000,14000],"icon":102608}]}})";
    auto marks=parse_map_overlay(data,World::Mists);
    CHECK_EQ(marks.size(),size_t(1));
    CHECK_EQ(marks[0].icon_file(),102608u);
    CHECK(marks[0].style().layer==MapLayer::Objectives);
    CHECK(parse_map_overlay(data,World::Tyria).empty());
    PimgView detail,background;
    detail.tileW=detail.tileH=background.tileW=background.tileH=512;
    background.maxX=background.maxY=3;
    for (unsigned y=0;y<4;y++) for (unsigned x=0;x<4;x++)
        background.pages.push_back({x,y,1});
    detail.pages={{2,3,123}};
    MapMark map;
    map.kind=MapKind::Map;
    map.bounds={{8958,12798},{12030,15870}};
    auto layout=compose_world(World::Mists,detail,8,background,{&map,1});
    CHECK_EQ(layout.background_count,size_t(16));
    CHECK_EQ(layout.clips.size(),size_t(1));
    CHECK_EQ(detail.width()*layout.units,16384u);
    CHECK_EQ(detail.height()*layout.units,16384u);
    WorldMap atlas;
    atlas.levels.resize(3);
    atlas.levels[1].minimum=.25f; atlas.levels[2].minimum=.50f;
    CHECK_EQ(atlas.level(.249),size_t(0));
    CHECK_EQ(atlas.level(.25),size_t(1));
    CHECK_EQ(atlas.level(.5),size_t(2));
    CHECK_EQ(atlas.level(12),size_t(2));
    CHECK(!(default_layers & layer_bit(MapLayer::Coverage)));
}
CM_TEST(pimg, overlay_geometry_and_invalid_inputs) {
    auto points=parse_map_overlay(R"({"size":[81920,114688],"marks":[
        {"kind":"mastery","map":1043,"point":231,"coord":[34500,34000]}]})");
    CHECK_EQ(points.size(),size_t(1));
    CHECK_EQ(points[0].map_id,1043u);
    CHECK_EQ(points[0].point_id,231u);
    CHECK_EQ(points[0].icon_file(),0u);
    auto marks=parse_map_overlay(R"({"size":[81920,114688],"marks":[
        {"kind":"heart","name":"Help out","level":4,"coord":[3,4],"bounds":[[0,0],[4,2],[2,8]]},
        {"kind":"waypoint","name":"Travel","coord":[3,7]},
        {"kind":"sector","name":"Forest","coord":[10,12]}]})");
    CHECK_EQ(marks.size(),size_t(3));
    CHECK(marks[0].kind==MapKind::Heart);
    CHECK_EQ(marks[0].bounds.size(),size_t(3));
    CHECK_EQ(marks[0].level,4u);
    CHECK(marks[1].style().layer==MapLayer::Waypoints);
    CHECK(marks[2].style().layer==MapLayer::Names);
    auto invalid=parse_map_overlay(R"({"size":[81920,114688],"marks":[
        {"kind":"heart","coord":[11,12],"bounds":[[10,11],[290,320],[10,11]]}]})");
    CHECK_EQ(invalid.size(),size_t(1));
    CHECK(invalid[0].bounds.empty());
    CHECK(parse_map_overlay("not json").empty());
    CHECK(parse_map_overlay(R"({"size":[81920,114688],"marks":[{"kind":"heart","coord":[-1,0]}]})").empty());
    CHECK(parse_map_overlay(R"({"size":[81920,114688],"marks":[{"kind":"map","coord":[]}]})").empty());
}
CM_TEST(pimg, native_mip_selection_and_channel_resize) {
    TempPage tmp(mip_texture());
    auto high=decode_pimg_page(tmp.path.string(),tmp.entry,8);
    auto low=decode_pimg_page(tmp.path.string(),tmp.entry,4);
    CHECK_EQ(high.width,8u);CHECK_EQ(int(high.rgba[0]),255);
    CHECK_EQ(low.width,4u);CHECK_EQ(int(low.rgba[0]),0);CHECK_EQ(int(low.rgba[1]),255);
    auto blend=resize_pimg_page({2,1,{255,0,0,255,0,255,0,0}},1,1);
    CHECK_EQ(int(blend.rgba[0]),128);CHECK_EQ(int(blend.rgba[1]),128);CHECK_EQ(int(blend.rgba[3]),128);
    PimgPage solidWithRef{0,0,42,1,0xff123456,false};
    PimgPage absentRef{};
    CHECK(solidWithRef.is_solid()); CHECK_FALSE(absentRef.is_solid());
}
CM_TEST(pimg, streaming_worker_and_generation_reset) {
    TempPage tmp(mip_texture());PimgStream stream;stream.reset(1);
    auto path=std::make_shared<const std::string>(tmp.path.string());
    CHECK(stream.schedule(1,{{1,77,4,tmp.entry,path}}));
    stream.reset(2);CHECK_FALSE(stream.schedule(1,{{1,77,4,tmp.entry,path}}));
    CHECK(stream.schedule(2,{{2,88,8,tmp.entry,path}}));
    for(int i=0;i<200;++i) {
        auto done=stream.take();
        if(!done.empty()) {CHECK_EQ(done.size(),size_t(1));CHECK_EQ(done.front().generation,uint64_t(2));
            CHECK_EQ(done.front().id,88u);CHECK(done.front().error.empty());CHECK_EQ(done.front().pixels.width,8u);return;}
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(false);
}

CM_TEST(pimg, full_560_page_grid_has_no_skipped_columns) {
    PimgView v;v.tileW=v.tileH=512;v.maxX=19;v.maxY=27;
    for(uint32_t y=0;y<28;++y) for(uint32_t x=0;x<20;++x) v.pages.push_back({x,y,1,0,0,false});
    PimgTransform fit(v.width(),v.height(),981,768,1,0,0,0);
    size_t n=0; for(const auto& p:v.pages) if(fit.visible(fit.page(v,p))) ++n;
    CHECK_EQ(n,size_t(560));
    for(size_t i=0;i<v.pages.size();++i) {
        auto r=fit.page(v,v.pages[i]);
        if(i%20!=19) CHECK(r.x1==fit.page(v,v.pages[i+1]).x0);
        if(i+20<v.pages.size()) CHECK(r.y1==fit.page(v,v.pages[i+20]).y0);
    }
    PimgTransform zoom(v.width(),v.height(),981,768,20,0,0,0);n=0;
    for(const auto& p:v.pages) if(zoom.visible(zoom.page(v,p))) ++n;
    CHECK(n>0 && n<560);
}

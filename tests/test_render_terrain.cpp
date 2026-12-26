#include "test_framework.h"
#include "detail/terrain.h"
#include "detail/prop_lod.h"

#include <set>

using namespace castlemist::render;

CM_TEST(terrain, every_lod_covers_grid_and_preserves_shared_edges) {
    size_t previous=10000;
    for (int lod=0;lod<4;++lod) {
        auto indices=terrain_indices(lod);
        CHECK(indices.size()<previous);
        previous=indices.size();
        CHECK_EQ(indices.size()%3,0u);
        std::set<unsigned> used;
        int twiceArea=0;
        for (size_t i=0;i<indices.size();i+=3) {
            int a=indices[i], b=indices[i+1], c=indices[i+2];
            CHECK(a<1089 && b<1089 && c<1089);
            int area=(b/33-a/33)*(c%33-a%33)-(b%33-a%33)*(c/33-a/33);
            CHECK(area>0);
            twiceArea+=area;
            used.insert(a); used.insert(b); used.insert(c);
        }
        CHECK_EQ(twiceArea,2048);
        for (int i=0;i<=32;++i) {
            CHECK(used.count(i) && used.count(1056+i));
            CHECK(used.count(33*i) && used.count(33*i+32));
        }
    }
}

CM_TEST(terrain, distant_prop_proxy_reuses_valid_vertices) {
    std::vector<MapVtx> vertices;
    for (int y=0;y<33;++y)
        for (int x=0;x<33;++x)
            vertices.push_back({float(x),float(y),0,128,128,0,255});
    auto grid=terrain_indices(0);
    std::vector<uint32_t> indices(grid.begin(),grid.end());
    auto proxy=cluster_prop(vertices,indices,5);
    CHECK_EQ(proxy.size(),size_t(4*4*6));
    for (size_t i=0;i<proxy.size();i+=3) {
        auto a=proxy[i], b=proxy[i+1], c=proxy[i+2];
        CHECK(a<vertices.size() && b<vertices.size() && c<vertices.size());
        CHECK(a!=b && b!=c && a!=c);
    }
}

CM_TEST(terrain, frustum_distance_and_projected_size) {
    float planes[6][4];
    frustum_planes(perspective(1,1,1,2000),planes);
    auto lod=[&](Vec3 center) {
        return terrain_lod(center,{16,16,1},{0,0,0},600,1000,planes);
    };
    CHECK_EQ(lod({0,0,50}),0);
    CHECK_EQ(lod({0,0,800}),3);
    CHECK_EQ(lod({800,0,50}),-1);
    CHECK_EQ(lod({0,0,-30}),-1);
    CHECK_EQ(lod({0,0,1100}),-1);
}

#ifdef CASTLEMIST_TEST_TERRAIN_WARP
#include "detail/state.h"

// This test shares the static renderer's device globals. The debug DLL owns
// a separate copy, so only enable it in static builds.
CM_TEST(terrain, warp_minified_splat_color_and_zero_weight) {
    if (FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
                                 D3D11_SDK_VERSION,&g_dev,nullptr,&g_ctx))) SKIP("no D3D11 WARP");
    struct Cleanup { ~Cleanup() { shutdown(); } } cleanup;
    CHECK(init_pipeline());
    MapTerrainSurface grid;
    grid.width=65; grid.height=33;
    grid.heights.resize(65*33,0.5f);
    grid.chunks.resize(2);
    grid.chunks[1].x=32;
    grid.details={{0,{},0xff0000ff},{0,{},0xff00ff00}};
    grid.pages={{0,{},0x000000ff}}; // blend.r = 1 selects D even though blend.a = 0
    for (auto& c:grid.chunks) {
        c.colors={1,1,1,2};
        c.minZ=c.maxZ=.5f;
    }
    grid.chunks[0].blend.slice=1; // second chunk falls back to A
    CHECK(upload_terrain(grid));

    D3D11_TEXTURE2D_DESC td{};
    td.Width=64; td.Height=32; td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    td.BindFlags=D3D11_BIND_RENDER_TARGET;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> rt,stage;
    CHECK(SUCCEEDED(g_dev->CreateTexture2D(&td,nullptr,&rt)));
    CHECK(SUCCEEDED(g_dev->CreateRenderTargetView(rt.Get(),nullptr,&g_rtv)));
    td.BindFlags=0; td.Usage=D3D11_USAGE_STAGING; td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(g_dev->CreateTexture2D(&td,nullptr,&stage)));
    g_ctx->OMSetRenderTargets(1,g_rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT view{0,0,64,32,0,1};
    g_ctx->RSSetViewports(1,&view);
    auto vp=mul(scaleMatXYZ(1.f/32,1.f/16,1),translate({-1,-1,0}));
    auto stats=draw_terrain(vp,{32,16,-100},64,1,true,false,false);
    CHECK_EQ(stats.chunks,2u);
    CHECK_EQ(stats.draws,1u);
    g_ctx->CopyResource(stage.Get(),rt.Get());
    D3D11_MAPPED_SUBRESOURCE pixels{};
    CHECK(SUCCEEDED(g_ctx->Map(stage.Get(),0,D3D11_MAP_READ,0,&pixels)));
    const auto* row=static_cast<const uint8_t*>(pixels.pData)+16*pixels.RowPitch;
    bool green=row[16*4+1]>100 && row[16*4]<20;
    bool red=row[48*4]>100 && row[48*4+1]<20;
    g_ctx->Unmap(stage.Get(),0);
    CHECK(green);
    CHECK(red);
}
#endif

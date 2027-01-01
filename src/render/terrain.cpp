/// Instanced terrain shared by the free and orbit cameras.
#include "detail/terrain.h"
#include "detail/map_fly.h"
#include "detail/pimg_stream.h"
#include "detail/state.h"
#include "detail/terrain_shader.h"

#include <d3dcompiler.h>
#include <bit>
#include <cstring>
#include <memory>

namespace castlemist::render {
namespace {

using gfx::detail::PimgStream;

struct Instance {
    uint32_t x,y,repeats,flags;
    uint32_t colors[4],normals[4],pages[2];
    float blend[4],modx[4];
};
static_assert(sizeof(Instance)==88);

struct Constants {
    Mat4 vp;
    float x0,y0,dx,dy;
    uint32_t lastX,lastY; float waterZ; uint32_t textured;
    Vec3 sun; float exposure;
    Vec3 color; float fogStart;
    Vec3 sky; float fogEnd;
    Vec3 eye; float pad;
};
static_assert(sizeof(Constants)==160);

// One slice per distinct source, allocated at a map-dependent resolution.
// Only referenced, visible slices are decoded. The first two slices are
// neutral defaults, so uninitialized data is never sampled while streaming.
struct Array {
    ComPtr<ID3D11Texture2D> texture, scratch;
    ComPtr<ID3D11ShaderResourceView> scratchView;
    ComPtr<ID3D11ShaderResourceView> view;
    UINT edge=0, levels=0;
    std::vector<TerrainSource> sources;
    enum Status : uint8_t { Empty, Ready, Failed };
    std::vector<Status> status;
    std::vector<uint8_t> requested;

    void write(UINT slice,const void* data) const {
        // WARP leaves lower mips black when generating into a single-slice
        // subview of an array. Build once in a reusable 2D scratch texture.
        g_ctx->UpdateSubresource(scratch.Get(),0,nullptr,data,edge*4,0);
        g_ctx->GenerateMips(scratchView.Get());
        for (UINT mip=0;mip<levels;++mip)
            g_ctx->CopySubresourceRegion(texture.Get(),slice*levels+mip,0,0,0,scratch.Get(),mip,nullptr);
    }

    bool create(const std::vector<TerrainSource>& input,bool control) {
        if (input.size()>2046) return false;
        sources=input;
        status.resize(input.size(),Empty);
        requested.resize(input.size());
        D3D11_TEXTURE2D_DESC td{};
        td.ArraySize=UINT(input.size()+2);
        td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count=1;
        td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        // Allow up to 112/64 MiB of level-zero control/detail textures.
        const uint64_t budget=(control ? 112ull : 64ull)*1024*1024;
        for (edge=input.empty() ? 8 : (control ? 512 : 256);edge>=8;edge/=2) {
            if (uint64_t(td.ArraySize)*edge*edge*4>budget) continue;
            td.Width=td.Height=edge;
            if (SUCCEEDED(g_dev->CreateTexture2D(&td,nullptr,&texture))) break;
        }
        if (!texture || FAILED(g_dev->CreateShaderResourceView(texture.Get(),nullptr,&view))) return false;
        texture->GetDesc(&td);
        levels=td.MipLevels;
        td.ArraySize=1;
        td.BindFlags|=D3D11_BIND_RENDER_TARGET;
        td.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(g_dev->CreateTexture2D(&td,nullptr,&scratch)) ||
            FAILED(g_dev->CreateShaderResourceView(scratch.Get(),nullptr,&scratchView))) return false;
        auto solid=[&](UINT slice,uint32_t rgba) {
            write(slice,std::vector<uint32_t>(edge*edge,rgba).data());
        };
        solid(0,control ? 0 : 0xff555555);
        solid(1,control ? 0xff808080 : 0xffff8080);
        for (UINT i=0;i<input.size();++i) {
            if (input[i].fileId) continue;
            solid(i+2,input[i].rgba);
            status[i]=Ready;
        }
        return true;
    }

    UINT resolve(UINT id,UINT fallback,UINT kind,std::vector<PimgStream::Job>& jobs,
                 const std::shared_ptr<const std::string>& path) {
        if (!id || id>sources.size()) return fallback;
        const UINT i=id-1;
        if (status[i]==Ready) return i+2;
        if (status[i]==Empty && !requested[i]) {
            requested[i]=1;
            jobs.push_back({0,2*i+kind,edge,sources[i].entry,path,true});
        }
        return fallback;
    }
};

struct Patch {
    TerrainChunk chunk;
    Vec3 center,half;
};
struct Terrain {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11SamplerState> clamp;
    ComPtr<ID3D11Buffer> cb,ib,instances;
    ComPtr<ID3D11ShaderResourceView> heights;
    Constants constants{};
    bool water=false, busy=false;
    std::vector<Patch> patches;
    std::vector<const Patch*> visible[4];
    UINT start[5]{}, count[5]{};
    Array textures[2];
    std::shared_ptr<const std::string> path;
    std::unique_ptr<PimgStream> stream;
    std::vector<PimgStream::Job> jobs;

    bool pipeline() {
        ComPtr<ID3DBlob> vertex,pixel;
        auto compile=[](const char* fn,const char* profile,ID3DBlob** out) {
            ComPtr<ID3DBlob> error;
            auto hr=D3DCompile(shaders::kTerrain,sizeof(shaders::kTerrain)-1,"terrain",nullptr,nullptr,
                               fn,profile,0,0,out,&error);
            if (error) OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
            return SUCCEEDED(hr);
        };
        if (!compile("VSMain","vs_5_0",vertex.GetAddressOf()) || !compile("PSMain","ps_5_0",pixel.GetAddressOf())) return false;
        if (FAILED(g_dev->CreateVertexShader(vertex->GetBufferPointer(),vertex->GetBufferSize(),nullptr,&vs)) ||
            FAILED(g_dev->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&ps))) return false;
        constexpr auto inst=D3D11_INPUT_PER_INSTANCE_DATA;
        D3D11_INPUT_ELEMENT_DESC inputs[]={
            {"TEXCOORD",0,DXGI_FORMAT_R32G32B32A32_UINT,0,0,inst,1},
            {"TEXCOORD",1,DXGI_FORMAT_R32G32B32A32_UINT,0,16,inst,1},
            {"TEXCOORD",2,DXGI_FORMAT_R32G32B32A32_UINT,0,32,inst,1},
            {"TEXCOORD",3,DXGI_FORMAT_R32G32_UINT,0,48,inst,1},
            {"TEXCOORD",4,DXGI_FORMAT_R32G32B32A32_FLOAT,0,56,inst,1},
            {"TEXCOORD",5,DXGI_FORMAT_R32G32B32A32_FLOAT,0,72,inst,1},
        };
        if (FAILED(g_dev->CreateInputLayout(inputs,6,vertex->GetBufferPointer(),vertex->GetBufferSize(),&layout))) return false;
        D3D11_SAMPLER_DESC sd{};
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.MaxLOD=D3D11_FLOAT32_MAX;
        if (FAILED(g_dev->CreateSamplerState(&sd,&clamp))) return false;
        D3D11_BUFFER_DESC bd{};
        bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        bd.ByteWidth=sizeof(Constants);
        if (FAILED(g_dev->CreateBuffer(&bd,nullptr,&cb))) return false;
        std::vector<uint16_t> indices;
        for (int k=0;k<5;++k) {
            // The final range is one water quad. Depth testing against the
            // actual ground clips the shoreline without a second water grid.
            auto part=k==4 ? std::vector<uint16_t>{0,1056,32,32,1056,1088} : terrain_indices(k);
            start[k]=UINT(indices.size()); count[k]=UINT(part.size());
            indices.insert(indices.end(),part.begin(),part.end());
        }
        bd.BindFlags=D3D11_BIND_INDEX_BUFFER;
        bd.Usage=D3D11_USAGE_IMMUTABLE;
        bd.ByteWidth=UINT(indices.size()*sizeof(uint16_t));
        D3D11_SUBRESOURCE_DATA src{indices.data(),0,0};
        return SUCCEEDED(g_dev->CreateBuffer(&bd,&src,&ib));
    }

    bool init(const MapTerrainSurface& grid) {
        if (grid.width<2 || grid.height<2 || grid.width>16384 || grid.height>16384 ||
            grid.heights.size()!=size_t(grid.width)*grid.height || grid.chunks.empty() ||
            grid.chunks.size()>65536 || !pipeline()) return false;
        // TRN and its material pages start at max Y. Preserve their indexing
        // and send a signed step for world positions and normal derivatives.
        constants.x0=grid.x0; constants.y0=grid.y0+(grid.height-1)*grid.dy;
        constants.dx=grid.dx; constants.dy=-grid.dy;
        constants.lastX=grid.width-1; constants.lastY=grid.height-1;
        constants.waterZ=grid.waterZ;
        water=grid.hasWater;
        D3D11_TEXTURE2D_DESC td{};
        td.Width=grid.width; td.Height=grid.height;
        td.Format=DXGI_FORMAT_R32_FLOAT;
        td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Usage=D3D11_USAGE_IMMUTABLE;
        td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA src{grid.heights.data(),grid.width*4,0};
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(g_dev->CreateTexture2D(&td,&src,&tex)) ||
            FAILED(g_dev->CreateShaderResourceView(tex.Get(),nullptr,&heights))) return false;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth=UINT(grid.chunks.size()*2*sizeof(Instance));
        bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        bd.Usage=D3D11_USAGE_DYNAMIC;
        bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        if (FAILED(g_dev->CreateBuffer(&bd,nullptr,&instances))) return false;
        patches.reserve(grid.chunks.size());
        for (const auto& c:grid.chunks) {
            if (c.x>=grid.width-1 || c.y>=grid.height-1) return false;
            const float minZ=water ? std::min(c.minZ,grid.waterZ) : c.minZ;
            Vec3 half{std::min(grid.width-1-c.x,grid.tiles)*grid.dx*.5f,
                      std::min(grid.height-1-c.y,grid.tiles)*grid.dy*.5f,(c.maxZ-minZ)*.5f};
            patches.push_back({c,{grid.x0+c.x*grid.dx+half.x,constants.y0+c.y*constants.dy-half.y,minZ+half.z},half});
        }
        if (textures[0].create(grid.details,false) && textures[1].create(grid.pages,true)) {
            path=std::make_shared<const std::string>(grid.path);
            stream=std::make_unique<PimgStream>();
        }
        return true;
    }

    void collect() {
        // Limit uploads per frame. Job ids encode the array and source index.
        for (auto& result : stream->take(8)) {
            auto& a=textures[result.id&1];
            const UINT i=result.id/2;
            if (result.error.empty()) {
                a.write(i+2,result.pixels.rgba.data());
                a.status[i]=Array::Ready;
            } else {
                a.status[i]=Array::Failed;
                auto msg="Terrain file "+std::to_string(a.sources[i].fileId)+": "+result.error+"\n";
                OutputDebugStringA(msg.c_str());
            }
        }
        for (auto& a:textures) std::fill(a.requested.begin(),a.requested.end(),0);
        jobs.clear();
    }

    Instance pack(const TerrainChunk& c) {
        Instance item{};
        item.x=c.x; item.y=c.y;
        item.flags=(c.material==908243 || c.material==908244) ? 1 : 0;
        if (!constants.textured) return item;
        item.repeats=std::bit_cast<uint32_t>(c.repeats);
        for (int k=0;k<2;++k) {
            const auto& p=k ? c.modx : c.blend;
            item.pages[k]=textures[1].resolve(p.slice,k,1,jobs,path);
            float* rect=k ? item.modx : item.blend;
            rect[0]=p.u; rect[1]=p.v; rect[2]=p.du; rect[3]=p.dv;
        }
        for (int k=0;k<4;++k)
            item.colors[k]=textures[0].resolve(c.colors[k],0,0,jobs,path);
        for (int k=0;k<4;++k)
            item.normals[k]=textures[0].resolve(c.normals[k],1,0,jobs,path);
        return item;
    }
};

std::unique_ptr<Terrain> terrain;
} // namespace

bool upload_terrain(const MapTerrainSurface& grid) {
    auto t=std::make_unique<Terrain>();
    if (!t->init(grid)) return false;
    terrain=std::move(t);
    return true;
}
void clear_terrain() { terrain.reset(); }
bool terrain_uploaded() { return bool(terrain); }
bool terrain_streaming() { return scene_shown() && terrain && terrain->busy; }

TerrainStats draw_terrain(const Mat4& vp,Vec3 eye,float focalPixels,float exposure,
                          bool textured,bool fly,bool wire) {
    TerrainStats stats;
    if (!terrain) return stats;
    Terrain& t=*terrain;
    t.busy=false;
    if (!g_layer_visible[LAYER_TERRAIN]) return stats;

    float planes[6][4];
    frustum_planes(vp,planes);
    for (auto& group:t.visible) group.clear();
    for (const auto& p:t.patches) {
        int lod=terrain_lod(p.center,p.half,eye,focalPixels,fly ? g_fly_view_dist : 1e18f,planes);
        if (lod<0) continue;
        t.visible[lod].push_back(&p);
        ++stats.chunks;
    }
    if (!stats.chunks) return stats;

    auto& cb=t.constants;
    cb.vp=vp; cb.eye=eye; cb.exposure=exposure;
    cb.textured=textured && t.stream;
    const auto& env=g_env_rig;
    cb.sun=norm({env.sunDir[0],env.sunDir[1],env.sunDir[2]});
    cb.color={env.sunColor[0]*.68f,env.sunColor[1]*.68f,env.sunColor[2]*.68f};
    cb.sky={.22f+env.fillColor[0]*.24f,.22f+env.fillColor[1]*.24f,.22f+env.fillColor[2]*.24f};
    cb.fogEnd=fly && g_fly_fog ? g_fly_view_dist : 1e9f;
    cb.fogStart=cb.fogEnd*.55f;
    if (cb.textured) t.collect();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(g_ctx->Map(t.instances.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped))) return stats;
    auto* dst=static_cast<Instance*>(mapped.pData);
    UINT offset=0, water=0;
    for (auto& group:t.visible)
        for (const auto* p:group) {
            const auto& c=p->chunk;
            dst[offset++]=t.pack(c);
            if (t.water && textured && c.maxZ>cb.waterZ) {
                Instance plane{};
                plane.x=c.x; plane.y=c.y; plane.flags=2;
                dst[stats.chunks+water++]=plane;
            }
        }
    g_ctx->Unmap(t.instances.Get(),0);
    if (cb.textured && !t.jobs.empty()) t.busy=t.stream->schedule(0,t.jobs);

    g_ctx->UpdateSubresource(t.cb.Get(),0,nullptr,&cb,0,0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->IASetInputLayout(t.layout.Get());
    UINT stride=sizeof(Instance), zero=0;
    g_ctx->IASetVertexBuffers(0,1,t.instances.GetAddressOf(),&stride,&zero);
    g_ctx->IASetIndexBuffer(t.ib.Get(),DXGI_FORMAT_R16_UINT,0);
    g_ctx->VSSetShader(t.vs.Get(),nullptr,0);
    g_ctx->PSSetShader(t.ps.Get(),nullptr,0);
    g_ctx->VSSetConstantBuffers(0,1,t.cb.GetAddressOf());
    g_ctx->PSSetConstantBuffers(0,1,t.cb.GetAddressOf());
    g_ctx->VSSetShaderResources(2,1,t.heights.GetAddressOf());
    ID3D11ShaderResourceView* views[]={t.textures[0].view.Get(),t.textures[1].view.Get()};
    g_ctx->PSSetShaderResources(0,2,views);
    ID3D11SamplerState* samplers[]={g_samp.Get(),t.clamp.Get()};
    g_ctx->PSSetSamplers(0,2,samplers);
    g_ctx->RSSetState(wire ? g_rsWire.Get() : g_rsSolid.Get());
    g_ctx->OMSetDepthStencilState(g_dss.Get(),0);
    g_ctx->OMSetBlendState(g_blendOpaque.Get(),nullptr,0xffffffff);
    offset=0;
    for (int k=0;k<5;++k) {
        UINT n=k==4 ? water : UINT(t.visible[k].size());
        if (!n) continue;
        if (k==4) {
            g_ctx->OMSetDepthStencilState(g_dssNoWrite.Get(),0);
            g_ctx->OMSetBlendState(g_blendAlpha.Get(),nullptr,0xffffffff);
        }
        g_ctx->DrawIndexedInstanced(t.count[k],n,t.start[k],0,offset);
        offset+=n;
        stats.triangles+=n*(t.count[k]/3);
        ++stats.draws;
    }
    ID3D11ShaderResourceView* none[2]={};
    g_ctx->VSSetShaderResources(2,1,none);
    g_ctx->PSSetShaderResources(0,2,none);
    g_ctx->OMSetDepthStencilState(g_dss.Get(),0);
    g_ctx->OMSetBlendState(g_blendOpaque.Get(),nullptr,0xffffffff);
    return stats;
}

} // namespace castlemist::render

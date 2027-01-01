#include "castlemist/render/d3d_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include "detail/pimg_stream.h"
#include "detail/pimg_view.h"
#include "detail/map_overlay.h"
#include "castlemist/extract/map_blend.h"
#include <cstring>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace castlemist::gfx {

namespace {

using Microsoft::WRL::ComPtr;

HWND g_hwnd = nullptr;
ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;
ComPtr<IDXGISwapChain> g_swapchain;
ComPtr<ID3D11RenderTargetView> g_rtv;
ComPtr<ID3D11VertexShader> g_vertex_shader;
ComPtr<ID3D11PixelShader> g_pixel_shader;
ComPtr<ID3D11SamplerState> g_sampler;
ComPtr<ID3D11ShaderResourceView> g_texture_view;
ComPtr<ID3D11Buffer> g_view_cbuffer;
// Streaming surface for video playback (see begin_video/update_video).
ComPtr<ID3D11Texture2D> g_video_texture;
uint32_t g_video_width = 0;
uint32_t g_video_height = 0;

uint32_t g_tex_width = 0;
uint32_t g_tex_height = 0;
bool g_has_texture = false;
int g_client_width = 1;
int g_client_height = 1;
float g_zoom = 1.0f;
float g_pan_x = 0.0f;
float g_pan_y = 0.0f;
int g_rotation_quarters = 0; // 0-3, stored separately from the radians below for exact odd/even checks
ImageView g_image_view = ImageView::Composite;
COLORREF g_image_background = CLR_INVALID;

struct ViewParams {
    float scale_x;
    float scale_y;
    float pan_x;
    float pan_y;
    float rotation; // radians
    float alpha_mode;
    float tile_mode;
    float pad;
    float background[4];
    float solid[4];
};
static_assert(sizeof(ViewParams)==64);

constexpr float kPi = 3.14159265358979323846f;

// Map the entire pane into texture space so one background spans both
// the margins and transparent pixels, anchored to the screen while panning.
constexpr char kShaderSource[] = R"(
cbuffer ViewParams : register(b0) {
    float2 imageScale;
    float2 offset;
    float rotation;
    float alphaMode;   // 0 RGB, 1 composite, 2 A, 3 R, 4 G, 5 B
    float tileMode; // 0 image, 1 texture page, 2 background, 3 solid page, 4 sky chart, 5 clipped map, 6 clipped RGB/channels
    float _pad;
    float4 background; // RGB plus a checkerboard flag
    float4 solidColor;
};

struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

VSOut VSMain(uint id : SV_VertexID) {
    float2 pos[4] = { float2(-1,-1), float2(-1,1), float2(1,-1), float2(1,1) };
    VSOut o;
    o.pos = float4((tileMode == 1.0 || tileMode == 3.0 || tileMode >= 5.0) ? pos[id]*imageScale+offset : pos[id], 0.0, 1.0);
    float2 p = tileMode > 0.5 ? pos[id] * float2(0.5, -0.5)
                              : (pos[id] - offset) * float2(0.5, -0.5) / imageScale;
    float s = sin(rotation), c = cos(rotation);
    o.uv = 0.5 + float2(p.x * c - p.y * s, p.x * s + p.y * c);
    return o;
}

Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);

float4 PSMain(VSOut input) : SV_TARGET {
    float3 bg = background.rgb;
    if (background.w > 0.5) {
        float2 cb = floor(input.pos.xy / 8.0);
        bg = (fmod(cb.x + cb.y, 2.0) < 1.0) ? 0.62 : 0.40;
    }
    if (tileMode == 2.0) return float4(bg, 1.0);
    // Clip in unrotated page coordinates. Leave the painted atlas visible
    // outside the current map, even for a partially occupied edge tile.
    if (tileMode >= 5.0 && (any(input.uv < solidColor.xy) || any(input.uv >= solidColor.zw))) discard;
    if (any(input.uv < 0.0) || any(input.uv > 1.0))
        return float4(bg, 1.0);
    float4 texel = tileMode == 4.0 ? float4(5.0/255, 10.0/255, 24.0/255, 1.0)
                 : tileMode == 3.0 ? solidColor : tex0.SampleLevel(samp0, input.uv, 0);
    if (tileMode == 5.0) return texel;
    if (alphaMode < 0.5)
        return float4(texel.rgb, 1.0);
    // Show the stored opacity directly. Keep the output opaque even at alpha zero.
    if (alphaMode > 4.5) return float4(texel.bbb, 1.0);
    if (alphaMode > 3.5) return float4(texel.ggg, 1.0);
    if (alphaMode > 2.5) return float4(texel.rrr, 1.0);
    if (alphaMode > 1.5) return float4(texel.aaa, 1.0);
    return float4(lerp(bg, texel.rgb, texel.a), 1.0);
}

struct StarOut { float4 pos : SV_POSITION; float3 local : TEXCOORD0; };

StarOut VSStar(uint id : SV_VertexID, float3 star : POSITION) {
    // Invert VSMain's screen-to-image transform. The centre retains its
    // fractional position even when two stars share a bitmap pixel.
    float2 p = star.xy * solidColor.w - 0.5;
    float s = sin(rotation), c = cos(rotation);
    float2 center = float2(p.x*c + p.y*s, p.y*c - p.x*s) * float2(2,-2) * imageScale + offset;
    float radius = max(0.65, star.z * solidColor.z);
    float2 corner = float2(id >= 2 ? 1 : -1, (id & 1) ? 1 : -1);
    float2 delta = corner * (radius + 2.5);
    StarOut o;
    o.pos = float4(center + delta * solidColor.xy, 0, 1);
    o.local = float3(delta, radius);
    return o;
}

float4 PSStar(StarOut input) : SV_TARGET {
    // Only the radius changes with zoom. The antialiased rim stays one
    // display pixel wide, with a faint glow just outside the disc.
    float2 ndc = input.pos.xy * solidColor.xy * float2(1,-1) + float2(-1,1);
    if (any(abs(ndc - offset) > imageScale)) discard;
    float d = length(input.local.xy) - input.local.z;
    float halo = max(d, 0.0);
    float light = 0.84 * (1.0 - smoothstep(-0.55, 0.55, d)) + 0.16 * exp(-halo*halo);
    return float4(light.xxx, 0);
}
)";

// One small instance per star. Pan, zoom and resizing only change the
// existing view constants. Keep the bitmap available if setup fails.
struct StarRenderer {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11Buffer> points;
    UINT count = 0;

    bool prepare() {
        if (blend) return true;
        ComPtr<ID3DBlob> v, p;
        if (FAILED(D3DCompile(kShaderSource, sizeof(kShaderSource)-1, "STAR", nullptr, nullptr,
                              "VSStar", "vs_4_0", 0, 0, &v, nullptr)) ||
            FAILED(D3DCompile(kShaderSource, sizeof(kShaderSource)-1, "STAR", nullptr, nullptr,
                              "PSStar", "ps_4_0", 0, 0, &p, nullptr))) return false;
        D3D11_INPUT_ELEMENT_DESC element{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                                         D3D11_INPUT_PER_INSTANCE_DATA, 1};
        if (FAILED(g_device->CreateInputLayout(&element, 1, v->GetBufferPointer(), v->GetBufferSize(), &layout)) ||
            FAILED(g_device->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs)) ||
            FAILED(g_device->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &ps))) return false;
        D3D11_BLEND_DESC desc{};
        auto& target = desc.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = target.DestBlend = D3D11_BLEND_ONE;
        target.SrcBlendAlpha = D3D11_BLEND_ZERO;
        target.DestBlendAlpha = D3D11_BLEND_ONE;
        target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        return SUCCEEDED(g_device->CreateBlendState(&desc, &blend));
    }

    void upload(std::span<const extract::ChartStar> stars) {
        if (stars.empty() || stars.size_bytes() > UINT32_MAX || !prepare()) return;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = UINT(stars.size_bytes());
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA data{stars.data(), 0, 0};
        if (SUCCEEDED(g_device->CreateBuffer(&desc, &data, &points))) count = UINT(stars.size());
    }

    void draw() const {
        if (!points || g_image_view == ImageView::Alpha) return;
        UINT stride = sizeof(extract::ChartStar), offset = 0;
        ID3D11Buffer* buffer = points.Get();
        g_context->IASetInputLayout(layout.Get());
        g_context->IASetVertexBuffers(0, 1, &buffer, &stride, &offset);
        g_context->VSSetShader(vs.Get(), nullptr, 0);
        g_context->PSSetShader(ps.Get(), nullptr, 0);
        g_context->OMSetBlendState(blend.Get(), nullptr, UINT32_MAX);
        g_context->DrawInstanced(4, count, 0, 0);
        g_context->OMSetBlendState(nullptr, nullptr, UINT32_MAX);
        buffer = nullptr;
        g_context->IASetVertexBuffers(0, 1, &buffer, &stride, &offset);
    }
} g_stars;

// One D3D SRV per decoded page, independent of the atlas's dimensions.
// Lower-resolution tiles remain visible while higher-resolution ones stream.
using detail::PimgStream;
struct PageCache {
    ComPtr<ID3D11ShaderResourceView> srv;
    bool failed=false;
    uint64_t lastUse=0,bytes=0;
};
struct PimgState {
    extract::WorldMap atlas;
    ComPtr<ID3D11BlendState> blend;
    detail::MapOverlay overlay;
    std::map<uint32_t,MftData> entries;
    std::shared_ptr<const std::string> path;
    // Keep independent resolution buckets, including the low-resolution fit tiles.
    std::map<std::pair<uint32_t,uint32_t>,PageCache> cache;
    uint64_t generation=0,frame=0,bytes=0;
    std::wstring status=L"PIMG: loading pages...";
};
std::unique_ptr<PimgStream> g_pimg_stream;
std::unique_ptr<PimgState> g_pimg;
uint64_t g_pimg_generation=0;
constexpr uint64_t kPimgBudget=128ull*1024*1024;
constexpr size_t kPimgCacheCount=16384;

void clear_pimg() {
    ++g_pimg_generation;
    if(g_pimg_stream) g_pimg_stream->reset(g_pimg_generation);
    g_pimg.reset();
    if(g_hwnd) KillTimer(g_hwnd,PIMG_TIMER);
}

ComPtr<ID3D11ShaderResourceView> page_srv(uint32_t w,uint32_t h,const uint8_t* rgba) {
    ComPtr<ID3D11ShaderResourceView> result;
    if(!w || !h || !rgba) return result;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w; desc.Height=h; desc.MipLevels=1; desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sub{rgba,w*4,0};
    ComPtr<ID3D11Texture2D> texture;
    if(SUCCEEDED(g_device->CreateTexture2D(&desc,&sub,&texture)))
        g_device->CreateShaderResourceView(texture.Get(),nullptr,&result);
    return result;
}

void draw_page(const detail::PimgRect& r,ID3D11ShaderResourceView* srv,float mode,uint32_t solid=0,
               const extract::MapClip* clip=nullptr) {
    const COLORREF bg=g_image_background;
    ViewParams v{float((r.x1-r.x0)/g_client_width),float((r.y1-r.y0)/g_client_height),
        float((r.x0+r.x1)/g_client_width-1.),float(1.-(r.y0+r.y1)/g_client_height),
        mode==1.f || clip ? float(g_rotation_quarters)*kPi*.5f : 0.f,
        static_cast<float>(g_image_view),mode,0,
        {GetRValue(bg)/255.f,GetGValue(bg)/255.f,GetBValue(bg)/255.f,bg==CLR_INVALID?1.f:0.f},
        {float(solid&255)/255.f,float((solid>>8)&255)/255.f,float((solid>>16)&255)/255.f,float(solid>>24)/255.f}};
    if (clip) std::copy(clip->begin(), clip->end(), v.solid);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if(FAILED(g_context->Map(g_view_cbuffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped))) return;
    std::memcpy(mapped.pData,&v,sizeof(v));
    g_context->Unmap(g_view_cbuffer.Get(),0);
    g_context->PSSetShaderResources(0,1,&srv);
    g_context->Draw(4,0);
}

void render_pimg() {
    auto& state=*g_pimg;
    ++state.frame;
    const auto& atlas = state.atlas;
    const bool world = !atlas.levels.empty();
    size_t level = 0;
    if (world) {
        const auto [w, h] = atlas.size;
        auto tx = detail::PimgTransform(w,h,g_client_width,g_client_height,g_zoom,g_pan_x,g_pan_y,g_rotation_quarters);
        level = atlas.level(tx.scale);
        state.overlay.units = atlas.levels[level].units;
    }
    const auto& view = atlas.image.views[level];
    detail::PimgTransform transform(view.width(),view.height(),g_client_width,g_client_height,
                                   g_zoom,g_pan_x,g_pan_y,g_rotation_quarters);
    static const extract::WorldLayout raw;
    const auto& layout = world ? atlas.levels[level] : raw;
    const auto backgrounds = layout.background_count;
    const auto detail_scale = extract::map_styles[unsigned(extract::MapKind::Map)].minimum;
    const bool overview = backgrounds && transform.scale / state.overlay.units < detail_scale;
    struct Visible { size_t index; detail::PimgRect rect; double priority; };
    std::vector<Visible> visible;
    size_t visible_backgrounds=0;
    for(size_t i=0;i<(overview ? backgrounds : view.pages.size());++i) {
        auto r=transform.page(view,view.pages[i],i<backgrounds ? layout.background_span : 1);
        if(!transform.visible(r)) continue;
        if(i<backgrounds) ++visible_backgrounds;
        double dx=(r.x0+r.x1-g_client_width)*.5,dy=(r.y0+r.y1-g_client_height)*.5;
        visible.push_back({i,r,dx*dx+dy*dy});
    }
    const auto native=std::max(view.tileW,view.tileH);
    uint32_t detail_target=extract::pimg_page_target(native*transform.scale,native);
    uint32_t background_target=extract::pimg_page_target(native*layout.background_span*transform.scale,native);
    // Respect the cache budget for a very large fit view. Never skip alternating
    // pages. Adjust the requested per-page resolution instead.
    const auto budget = backgrounds ? kPimgBudget/4 : kPimgBudget/2;
    while(detail_target>8 && (visible.size()-visible_backgrounds)*detail_target*detail_target*4>budget)
        detail_target=(detail_target+1)/2;
    while(background_target>8 && visible_backgrounds*background_target*background_target*4>budget)
        background_target=(background_target+1)/2;
    for(auto& r:g_pimg_stream->take()) {
        if(r.generation!=state.generation) continue;
        auto& c=state.cache[{r.id,r.target}];
        if(!r.error.empty()) {
            c.failed=true;
            std::string msg="PIMG page "+std::to_string(r.id)+": "+r.error+"\n";
            OutputDebugStringA(msg.c_str());
            continue;
        }
        if(c.srv) continue;
        if (world) {
            const auto l = r.id % atlas.levels.size(), i = r.id / atlas.levels.size();
            if (i >= atlas.levels[l].background_count)
                extract::blend_map_edge(r.pixels, atlas.image.views[l].pages[i], atlas.levels[l].units,
                                        atlas.marks);
        }
        auto srv=page_srv(r.pixels.width,r.pixels.height,r.pixels.rgba.data());
        if(!srv) { c.failed=true; continue; }
        state.bytes-=c.bytes;
        c.srv=std::move(srv); c.failed=false; c.lastUse=state.frame;
        c.bytes=uint64_t(r.pixels.width)*r.pixels.height*4; state.bytes+=c.bytes;
    }
    draw_page({0,0,double(g_client_width),double(g_client_height)},nullptr,2);
    // Keep the two passes in painter's order, nearest tiles first within each.
    auto middle = visible.begin() + visible_backgrounds;
    auto nearest = [](const Visible& a,const Visible& b){return a.priority<b.priority;};
    std::sort(visible.begin(),middle,nearest);
    std::sort(middle,visible.end(),nearest);
    std::vector<PimgStream::Job> wanted;
    size_t ready=0,failed=0,missing=0;
    if (state.blend) g_context->OMSetBlendState(state.blend.Get(), nullptr, UINT32_MAX);
    for(const auto& v:visible) {
        const auto& pg=view.pages[v.index];
        const auto target=v.index<backgrounds ? background_target : detail_target;
        auto draw = [&](ID3D11ShaderResourceView* srv) {
            if (backgrounds && v.index>=backgrounds) {
                for (const auto& clip : layout.clips[v.index-backgrounds])
                    draw_page(v.rect,srv,5,0,&clip);
            } else if (!view.clips.empty()) {
                for (const auto& clip : view.clips[v.index]) draw_page(v.rect,srv,6,0,&clip);
            } else draw_page(v.rect,srv,1);
        };
        if(pg.is_solid()) {
            draw_page(v.rect,nullptr,3,pg.rgba);
            ++ready; continue;
        }
        if(!pg.fileId) { ++missing; continue; }
        // A world tile's opacity depends on its placement. Include the
        // level and page in the job ID even when the source file is shared.
        const uint32_t id = world ? uint32_t(v.index * atlas.levels.size() + level) : pg.fileId;
        auto key=std::make_pair(id,target);
        auto exact=state.cache.find(key);
        if(exact!=state.cache.end() && exact->second.srv) {
            exact->second.lastUse=state.frame;
            draw(exact->second.srv.Get());
            ++ready; continue;
        }
        // Prefer a cached sharper image or the largest available coarser
        // mip while this zoom's exact bucket is being loaded.
        auto best=state.cache.end();
        for(auto it=state.cache.lower_bound({id,0});
            it!=state.cache.end() && it->first.first==id;++it) {
            if(!it->second.srv) continue;
            best=it;
            if(it->first.second>=target) break;
        }
        if(best!=state.cache.end()) {
            best->second.lastUse=state.frame;
            draw(best->second.srv.Get());
        }
        if(exact!=state.cache.end() && exact->second.failed) {
            exact->second.lastUse=state.frame;
            ++failed; continue;
        }
        auto entry=state.entries.find(pg.fileId);
        if(entry!=state.entries.end()) wanted.push_back({state.generation,id,target,entry->second,state.path});
        else ++missing;
    }
    if (state.blend) g_context->OMSetBlendState(nullptr, nullptr, UINT32_MAX);
    // Evict old off-screen pages first. Loaded pages are never discarded merely
    // because their sequential page index exceeds an arbitrary threshold.
    if(state.bytes>kPimgBudget || state.cache.size()>kPimgCacheCount) {
        std::vector<std::pair<uint64_t,std::pair<uint32_t,uint32_t>>> order;
        for(const auto& kv:state.cache)
            if(kv.second.lastUse!=state.frame) order.emplace_back(kv.second.lastUse,kv.first);
        std::sort(order.begin(),order.end());
        for(const auto& kv:order) {
            if(state.bytes<=kPimgBudget && state.cache.size()<=kPimgCacheCount) break;
            auto it=state.cache.find(kv.second);
            state.bytes-=it->second.bytes; state.cache.erase(it);
        }
        // Visible fallback mips may temporarily exceed the target budget
        // during zoom transitions. They become evictable when the requested
        // mip arrives; never evict the only visible tile to create a hole.
    }
    state.status=L"PIMG: "+std::to_wstring(ready)+L"/"+std::to_wstring(visible.size())+
        L" visible pages at requested "+std::to_wstring(overview ? background_target : detail_target)+L" px/page";
    if(failed || missing) state.status+=L"; "+std::to_wstring(failed)+L" failed, "+std::to_wstring(missing)+L" missing";
    bool busy=g_pimg_stream->schedule(state.generation,wanted);
    if(busy) SetTimer(g_hwnd,PIMG_TIMER,30,nullptr); else KillTimer(g_hwnd,PIMG_TIMER);
    if (state.overlay.units) {
        g_context->OMSetRenderTargets(0, nullptr, nullptr);
        state.overlay.draw(g_swapchain.Get(), view, transform, atlas);
    }
}

void create_render_target() {
    g_rtv.Reset();
    ComPtr<ID3D11Texture2D> back_buffer;
    if (FAILED(g_swapchain->GetBuffer(0, IID_PPV_ARGS(&back_buffer)))) {
        return;
    }
    g_device->CreateRenderTargetView(back_buffer.Get(), nullptr, &g_rtv);
}

bool create_device_and_swapchain(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = static_cast<UINT>(g_client_width);
    scd.BufferDesc.Height = static_cast<UINT>(g_client_height);
    scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.BufferDesc.RefreshRate.Numerator = 60;
    scd.BufferDesc.RefreshRate.Denominator = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = hwnd;
    scd.SampleDesc.Count = 1;
    scd.SampleDesc.Quality = 0;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL obtained{};

    constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                                                ARRAYSIZE(levels), D3D11_SDK_VERSION, &scd, &g_swapchain, &g_device,
                                                &obtained, &g_context);
    if (FAILED(hr)) {
        // Fall back to the software rasterizer so the app still runs on a
        // machine without a usable GPU driver.
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels),
                                            D3D11_SDK_VERSION, &scd, &g_swapchain, &g_device, &obtained, &g_context);
    }
    return SUCCEEDED(hr);
}

bool create_shaders() {
    ComPtr<ID3DBlob> vs_blob;
    ComPtr<ID3DBlob> ps_blob;
    ComPtr<ID3DBlob> error_blob;

    HRESULT hr = D3DCompile(kShaderSource, sizeof(kShaderSource) - 1, "castlemist_image_shader", nullptr, nullptr, "VSMain",
                             "vs_4_0", 0, 0, &vs_blob, &error_blob);
    if (FAILED(hr)) {
        return false;
    }

    hr = D3DCompile(kShaderSource, sizeof(kShaderSource) - 1, "castlemist_image_shader", nullptr, nullptr, "PSMain", "ps_4_0",
                     0, 0, &ps_blob, &error_blob);
    if (FAILED(hr)) {
        return false;
    }

    hr = g_device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &g_vertex_shader);
    if (FAILED(hr)) {
        return false;
    }

    hr = g_device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &g_pixel_shader);
    return SUCCEEDED(hr);
}

bool create_sampler() {
    D3D11_SAMPLER_DESC desc{};
    desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    desc.MaxLOD = D3D11_FLOAT32_MAX;
    return SUCCEEDED(g_device->CreateSamplerState(&desc, &g_sampler));
}

bool create_view_cbuffer() {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(ViewParams);
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(g_device->CreateBuffer(&desc, nullptr, &g_view_cbuffer));
}

void upload_view_cbuffer() {
    if (!g_context || !g_view_cbuffer) {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(g_context->Map(g_view_cbuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        const bool sideways = g_rotation_quarters % 2 != 0;
        const float w = float(sideways ? g_tex_height : g_tex_width) / std::max(1, g_client_width);
        const float h = float(sideways ? g_tex_width : g_tex_height) / std::max(1, g_client_height);
        const float scale = g_zoom / std::max(w, h);
        const COLORREF bg = g_video_texture ? RGB(26, 26, 31) : g_image_background;
        ViewParams params{w * scale, h * scale, -2 * g_pan_x * g_zoom, 2 * g_pan_y * g_zoom,
                          static_cast<float>(g_rotation_quarters) * (kPi * 0.5f),
                          g_video_texture ? 0.0f : static_cast<float>(g_image_view), 0, 0,
                          {GetRValue(bg) / 255.f, GetGValue(bg) / 255.f, GetBValue(bg) / 255.f,
                           bg == CLR_INVALID ? 1.f : 0.f}};
        if (g_stars.points) {
            params.tile_mode = 4;
            params.solid[0] = 2.f / g_client_width;
            params.solid[1] = 2.f / g_client_height;
            // Grow markers more slowly than their separation so zooming
            // resolves clusters. Keep the chart itself at the exact scale.
            params.solid[2] = std::sqrt(scale);
            params.solid[3] = 1.f / extract::ChartStar::side;
        }
        std::memcpy(mapped.pData, &params, sizeof(params));
        g_context->Unmap(g_view_cbuffer.Get(), 0);
    }
}

} // namespace

bool initialize(HWND target_window) {
    g_hwnd = target_window;

    RECT rc;
    GetClientRect(target_window, &rc);
    g_client_width = std::max<int>(1, rc.right - rc.left);
    g_client_height = std::max<int>(1, rc.bottom - rc.top);

    if (!create_device_and_swapchain(target_window)) {
        return false;
    }

    create_render_target();

    if (!create_shaders() || !create_sampler() || !create_view_cbuffer()) {
        return false;
    }

    return true;
}

void shutdown() {
    g_stars = {};
    clear_pimg();
    g_pimg_stream.reset();
    g_view_cbuffer.Reset();
    g_video_texture.Reset();
    g_texture_view.Reset();
    g_sampler.Reset();
    g_pixel_shader.Reset();
    g_vertex_shader.Reset();
    g_rtv.Reset();
    g_swapchain.Reset();
    g_context.Reset();
    g_device.Reset();
    g_hwnd = nullptr;
}

void on_resize(int width, int height) {
    if (!g_swapchain || width <= 0 || height <= 0) {
        return;
    }

    g_client_width = width;
    g_client_height = height;

    g_context->OMSetRenderTargets(0,nullptr,nullptr);
    if (g_pimg) g_pimg->overlay.release_target();
    g_rtv.Reset();
    g_swapchain->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
    create_render_target();
}

void set_texture(uint32_t dxgi_format, uint32_t width, uint32_t height, uint32_t sys_mem_pitch, const uint8_t* data,
                 std::span<const extract::ChartStar> stars) {
    clear_texture();

    if (!g_device || data == nullptr || width == 0 || height == 0) {
        return;
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = static_cast<DXGI_FORMAT>(dxgi_format);
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sub{};
    sub.pSysMem = data;
    sub.SysMemPitch = sys_mem_pitch;

    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(g_device->CreateTexture2D(&desc, &sub, &texture))) {
        return;
    }

    if (FAILED(g_device->CreateShaderResourceView(texture.Get(), nullptr, &g_texture_view))) {
        return;
    }

    g_tex_width = width;
    g_tex_height = height;
    g_stars.upload(stars);
    g_has_texture = true;
    g_rotation_quarters = 0; // a newly selected image always starts unrotated
    reset_view();
}

void clear_texture() {
    clear_pimg();
    g_stars.points.Reset();
    g_texture_view.Reset();
    g_has_texture = false;
    g_video_texture.Reset();
    g_video_width = 0;
    g_video_height = 0;
}

bool pimg_active() { return bool(g_pimg); }
bool star_chart_active() { return bool(g_stars.points); }
std::wstring pimg_status() {
    if (!g_pimg) return {};
    return g_pimg->overlay.hint.empty() ? g_pimg->status : g_pimg->overlay.hint;
}
unsigned pimg_map_units() { return g_pimg ? g_pimg->overlay.units : 0; }
unsigned pimg_layers() { return g_pimg ? g_pimg->overlay.layers : 0; }
void set_pimg_layers(unsigned mask) {
    if (g_pimg) {
        g_pimg->overlay.layers = mask;
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}
void pimg_hover(int x, int y) {
    if (!pimg_map_units()) return;
    g_pimg->overlay.cursor = {x, y};
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void set_pimg(Gw2Dat& dat, const extract::PimgView& view) {
    extract::WorldMap raw;
    raw.image.views.push_back(view);
    extract::prepare_map_preview(dat, raw.image.views.back());
    set_world_map(dat, std::move(raw));
}

extract::World current_world() {
    return g_pimg ? g_pimg->atlas.world : extract::World::Tyria;
}

const extract::WorldMap* current_atlas() {
    return g_pimg && !g_pimg->atlas.levels.empty() ? &g_pimg->atlas : nullptr;
}

void set_world_map(Gw2Dat& dat, extract::WorldMap&& world) {
    clear_texture();
    if (!g_device || world.image.views.empty()) return;
    auto state = std::make_unique<PimgState>();
    state->atlas = std::move(world);
    if (!state->atlas.levels.empty()) {
        D3D11_BLEND_DESC desc{};
        auto& target = desc.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
        target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        target.SrcBlendAlpha = D3D11_BLEND_ZERO;
        target.DestBlendAlpha = D3D11_BLEND_ONE;
        target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        g_device->CreateBlendState(&desc, &state->blend);
        state->overlay.units = state->atlas.levels.front().units;
        g_image_view = ImageView::RGB;
    }
    state->generation=g_pimg_generation;
    state->path=std::make_shared<const std::string>(dat.file_info.file_path);
    for (const auto& view : state->atlas.image.views) for(const auto& pg:view.pages) {
        if(pg.is_solid() || !pg.fileId || state->entries.count(pg.fileId)) continue;
        uint32_t base=get_by_base_id(dat,pg.fileId);
        if(base && base<=dat.mft_data_list.size()) state->entries.emplace(pg.fileId,dat.mft_data_list[base-1]);
    }
    if(!g_pimg_stream) g_pimg_stream=std::make_unique<PimgStream>();
    g_pimg_stream->reset(state->generation);
    g_pimg=std::move(state);
    const auto& view = g_pimg->atlas.image.views.front();
    g_tex_width=view.width(); g_tex_height=view.height();
    g_rotation_quarters=0; reset_view();
}

bool begin_video(uint32_t width, uint32_t height) {
    g_stars.points.Reset();
    if(g_pimg) clear_pimg();
    if (!g_device || width == 0 || height == 0) {
        return false;
    }
    if (g_video_texture && g_video_width == width && g_video_height == height) {
        // Same movie dimensions as the last one: keep the resource and its view.
        g_has_texture = true;
        return true;
    }

    g_texture_view.Reset();
    g_video_texture.Reset();
    g_has_texture = false;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; // matches Bink's BINKSURFACE32BGRA/x
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &g_video_texture))) {
        return false;
    }
    if (FAILED(g_device->CreateShaderResourceView(g_video_texture.Get(), nullptr, &g_texture_view))) {
        g_video_texture.Reset();
        return false;
    }

    g_video_width = width;
    g_video_height = height;
    g_tex_width = width;
    g_tex_height = height;
    g_has_texture = true;
    g_rotation_quarters = 0;
    reset_view();
    return true;
}

void update_video(const uint8_t* bgra, uint32_t pitch) {
    if (!g_context || !g_video_texture || bgra == nullptr || pitch == 0) {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(g_context->Map(g_video_texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return;
    }
    // D3D hands back its own row pitch, which is rarely the frame's own -- copy
    // row by row unless they happen to agree.
    if (mapped.RowPitch == pitch) {
        std::memcpy(mapped.pData, bgra, static_cast<size_t>(pitch) * g_video_height);
    } else {
        auto* dst = static_cast<uint8_t*>(mapped.pData);
        const uint32_t row = std::min<uint32_t>(pitch, mapped.RowPitch);
        for (uint32_t y = 0; y < g_video_height; ++y) {
            std::memcpy(dst + static_cast<size_t>(y) * mapped.RowPitch, bgra + static_cast<size_t>(y) * pitch, row);
        }
    }
    g_context->Unmap(g_video_texture.Get(), 0);
    g_has_texture = true;
}

void set_view(float zoom, float pan_x, float pan_y) {
    g_zoom = std::clamp(zoom, 0.05f, g_pimg ? 1024.f : 40.f);
    g_pan_x = pan_x;
    g_pan_y = pan_y;
}

void reset_view() {
    g_zoom = 1.0f;
    g_pan_x = 0.0f;
    g_pan_y = 0.0f;
}

void set_rotation(int quarter_turns) {
    int normalized = quarter_turns % 4;
    if (normalized < 0) {
        normalized += 4;
    }
    g_rotation_quarters = normalized;
}

void set_image_view(ImageView view) {
    g_image_view = view;
}

ImageView image_view() {
    return g_image_view;
}

void set_image_background(COLORREF color) {
    g_image_background = color;
}

void render() {
    if (!g_context || !g_rtv || !g_swapchain) {
        return;
    }

    const float background[4] = {0.10f, 0.10f, 0.12f, 1.0f};
    ID3D11RenderTargetView* rtvs[] = {g_rtv.Get()};
    g_context->OMSetRenderTargets(1, rtvs, nullptr);
    g_context->ClearRenderTargetView(g_rtv.Get(), background);

    if ((g_has_texture && g_texture_view) || g_pimg) {
        D3D11_VIEWPORT viewport{0, 0, float(g_client_width), float(g_client_height), 0, 1};
        g_context->RSSetViewports(1, &viewport);

        g_context->IASetInputLayout(nullptr);
        g_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        g_context->VSSetShader(g_vertex_shader.Get(), nullptr, 0);
        g_context->PSSetShader(g_pixel_shader.Get(), nullptr, 0);

        ID3D11Buffer* cbuffers[] = {g_view_cbuffer.Get()};
        g_context->VSSetConstantBuffers(0, 1, cbuffers);
        g_context->PSSetConstantBuffers(0, 1, cbuffers);

        ID3D11SamplerState* samplers[] = {g_sampler.Get()};
        g_context->PSSetSamplers(0, 1, samplers);

        if(g_pimg) render_pimg();
        else {
            upload_view_cbuffer();
            ID3D11ShaderResourceView* srv=g_texture_view.Get();
            g_context->PSSetShaderResources(0,1,&srv);
            g_context->Draw(4,0);
            g_stars.draw();
        }
        ID3D11ShaderResourceView* none=nullptr;
        g_context->PSSetShaderResources(0,1,&none);
    }

    g_swapchain->Present(1, 0);
}

} // namespace castlemist::gfx

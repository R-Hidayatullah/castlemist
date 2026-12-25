#pragma once

#include <bgfx/bgfx.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <vector>
#include <cstdint>

namespace castlemist::gw2bgfxview::detail {
// The same v11 D3D11 shader container as CharacterPreview. Draw an opaque
// precomposited UI crop BEFORE model geometry, with no depth writes. No
// screen readback or second bgfx device is needed.
struct PaperDollBackground {
    bgfx::ProgramHandle program=BGFX_INVALID_HANDLE;
    bgfx::UniformHandle sampler=BGFX_INVALID_HANDLE;
    bgfx::VertexBufferHandle vb=BGFX_INVALID_HANDLE;
    bgfx::TextureHandle texture=BGFX_INVALID_HANDLE;
    static bgfx::ShaderHandle compile(bool vertex) {
        static constexpr char source[]=R"(
struct V { float4 p : SV_Position; float2 uv : TEXCOORD0; };
#ifdef VERTEX
V main(float3 p : POSITION, float2 uv : TEXCOORD0) { V o; o.p=float4(p,1); o.uv=uv; return o; }
#else
Texture2D ui : register(t0); SamplerState uiState : register(s0);
float4 main(V i) : SV_Target { return ui.Sample(uiState,i.uv); }
#endif
)";
        Microsoft::WRL::ComPtr<ID3DBlob> code, messages;
        const D3D_SHADER_MACRO defs[]={{"VERTEX","1"},{nullptr,nullptr}};
        if (FAILED(D3DCompile(source,sizeof(source)-1,nullptr,vertex?defs:nullptr,nullptr,"main",vertex?"vs_5_0":"ps_5_0",0,0,&code,&messages))) return BGFX_INVALID_HANDLE;
        std::vector<uint8_t> bytes;
        auto write=[&](auto v) { const auto* p=reinterpret_cast<const uint8_t*>(&v); bytes.insert(bytes.end(),p,p+sizeof(v)); };
        write(vertex?'V':'F'); write('S'); write('H'); write(uint8_t(11));
        write(uint32_t(0)); write(uint32_t(0)); write(uint16_t(0));
        write(uint32_t(code->GetBufferSize()));
        const auto* p=static_cast<const uint8_t*>(code->GetBufferPointer()); bytes.insert(bytes.end(),p,p+code->GetBufferSize());
        write(uint8_t(0)); write(uint8_t(vertex?2:0));
        if(vertex) { write(uint16_t(1)); write(uint16_t(16)); } // Position, TexCoord0
        write(uint16_t(0));
        return bgfx::createShader(bgfx::copy(bytes.data(),uint32_t(bytes.size())));
    }
    bool prepare() {
        if(bgfx::isValid(program) && bgfx::isValid(vb) && bgfx::isValid(sampler)) return true;
        auto vs=compile(true), fs=compile(false);
        if(bgfx::isValid(vs)&&bgfx::isValid(fs)) program=bgfx::createProgram(vs,fs);
        if(bgfx::isValid(vs)) bgfx::destroy(vs);
        if(bgfx::isValid(fs)) bgfx::destroy(fs);
        if(!bgfx::isValid(program)) return false;
        sampler=bgfx::createUniform("s_heroPaperDoll",bgfx::UniformType::Sampler);
        static constexpr float vertices[][5]={{-1,1,0,0,0},{1,1,0,1,0},{1,-1,0,1,1},{-1,1,0,0,0},{1,-1,0,1,1},{-1,-1,0,0,1}};
        bgfx::VertexLayout layout;
        layout.begin().add(bgfx::Attrib::Position,3,bgfx::AttribType::Float).add(bgfx::Attrib::TexCoord0,2,bgfx::AttribType::Float).end();
        vb=bgfx::createVertexBuffer(bgfx::copy(vertices,sizeof(vertices)),layout);
        if(bgfx::isValid(vb)&&bgfx::isValid(sampler)) return true;
        release(); return false;
    }
    void clear() { if(bgfx::isValid(texture)) bgfx::destroy(texture); texture=BGFX_INVALID_HANDLE; }
    bool set(unsigned w,unsigned h,const std::vector<uint8_t>& rgba) {
        clear();
        if(!w || !h || w>2048 || h>2048 || rgba.size()!=size_t(w)*h*4 || !prepare()) return false;
        texture=bgfx::createTexture2D(uint16_t(w),uint16_t(h),false,1,bgfx::TextureFormat::RGBA8,
            BGFX_SAMPLER_U_CLAMP|BGFX_SAMPLER_V_CLAMP,bgfx::copy(rgba.data(),uint32_t(rgba.size())));
        return bgfx::isValid(texture);
    }
    void draw(bgfx::ViewId view) {
        if(!bgfx::isValid(texture) || !bgfx::isValid(program)) return;
        bgfx::setVertexBuffer(0,vb);
        bgfx::setTexture(0,sampler,texture);
        bgfx::setState(BGFX_STATE_WRITE_RGB|BGFX_STATE_WRITE_A);
        bgfx::submit(view,program);
    }
    void release() {
        clear();
        if(bgfx::isValid(program)) bgfx::destroy(program);
        if(bgfx::isValid(vb)) bgfx::destroy(vb);
        if(bgfx::isValid(sampler)) bgfx::destroy(sampler);
        *this={};
    }
};
} // namespace castlemist::gw2bgfxview::detail

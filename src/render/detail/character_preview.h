#pragma once

#include <bgfx/bgfx.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstring>
#include <string>
#include <vector>

namespace castlemist::gw2bgfxview::detail {

// The character is assembled on a separate D3D11 device. Reuse its original
// vertex buffers, texture bindings and live bone palette for the inspection
// modes so changing the view never has to rebuild or re-pose the character.
struct CharacterPreview {
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle transform = BGFX_INVALID_HANDLE, bones = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle settings = BGFX_INVALID_HANDLE, albedo = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle normal = BGFX_INVALID_HANDLE;

    static constexpr char source[] = R"(
struct Surface {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
};
#ifdef VERTEX
cbuffer Preview : register(b0) {
    row_major float4x4 previewVP;
    row_major float4x4 previewBones[255];
    float4 previewSettings;
};
Surface main(float3 p : POSITION, float3 n : NORMAL, float2 uv : TEXCOORD0,
             uint4 indices : BLENDINDICES, float4 weights : BLENDWEIGHT) {
    float4x4 m = previewBones[0];
    if (previewSettings.x > 0) {
        m = previewBones[indices.x] * weights.x + previewBones[indices.y] * weights.y
          + previewBones[indices.z] * weights.z + previewBones[indices.w] * weights.w;
    }
    Surface o;
    float4 world = mul(m, float4(p,1));
    o.position = mul(previewVP, world);
    o.world = world.xyz;
    if (previewSettings.y > 0) n = n.zyx * 2 - 1;
    o.normal = mul((float3x3)m, n);
    o.uv = uv;
    return o;
}
#else
cbuffer Preview : register(b0) { float4 previewSettings; };
Texture2D base : register(t0);
Texture2D bump : register(t1);
SamplerState baseState : register(s0);
SamplerState bumpState : register(s1);
float4 main(Surface i) : SV_Target {
    if (previewSettings.w == 2) return float4(.79,.87,.97,1);
    float3 n = normalize(i.normal);
    float4 color = float4(.88,.89,.91,1);
    if (previewSettings.w == 0) {
        color = base.Sample(baseState, i.uv);
        if (previewSettings.z > 0) {
            float3 dx = ddx(i.world), dy = ddy(i.world);
            float2 u = ddx(i.uv), v = ddy(i.uv);
            float3 a = cross(dy, n), b = cross(n, dx);
            float3 t = a * u.x + b * v.x, bt = a * u.y + b * v.y;
            float scale = rsqrt(max(1e-12, max(dot(t,t), dot(bt,bt))));
            float2 xy = bump.Sample(bumpState, i.uv).rg * 2 - 1;
            n = normalize(n * sqrt(saturate(1-dot(xy,xy))) + scale * (xy.x*t + xy.y*bt));
        }
    }
    float key = saturate(dot(n, normalize(float3(-.4,.7,-.7))));
    float fill = saturate(dot(n, normalize(float3(.8,.25,.4))));
    float3 lit = color.rgb * (.37 + .76*key + .24*fill);
    // Match the reconstructed Full renderer's highlight rolloff and gamma.
    if (previewSettings.w == 0)
        lit = pow(saturate(1 - exp(-1.05*lit)), 1.0/2.2);
    return float4(lit, color.a);
}
#endif
)";

    // bgfx's D3D11 reader takes a v11 header followed by DXBC. The constant
    // offsets are bytes, the counts are float4 registers. Attribute IDs are
    // the stable serialized IDs from bgfx's vertexlayout.cpp.
    static bgfx::ShaderHandle compile(bool vertex, std::string& error, const char* landscape = nullptr) {
        const char* shader = landscape ? landscape : source;
        Microsoft::WRL::ComPtr<ID3DBlob> code, messages;
        const D3D_SHADER_MACRO defines[] = {{"VERTEX", "1"}, {nullptr, nullptr}};
        if (FAILED(D3DCompile(shader, std::strlen(shader), nullptr, vertex ? defines : nullptr,
                              nullptr, "main", vertex ? "vs_5_0" : "ps_5_0", 0, 0, &code, &messages))) {
            error = messages ? static_cast<const char*>(messages->GetBufferPointer()) : "Preview shader failed.";
            return BGFX_INVALID_HANDLE;
        }
        std::vector<uint8_t> data;
        auto write = [&](auto value) {
            auto p = reinterpret_cast<const uint8_t*>(&value);
            data.insert(data.end(), p, p + sizeof(value));
        };
        auto uniform = [&](const char* name, bgfx::UniformType::Enum type, uint8_t count, uint16_t offset) {
            const auto len = uint8_t(std::strlen(name));
            write(len);
            data.insert(data.end(), name, name + len);
            write(uint8_t(type));
            write(count);
            write(offset);
            write(uint16_t(type == bgfx::UniformType::Mat4 ? 4 * count : count));
            write(uint32_t(0)); // unused texture metadata
        };
        write(vertex ? 'V' : 'F'); write('S'); write('H'); write(uint8_t(11));
        write(uint32_t(0)); write(uint32_t(0));
        write(uint16_t(landscape ? (vertex ? 1 : 2) : (vertex ? 3 : 1)));
        if (vertex) {
            uniform("previewVP", bgfx::UniformType::Mat4, 1, 0);
            if (!landscape) uniform("previewBones", bgfx::UniformType::Mat4, 255, 64);
        }
        if (!vertex || !landscape)
            uniform("previewSettings", bgfx::UniformType::Vec4, 1, vertex ? 256*64 : 0);
        if (!vertex && landscape) uniform("meadowDetails", bgfx::UniformType::Vec4, 1, 16);
        const auto bytes = static_cast<const uint8_t*>(code->GetBufferPointer());
        write(uint32_t(code->GetBufferSize()));
        data.insert(data.end(), bytes, bytes + code->GetBufferSize());
        write(uint8_t(0));
        write(uint8_t(vertex ? (landscape ? 3 : 5) : 0));
        if (vertex) {
            write(uint16_t(1)); write(uint16_t(2));
            if (!landscape) { write(uint16_t(14)); write(uint16_t(15)); }
            write(uint16_t(16));
        }
        write(uint16_t(landscape ? (vertex ? 64 : 32) : (vertex ? 256*64 + 16 : 16)));
        return bgfx::createShader(bgfx::copy(data.data(), uint32_t(data.size())));
    }

    bool prepare(std::string& error) {
        if (bgfx::isValid(program)) return true;
        transform = bgfx::createUniform("previewVP", bgfx::UniformType::Mat4);
        bones = bgfx::createUniform("previewBones", bgfx::UniformType::Mat4, 255);
        settings = bgfx::createUniform("previewSettings", bgfx::UniformType::Vec4);
        albedo = bgfx::createUniform("s_previewBase", bgfx::UniformType::Sampler);
        normal = bgfx::createUniform("s_previewNormal", bgfx::UniformType::Sampler);
        auto vs = compile(true, error), fs = compile(false, error);
        if (bgfx::isValid(vs) && bgfx::isValid(fs))
            program = bgfx::createProgram(vs, fs);
        if (bgfx::isValid(vs)) bgfx::destroy(vs);
        if (bgfx::isValid(fs)) bgfx::destroy(fs);
        if (bgfx::isValid(program)) return true;
        release();
        return false;
    }

    void release() {
        if (bgfx::isValid(program)) bgfx::destroy(program);
        for (auto handle : {transform, bones, settings, albedo, normal})
            if (bgfx::isValid(handle)) bgfx::destroy(handle);
        *this = {};
    }
};

} // namespace castlemist::gw2bgfxview::detail

#pragma once

namespace castlemist::render::shaders {

// Surface reconstruction from AMAT 184988 / 908243, PS81. The tangent
// frame, UV scale and lighting are preview approximations.
inline constexpr char kTerrain[] = R"(
cbuffer TerrainCB : register(b0) {
    row_major float4x4 vp;
    float2 origin, spacing;
    int2 last; float waterZ; uint textured;
    float3 sunDir; float exposure;
    float3 sunColor; float fogStart;
    float3 skyColor; float fogEnd;
    float3 eye; float padding;
};
Texture2D<float> heights : register(t2);
Texture2DArray details : register(t0);
Texture2DArray pages : register(t1);
SamplerState repeatUV : register(s0);
SamplerState clampUV : register(s1);

struct Chunk {
    uint4 tile : TEXCOORD0; // first x/y, float repetition bits, flags
    uint4 colors : TEXCOORD1;
    uint4 normals : TEXCOORD2;
    uint2 controls : TEXCOORD3;
    float4 blendRect : TEXCOORD4;
    float4 modxRect : TEXCOORD5;
};
struct Surface {
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 uv : TEXCOORD2;
    float4 pageUV : TEXCOORD3;
    nointerpolation uint4 colors : TEXCOORD4;
    nointerpolation uint4 normals : TEXCOORD5;
    nointerpolation uint3 pagesFlags : TEXCOORD6;
};
float height(int2 p) { return heights.Load(int3(clamp(p, int2(0,0), last),0)); }

Surface VSMain(Chunk c, uint id : SV_VertexID) {
    Surface o;
    uint2 local = uint2(id%33, id/33);
    int2 p = min(int2(c.tile.xy + local), last);
    float z = (c.tile.w & 2) ? waterZ : height(p);
    float hx = height(p+int2(1,0)) - height(p-int2(1,0));
    float hy = height(p+int2(0,1)) - height(p-int2(0,1));
    o.normal = normalize(float3(float2(hx,hy)/(2*spacing), -1));
    o.world = float3(origin + p*spacing, z);
    o.pos = mul(float4(o.world,1),vp);
    float2 unit = float2(local)/32;
    // Top projection uses the chunk's tiling. The z coordinate lets steep
    // faces use the same physical texture scale along their vertical axis.
    // Global tile coordinates keep the phase continuous when a native block
    // with an odd repeat count is subdivided into two GPU patches per axis.
    o.uv = float3(float2(p)/32,z/(32*spacing.x))*asfloat(c.tile.z);
    o.pageUV = float4(c.blendRect.xy+unit*c.blendRect.zw, c.modxRect.xy+unit*c.modxRect.zw);
    o.colors = c.colors;
    o.normals = c.normals;
    o.pagesFlags = uint3(c.controls,c.tile.w);
    return o;
}

float4 detailAt(float2 uv, uint slice) {
    return details.Sample(repeatUV,float3(uv,slice));
}
float4 sideDetail(float2 uv, uint slice, float2 dx, float2 dy) {
    return details.SampleGrad(repeatUV,float3(uv,slice),dx,dy);
}
float4 PSMain(Surface i) : SV_Target {
    float3 n = normalize(i.normal);
    float3 albedo = float3(0.33,0.33,0.33);
    float reflection = 0;
    bool water = (i.pagesFlags.z & 2) != 0;
    if (textured && !water) {
        float4 b = pages.Sample(clampUV,float3(i.pageUV.xy,i.pagesFlags.x));
        float3 m = pages.Sample(clampUV,float3(i.pageUV.zw,i.pagesFlags.y)).rgb;
        float4 A = detailAt(i.uv.xy,i.colors.x), B = detailAt(i.uv.xy,i.colors.y);
        float4 C = detailAt(i.uv.xy,i.colors.z), D = detailAt(i.uv.xy,i.colors.w);
        // Project the same detail layers down cliff walls. Keep the control
        // maps on the authored grid. Explicit gradients avoid mip spikes
        // where adjacent pixels choose different axes.
        float3 dx = ddx(i.uv), dy = ddy(i.uv);
        float cliff = 1-smoothstep(0.25,0.65,abs(n.z));
        [branch] if (cliff > 0) {
            bool alongX = abs(n.y)>abs(n.x);
            float2 side = alongX ? i.uv.xz : i.uv.yz;
            float2 sx = alongX ? dx.xz : dx.yz;
            float2 sy = alongX ? dy.xz : dy.yz;
            A = lerp(A,sideDetail(side,i.colors.x,sx,sy),cliff);
            B = lerp(B,sideDetail(side,i.colors.y,sx,sy),cliff);
            C = lerp(C,sideDetail(side,i.colors.z,sx,sy),cliff);
            D = lerp(D,sideDetail(side,i.colors.w,sx,sy),cliff);
        }
        // The four PIMG channels are data. In particular alpha selects A.
        if (dot(b,b)==0) b = float4(0,0,0,1.0/255);
        float4 w = b*(float4(D.a,C.a,B.a,A.a)+0.01);
        w /= max(dot(w,float4(1,1,1,1)),1e-37);
        float4 mixed = D*w.r+C*w.g+B*w.b+A*w.a;
        float4 nm = detailAt(i.uv.xy,i.normals.w)*w.r + detailAt(i.uv.xy,i.normals.z)*w.g
                  + detailAt(i.uv.xy,i.normals.y)*w.b + detailAt(i.uv.xy,i.normals.x)*w.a;
        float3 t = normalize(float3(-n.z,0,n.x));
        float3 bitangent = cross(t,n);
        float3 tangentNormal = lerp(nm.xyz*2-1,float3(0,0,1),cliff);
        n = normalize(t*tangentNormal.x + bitangent*tangentNormal.y + n*tangentNormal.z);
        albedo = mixed.rgb;
        if (i.pagesFlags.z & 1) {
            // Do not punch holes in the surface while modx is still loading.
            if (i.pagesFlags.y > 1) clip(saturate(mixed.a + 2*m.b-1)-0.5);
        } else {
            float gray = dot(albedo,float3(0.30,0.59,0.11));
            albedo = gray + (albedo-gray)*(2*m.b);
        }
        albedo *= 2*m.r;
        reflection = saturate(2*m.g-1);
    }
    float3 view = eye-i.world;
    float3 sky = lerp(float3(.10,.09,.08),skyColor,saturate(.5-.5*n.z));
    float3 color = albedo*(sky + sunColor*saturate(dot(n,sunDir)));
    float fresnel = pow(1-saturate(dot(n,normalize(view))),4);
    color = lerp(color,skyColor,reflection*fresnel);
    if (water) color = float3(.04,.21,.35)+float3(.05,.10,.14)*fresnel;
    float fog = saturate((length(view)-fogStart)/max(1,fogEnd-fogStart));
    color = lerp(color*exposure,float3(.10,.11,.13),fog);
    return float4(pow(saturate(color),1.0/2.2), water ? .78 : 1);
}
)";
} // namespace castlemist::render::shaders

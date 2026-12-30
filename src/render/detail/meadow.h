#pragma once

#include "character_motion.h"
#include "character_preview.h"

namespace castlemist::gw2bgfxview::detail {

// Sky, trees and water. Include the procedural ground only when the
// archive's terrain material or one of its inputs is unavailable.
struct MeadowScene {
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle details = BGFX_INVALID_HANDLE;
    bgfx::VertexBufferHandle vb = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle ib = BGFX_INVALID_HANDLE;
    bgfx::VertexLayout layout;
    struct Vertex { float p[3], n[3], kind[2]; };
    uint32_t landCount = 0;
    static constexpr int controlSize = 512;
    static constexpr uint32_t neutral = 0xff800098; // modx RGBA, no reflection
    int shadowX = -1, shadowZ = -1;

    // Only repaint the small part of the brightness map near the player.
    // This keeps both contact shadows in the archive terrain pass.
    void shadows(bgfx::TextureHandle modx, const CharacterMotion& p, bool mini) {
        constexpr int side = 80;
        constexpr float step = 2*Meadow::edge/controlSize;
        std::array<uint32_t,side*side> pixels;
        pixels.fill(neutral);
        auto upload = [&] {
            bgfx::updateTexture2D(modx,0,0,uint16_t(shadowX),uint16_t(shadowZ),side,side,
                                  bgfx::copy(pixels.data(),sizeof(pixels)));
        };
        auto origin = [&](float x) {
            return std::clamp(int((x+Meadow::edge)/step)-side/2,0,controlSize-side);
        };
        const int x = origin(p.x), z = origin(p.z);
        if (shadowX>=0 && (x!=shadowX || z!=shadowZ)) upload();
        shadowX = x;
        shadowZ = z;
        auto shade = [&](float cx, float cz, float rx, float rz) {
            for (int j=0; j<side; ++j) {
                const float dz = ((z+j+.5f)*step-Meadow::edge-cz)/rz;
                if (std::abs(dz)>2.5f) continue;
                for (int i=0; i<side; ++i) {
                    const float dx = ((x+i+.5f)*step-Meadow::edge-cx)/rx;
                    pixels[j*side+i] -= uint32_t(71*std::exp(-dx*dx-dz*dz));
                }
            }
        };
        if (!p.swimming) shade(p.x,p.z,p.mounted ? 46.f : 21.f,p.mounted ? 34.f : 13.f);
        if (mini) shade(p.miniX,p.miniZ,10,8);
        upload();
    }

    ~MeadowScene() {
        if (bgfx::isValid(program)) bgfx::destroy(program);
        if (bgfx::isValid(details)) bgfx::destroy(details);
        if (bgfx::isValid(vb)) bgfx::destroy(vb);
        if (bgfx::isValid(ib)) bgfx::destroy(ib);
    }

    static constexpr char shader[] = R"(
struct Surface {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 kind : TEXCOORD2;
};
#ifdef VERTEX
cbuffer Scene : register(b0) {
    row_major float4x4 previewVP;
};
Surface main(float3 p : POSITION, float3 n : NORMAL, float2 uv : TEXCOORD0) {
    Surface o;
    o.position = uv.x < 0 ? float4(p,1) : mul(previewVP, float4(p,1));
    o.world = p;
    if (uv.x < 0) {
        float3 right = previewVP[0].xyz, up = previewVP[1].xyz;
        o.world = previewVP[3].xyz + right*p.x/dot(right,right) + up*p.y/dot(up,up);
    }
    o.normal = n;
    o.kind = uv;
    return o;
}
#else
cbuffer Scene : register(b0) { float4 previewSettings; float4 meadowDetails; };
float grain(float2 p) {
    float3 a = frac(float3(p.xyx)*float3(.1031,.1030,.0973));
    a += dot(a,a.yzx+33.33);
    return frac((a.x+a.y)*a.z);
}
float noise(float2 p) {
    float2 a=floor(p), b=smoothstep(0,1,frac(p));
    return lerp(lerp(grain(a),grain(a+float2(1,0)),b.x),
                lerp(grain(a+float2(0,1)),grain(a+1),b.x),b.y);
}
float4 main(Surface i) : SV_Target {
    float underwater = smoothstep(0,24,-meadowDetails.z);
    float3 haze = lerp(float3(.80,.86,.82),float3(.06,.36,.44),underwater);
    float2 p = i.world.xz;
    float dist = length(p-previewSettings.xy);
    float t = previewSettings.z;
    if (i.kind.x >= 3) {
        if (i.kind.x < 4) return float4(i.normal,1);
        float2 uv = float2(i.kind.x-4,i.kind.y);
        float panel = frac(uv.x*10);
        float rib = min(panel,1-panel);
        float seam = 1-smoothstep(.016,.05,rib);
        float hem = 1-smoothstep(.035,.06,min(uv.y,1-uv.y));
        float stripe = 1-smoothstep(.012,.025,abs(uv.y-.8+.09*sin(uv.x*15.7)));
        float weave = grain(floor(uv*float2(340,160)));
        float3 cloth = i.normal*(.66+.33*sin(panel*3.14159)+.12*weave);
        float3 trim = lerp(float3(.54,.25,.07),float3(1,.84,.48),uv.y);
        return float4(lerp(cloth,trim,max(hem,max(.7*seam,stripe))),1);
    }
    if (i.kind.x < 0) {
        float3 ray = normalize(i.world);
        float sun = length(ray-normalize(float3(-.36,.17,1)));
        float3 sky = lerp(haze,float3(.29,.59,.76),smoothstep(-.05,.28,ray.y));
        float3 deep = haze*(.68+.6*saturate(ray.y+.4));
        return float4(lerp(sky+float3(.72,.53,.26)*exp(-sun*10),deep,underwater),1);
    }
    if (previewSettings.w > 0) {
        float swell = noise(float2(p.x*.018,p.y*.064)+float2(.38*t,-.27*t));
        float ripple = sin(.34*dist-4*t)*exp(-dist*.021);
        float shine = smoothstep(.69,.83,swell+.34*ripple);
        float3 c = lerp(float3(.025,.39,.49),float3(.36,.78,.79),swell);
        float fog = lerp(smoothstep(410,2650,dist),smoothstep(45,540,dist),underwater);
        return float4(lerp(c + .32*shine,haze,fog),lerp(.56+.24*shine+.12*underwater,1,fog));
    }
    float3 n = normalize(i.normal);
    float sun = saturate(dot(n,normalize(float3(-.48,.77,.33))));
    float3 c;
    if (i.kind.x < .5) {
        float patch = noise(p*.011)+.36*noise(p*.048);
        float trail = abs(p.x-48*sin(p.y*.008)) - 29*patch;
        float sand = max(1-smoothstep(2,48,i.world.y+patch*16),1-smoothstep(18,58,trail));
        c = lerp(float3(.20,.40,.30),float3(.67,.73,.38),patch*.76);
        c = lerp(c,float3(.83,.73,.53),sand);
        c = lerp(c,float3(.44,.48,.44),smoothstep(.1,.46,1-n.y));
        c *= .90+.16*noise(p*.29)+.05*grain(floor(p*1.7));
        if (i.world.y < 0) {
            float caustic = abs(noise(p*.037+t*.22)-noise(p*.029-t*.15));
            float light = 1-smoothstep(.02,.095,caustic);
            float3 bed = float3(.12,.46,.48)*(.36+.48*patch+.26*light);
            c = lerp(c,bed,saturate(-i.world.y*.012));
        }
        float2 d = (p-previewSettings.xy)/(float2(21,13)*meadowDetails.w);
        c *= 1-.48*exp(-dot(d,d));
        float2 mini = (p-meadowDetails.xy)/float2(10,8);
        c *= 1-.43*exp(-dot(mini,mini));
    } else {
        c = i.kind.x < 1.5 ? float3(.31,.24,.17) : float3(.10,.35,.26)*i.kind.y;
    }
    c *= .64+.48*sun;
    float fog = lerp(smoothstep(410,2650,dist),smoothstep(45,540,dist),underwater);
    return float4(lerp(c,haze,fog),1);
}
#endif
)";

    bool build(CharacterPreview& preview, bool fallbackGround, std::string& error) {
        if (!preview.prepare(error)) return false;
        auto vs = CharacterPreview::compile(true,error,shader);
        auto ps = CharacterPreview::compile(false,error,shader);
        if (bgfx::isValid(vs) && bgfx::isValid(ps)) program = bgfx::createProgram(vs,ps);
        if (bgfx::isValid(vs)) bgfx::destroy(vs);
        if (bgfx::isValid(ps)) bgfx::destroy(ps);
        if (!bgfx::isValid(program)) return false;
        details = bgfx::createUniform("meadowDetails",bgfx::UniformType::Vec4);
        if (!bgfx::isValid(details)) return false;

        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        auto plane = [&](bool sky) {
            uint32_t a = uint32_t(vertices.size());
            for (float z : {-1.f,1.f}) for (float x : {-1.f,1.f}) {
                if (sky) vertices.push_back({{x,z,1},{0,1,0},{-1,0}});
                else vertices.push_back({{x*Meadow::edge,0,z*Meadow::edge},{0,1,0},{0,0}});
            }
            indices.insert(indices.end(), {a,a+2,a+1, a+1,a+2,a+3});
        };
        plane(true);
        constexpr float step = Meadow::step;
        constexpr uint32_t cells = Meadow::cells;
        if (fallbackGround) for (uint32_t j=0; j<=cells; ++j) for (uint32_t i=0; i<=cells; ++i) {
            float x = i*step-Meadow::edge, z = j*step-Meadow::edge;
            uint32_t a = uint32_t(vertices.size()), b = a+cells+1;
            vertices.push_back({{x,Meadow::vertex(x,z),z},
                {Meadow::vertex(x-step,z)-Meadow::vertex(x+step,z),2*step,
                 Meadow::vertex(x,z-step)-Meadow::vertex(x,z+step)},{0,0}});
            if (i<cells && j<cells) indices.insert(indices.end(),{a,b,a+1,a+1,b,b+1});
        }
        // Keep the tree line outside the traversable area.
        for (int i=0; i<380; ++i) {
            float x = Meadow::edge-63 + 40*std::sin(3.1f*i);
            float z = (i%95-47)*40.f;
            if (i%2) std::swap(x,z);
            if (i%4 >= 2) { x=-x; z=-z; }
            float y = Meadow::height(x,z);
            if (y<4) continue;
            float h = 165 + 62*std::sin(i*2.17f) + 45*std::cos(i*.34f);
            for (int k=0; k<4; ++k) {
                float r = h*(k ? .33f-.05f*k : .045f);
                float base = k ? y+h*(.2f*k) : y-22;
                float tip = y+h*(k ? .4f+.2f*k : .8f);
                uint32_t a = uint32_t(vertices.size());
                for (int j=0; j<7; ++j) {
                    float angle = j*2*CharacterMotion::pi/7;
                    float nx=std::cos(angle), nz=std::sin(angle);
                    vertices.push_back({{x+r*nx,base,z+r*nz},{nx,.4f,nz},{k?2.f:1.f,.67f+.1f*k}});
                    indices.insert(indices.end(),{a+j,a+(j+1)%7,a+7});
                }
                vertices.push_back({{x,tip,z},{0,1,0},{k?2.f:1.f,1.2f}});
            }
        }
        landCount = uint32_t(indices.size());
        plane(false);
        layout.begin().add(bgfx::Attrib::Position,3,bgfx::AttribType::Float)
            .add(bgfx::Attrib::Normal,3,bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord0,2,bgfx::AttribType::Float).end();
        vb = bgfx::createVertexBuffer(bgfx::copy(vertices.data(),uint32_t(vertices.size()*sizeof(Vertex))),layout);
        ib = bgfx::createIndexBuffer(bgfx::copy(indices.data(),uint32_t(indices.size()*4)),BGFX_BUFFER_INDEX32);
        return bgfx::isValid(vb) && bgfx::isValid(ib);
    }

    // A small procedural sail follows the animated back socket. Alternate
    // panels, a bowed leading edge and thin spars keep the span legible
    // when looking down on the character or banking across the shoreline.
    void drawAction(bgfx::ViewId view, const CharacterPreview& preview, const float* vp,
                    const CharacterMotion& p, bx::Vec3 anchor, float time) const {
        if (!p.gliding && !p.skill) return;
        const bool shot = p.mounted && p.skill > 1 &&
            (p.mount==MountKind::Turtle || p.mount==MountKind::Skyscale ||
             (p.mount==MountKind::Skimmer && p.skill==2));
        if (p.mounted && p.skill > 1 && !shot) return;
        constexpr uint32_t maxVertices = 2*10*4*6;
        if (bgfx::getAvailTransientVertexBuffer(maxVertices,layout) < maxVertices) return;
        bgfx::TransientVertexBuffer buffer;
        bgfx::allocTransientVertexBuffer(&buffer,maxVertices,layout);
        auto* dst = reinterpret_cast<Vertex*>(buffer.data);
        uint32_t count = 0;
        const float c = std::cos(p.facing), s = std::sin(p.facing);
        auto vertex = [&](float x,float y,float z, bx::Vec3 color) {
            return Vertex{{anchor.x+c*x+s*z,anchor.y+y,anchor.z+c*z-s*x},
                          {color.x,color.y,color.z},{3,0}};
        };
        auto quad = [&](Vertex a,Vertex b,Vertex d,Vertex e) {
            for (auto v : {a,b,d,d,b,e}) dst[count++] = v;
        };
        if (p.gliding) {
            const float scale = p.height/76.f;
            for (int sign : {-1,1}) for (int i=0; i<10; ++i) {
                const float a = i/10.f, b = (i+1)/10.f;
                auto panel = [&](float u, float v) {
                    const float x = sign*100*u;
                    const float arch = std::sin(3.14159f*u);
                    const float y = 4 + 19*arch + u*(8+2*std::sin(time*3)) - v*8
                                  + 4*std::sin(v*3.14159f)*arch - p.strafe*x*.14f;
                    const float z = 8 - 46*u*u - v*(40+18*arch-38*u);
                    auto out = vertex(x*scale,y*scale,z*scale,bx::Vec3(.065f,.48f,.54f));
                    out.kind[0] = 4+u;
                    out.kind[1] = v;
                    return out;
                };
                for (int j=0; j<4; ++j) {
                    float v = j*.25f;
                    quad(panel(a,v),panel(b,v),panel(a,v+.25f),panel(b,v+.25f));
                }
            }
        } else {
            const float phase = 1-p.skillLeft/p.skillDuration;
            anchor = bx::Vec3(p.x,p.y,p.z);
            const float radius = shot ? 10.f : p.mounted ? 45+phase*155 : p.height*.76f;
            const float sweep = shot || p.mounted || p.skill==2 ? 2*p.pi : 1.8f;
            const float start = shot || p.mounted ? 0 : (phase-.5f)*4 - sweep/2;
            auto edge = [&](float u,float width) {
                const float a = start + sweep*u;
                const float r = radius - width*std::sin(phase*p.pi)*(shot ? 10 : 5);
                const float x = std::sin(a)*r;
                const float y = shot ? (p.mount==MountKind::Turtle ? 135.f : 82.f)+std::cos(a)*r :
                    p.mounted ? 8.f : p.height*(p.skill==3 ? .24f : .5f)+9*std::sin(a);
                const float z = shot ? 95+520*phase : std::cos(a)*r;
                const auto color = width ? bx::Vec3(1,.95f,.67f) : bx::Vec3(1,.42f,.08f);
                return vertex(x,y,z,color);
            };
            for (int i=0; i<32; ++i)
                quad(edge(i/32.f,0),edge((i+1)/32.f,0),edge(i/32.f,1),edge((i+1)/32.f,1));
        }
        const float scene[] = {p.x,p.z,time,0};
        bgfx::setUniform(preview.transform,vp);
        bgfx::setUniform(preview.settings,scene);
        bgfx::setUniform(details,scene);
        bgfx::setVertexBuffer(0,&buffer,0,count);
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL |
                       (p.gliding ? BGFX_STATE_WRITE_Z : BGFX_STATE_BLEND_ADD));
        bgfx::submit(view,program);
    }

    void draw(bgfx::ViewId view, const CharacterPreview& preview, const float* vp,
              const CharacterMotion& player, float time, float eyeY, bool mini, bool water) const {
        const float scene[] = {player.x,player.z,time,float(water)};
        const float props[] = {mini ? player.miniX : 10000.f,player.miniZ,eyeY,player.mounted ? 2.3f : 1.f};
        bgfx::setUniform(preview.transform,vp);
        bgfx::setUniform(preview.settings,scene);
        bgfx::setUniform(details,props);
        bgfx::setVertexBuffer(0,vb);
        bgfx::setIndexBuffer(ib,water ? landCount : 0,water ? 6 : landCount);
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL |
                       (water ? BGFX_STATE_BLEND_ALPHA : BGFX_STATE_WRITE_Z));
        bgfx::submit(view,program);
    }
};

} // namespace castlemist::gw2bgfxview::detail

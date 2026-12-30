#pragma once

#include "detail/math.h"
#include "castlemist/extract/model_types.h"
#include "castlemist/native/granny_pose.hpp"

#include <algorithm>
#include <cstdint>
#include <span>

namespace castlemist::render {

struct FxParticle {
    Vec3 pos, vel, acc;
    float age = 0, life = 1;
    float sx = 1, sy = 1;         // half-size per axis (model units)
    float dx = 0, dy = 0;         // half-size change per second
    float rot = 0, rotVel = 0;    // in-plane billboard rotation
    float c0[4] = {1,1,1,1}, c1[4] = {1,1,1,1}; // begin/end rgba
    int   emitter = 0;            // index into emitters
    int   material = -1;          // cloud material index (-1 = procedural glow)
};
// A triangle of the source mesh (model space), for surface-emission spawn shapes.
struct FxTri { Vec3 a, b, c; float cumArea; };

struct Sprite {
    Vec3 center;
    float sx, sy, rotation, u0, v0, u1, v1;
    float nextU, nextV, blend;
    float rgba[4];
    int material;
};

// A preview and each attached model have their own local emitter space,
// clock and random sequence. Only the user effect settings are shared.
struct ParticleSystem {
    model::MaterialFrame frame;
    bool gameShaders = false;
    std::vector<ParticleCloudCPU> clouds;
    std::vector<ParticleEmitterCPU> emitters;
    std::vector<int> emitterCloud;
    std::vector<granny::PoseXform> attachments;
    std::vector<FxTri> triangles;
    float area = 0;
    std::vector<float> accum;
    std::vector<FxParticle> particles;
    float time = 0;
    uint32_t rng = 0x1234567u;

    void init(const ModelPreview& model);
    void setPose(std::span<const granny::PoseXform> pose);
    void restart();
    void advance(float dt, float radius, const model::Visibility& visibility, float clipTime, bool idle = false);
    Sprite sprite(const FxParticle& p, float defaultIntensity = 1.0f) const;

    template<class Mesh>
    void addSurface(const std::vector<Mesh>& meshes) {
        if (std::none_of(emitters.begin(), emitters.end(), usesSurface)) return;
        for (const auto& m : meshes) {
            if constexpr (requires { m.lodProxy; }) {
                if (m.lodProxy) continue;
            }
            for (size_t i = 0; i + 2 < m.indices.size() && triangles.size() < 40000; i += 3) {
                if (std::max({m.indices[i], m.indices[i+1], m.indices[i+2]}) >= m.vertices.size()) continue;
                auto point = [&](size_t j) {
                    const auto& v = m.vertices[m.indices[j]];
                    return Vec3{v.px, v.py, v.pz};
                };
                auto a = point(i), b = point(i+1), c = point(i+2);
                auto n = cross(sub(b, a), sub(c, a));
                area += 0.5f * std::sqrt(dot(n,n));
                triangles.push_back({a, b, c, area});
            }
        }
    }

private:
    // Shape 4/5 normally samples the mesh. The aquarium's joint-local
    // emitters have bit 0x100 set and a scaled spawn radius instead.
    static bool localVolume(const ParticleEmitterCPU& e) {
        return (e.spawnShape == 4 || e.spawnShape == 5) && e.boneJoint >= 0 && (e.emitterFlags & 0x100);
    }
    static bool usesSurface(const ParticleEmitterCPU& e) {
        return (e.spawnShape == 4 || e.spawnShape == 5) && !localVolume(e);
    }
    void update(float dt, float radius, const model::Visibility& visibility, float clipTime);
    void spawn(int emitter, float radius);
    Vec3 surfacePoint();
    float fxRand01() { // xorshift, deterministic
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (rng & 0xFFFFFF) / float(0x1000000);
    }
    float fxRandSym() { return fxRand01() * 2.0f - 1.0f; }
    float fxSample(const float r[2]) { return r[0] + fxRand01() * r[1]; }  // {base,span}
};

struct ParticleSpan {
    uint32_t material, start, count;
};

const ParticleSystem& preview_particles();
void restart_particles();
std::vector<ParticleSpan> upload_game_particles(const ParticleSystem& fx, const Mat4& model);

} // namespace castlemist::render

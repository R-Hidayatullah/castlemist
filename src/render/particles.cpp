/// @file
/// @brief The baked particle/effect system: capture, simulation and billboard rendering.

#include "detail/state.h"
#include "detail/particles.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace castlemist::render {

static ParticleSystem simulation;
const ParticleSystem& preview_particles() { return simulation; }
static std::vector<EffectLightCPU> lights;
static float playbackSpeed = 1;

void set_animation_speed(float multiplier) {
    if (multiplier == 0) { playbackSpeed = 0; return; }
    playbackSpeed = std::isfinite(multiplier) ? std::clamp(multiplier, 0.1f, 4.0f) : 1.0f;
}
float animation_speed() { return playbackSpeed; }

void set_show_effects(bool on) { g_show_effects = on; if (!on) simulation.particles.clear(); }
bool show_effects() { return g_show_effects; }
bool has_effects() {
    return (g_show_effects && effects_present()) || (g_mode == RenderMode::GameShader && !scene_shown() &&
        std::any_of(g_game_mats.begin(), g_game_mats.end(), [](const auto& mat) {
            return mat.ok && !mat.target.scrolls.empty();
        }));
}
void effect_stats(int& cloudCount, int& emitterCount, int& lightCount, int& live) {
    cloudCount = int(simulation.clouds.size());
    emitterCount = int(simulation.emitters.size());
    lightCount = int(lights.size());
    live = int(simulation.particles.size());
}
void set_show_skeleton(bool show) { g_show_skeleton = show; }
bool has_skeleton() { return g_has_skeleton; }

void clear_effects() {
    simulation = {};
    lights.clear();
    g_fx_qpc_init = false;
}

void capture_effects(const ModelPreview& model) {
    clear_effects();
    if (!model.hasEffects()) return;
    lights = model.effectLights;
    simulation.init(model);
    simulation.addSurface(model.meshes);
}

void restart_particles() { simulation.restart(); }

void update_particles(float dt) {
    simulation.gameShaders = g_mode == RenderMode::GameShader;
    simulation.frame.update(g_clip_index >= 0 && size_t(g_clip_index) < g_clips.size()
                                ? &g_clips[g_clip_index] : nullptr, g_anim_time);
    if ((!simulation.emitters.empty() || !lights.empty()) && g_show_effects && !g_joints.empty()) {
        std::vector<granny::PoseXform> pose;
        compute_world(pose);
        simulation.setPose(pose);
        for (auto& light : lights)
            if (light.boneJoint >= 0 && size_t(light.boneJoint) < pose.size())
                std::copy_n(pose[light.boneJoint].pos, 3, light.pos);
    }
    simulation.advance(dt, g_radius, g_visibility.select(g_clip_index), visibility_time(), g_clip_index < 0);
}
bool effects_present() { return !simulation.clouds.empty() || !lights.empty(); }

void ParticleSystem::init(const ModelPreview& model) {
    *this = {};
    clouds = model.clouds;
    emitters = model.emitters;
    emitterCloud.assign(emitters.size(), -1);
    attachments.resize(emitters.size());
    for (size_t ci = 0; ci < clouds.size(); ++ci) {
        const auto& c = clouds[ci];
        for (auto ei : c.emitterIndices) {
            if (ei >= emitters.size()) continue;
            emitterCloud[ei] = int(ci);
            int& joint = emitters[ei].boneJoint;
            if (joint < 0) joint = c.boneJoint;
            if (joint >= 0 && joint < int(model.joints.size()))
                std::copy_n(model.joints[joint].pos, 3, attachments[ei].pos);
        }
    }
    accum.assign(emitters.size(), 0.0f);
}

void ParticleSystem::setPose(std::span<const granny::PoseXform> pose) {
    for (size_t i = 0; i < emitters.size(); ++i) {
        const int joint = emitters[i].boneJoint;
        if (joint >= 0 && size_t(joint) < pose.size()) attachments[i] = pose[joint];
    }
}

// GW2 refraction/heat-haze emitters store a flat surface normal (~0,0,1) as their
// "color" and perturb the framebuffer instead of adding light -- invisible in-game.
// Our additive pass would draw them as huge blue/purple streaks, so skip them.
bool fxIsDistortion(const ParticleEmitterCPU& e) {
    float r = e.colorBegin[0][0], g = e.colorBegin[0][1], b = e.colorBegin[0][2];
    float er = e.colorEnd[0][0], eg = e.colorEnd[0][1];
    bool beginNormal = (b > 0.8f && r < 0.2f && g < 0.2f);       // flat normal (0,0,1)
    bool endNormal   = (er > 0.8f && eg < 0.2f);                 // -> tilted normal (1,0,*)
    return beginNormal && endNormal;
}

// Pick a uniform-random point on the model surface (for spawnShape 4/5).
Vec3 ParticleSystem::surfacePoint() {
    if (triangles.empty() || area <= 0) return {0, 0, 0};
    float t = fxRand01() * area;
    // binary search the cumulative-area table
    int lo = 0, hi = (int)triangles.size() - 1;
    while (lo < hi) { int mid = (lo + hi) / 2; if (triangles[mid].cumArea < t) lo = mid + 1; else hi = mid; }
    const FxTri& tr = triangles[lo];
    float u = fxRand01(), v = fxRand01();
    if (u + v > 1) { u = 1 - u; v = 1 - v; }
    return { tr.a.x + u*(tr.b.x-tr.a.x) + v*(tr.c.x-tr.a.x),
             tr.a.y + u*(tr.b.y-tr.a.y) + v*(tr.c.y-tr.a.y),
             tr.a.z + u*(tr.b.z-tr.a.z) + v*(tr.c.z-tr.a.z) };
}

// ModelMatrix43 has three float4 rows. Granny stores the same linear
// transform without the translation column.
static Vec3 transformVector(const float* m, int stride, Vec3 v) {
    auto row = [&](int i) {
        const float* r = m + i * stride;
        return r[0]*v.x + r[1]*v.y + r[2]*v.z;
    };
    return {row(0), row(1), row(2)};
}

void ParticleSystem::spawn(int emIdx, float radius) {
    const ParticleEmitterCPU& e = emitters[emIdx];
    const auto& keys = frame.emitter(e.visBone);
    int cloud = emitterCloud[emIdx];
    FxParticle p;
    p.emitter = emIdx;
    p.material = (cloud >= 0) ? (int)clouds[cloud].materialIndex : -1;
    const auto& joint = attachments[emIdx];
    auto toModel = [&](Vec3 v) {
        if (e.hasTransform) v = transformVector(e.transform, 4, v);
        return transformVector(joint.lin, 3, v);
    };
    // The local cloud variant (e.g. aquarium bubbles) carries its drift and
    // spawn volume in the small emitter's axes, including their scale.
    const bool localCloud = localVolume(e);
    const bool surface = usesSurface(e) && !triangles.empty();

    // Position from spawnShape (mirrors sub_140ACA4B0). {base,span} radius pairs.
    Vec3 pos{0, 0, 0};
    const float rMin = keys.radiusMin.value_or(e.spawnRadius[0]);
    const float rMax = keys.radiusMax.value_or(e.spawnRadius[0] + e.spawnRadius[1]);
    float r = rMin + fxRand01() * (rMax - rMin);
    switch (e.spawnShape) {
        case 0: { float a = fxRand01()*6.2831853f; pos = {std::cos(a)*r, std::sin(a)*r, -fxRand01()*r}; } break; // cylinder
        case 1: { float a = fxRand01()*6.2831853f; pos = {std::cos(a)*r, std::sin(a)*r, 0}; } break;             // disc
        case 2: pos = {fxRandSym()*r, 0, 0}; break;                                                              // line
        case 3: pos = {fxRandSym()*r, fxRandSym()*r, fxRandSym()*r}; break;                                      // box
        case 4: case 5:
            if (surface) pos = surfacePoint();
            else if (localCloud) {
                const Vec3 dir = norm({fxRandSym(), fxRandSym(), fxRandSym()});
                pos = {dir.x*r, dir.y*r, dir.z*r};
            }
            break;
        default: pos = {0, 0, 0}; break;                                                                        // point
    }
    // Surface points are already in model coordinates. For a local spawn
    // the non-uniform joint scale defines the shape (e.g. a long blade).
    if (!surface) {
        pos = toModel(pos);
        Vec3 offset{};
        if (e.hasTransform)
            offset = transformVector(joint.lin, 3, {e.transform[3], e.transform[7], e.transform[11]});
        pos = {pos.x + offset.x + joint.pos[0], pos.y + offset.y + joint.pos[1], pos.z + offset.z + joint.pos[2]};
    }
    p.pos = pos;

    // Velocity dir (normalized) * speed, then rotate by the emitter transform.
    Vec3 dir = norm({fxSample(e.velocity[0]), fxSample(e.velocity[1]), fxSample(e.velocity[2])});
    float speed = fxSample(e.velocity[3]);
    dir = norm(toModel(dir));
    p.vel = {dir.x * speed, dir.y * speed, dir.z * speed};
    // Cloud-level constant drift (the sand's base movement) + an initial wind kick
    // along the environment wind direction (data-driven magnitude spawnWindSpeed).
    auto addCloud = [&](Vec3& value, const float* vector) {
        Vec3 v{vector[0], vector[1], vector[2]};
        if (localCloud) v = toModel(v);
        value.x += v.x; value.y += v.y; value.z += v.z;
    };
    if (cloud >= 0) addCloud(p.vel, clouds[cloud].velocity);
    if (e.windInfluence > 0 || e.spawnWindSpeed[0] != 0 || e.spawnWindSpeed[1] != 0) {
        float ws = std::clamp(fxSample(e.spawnWindSpeed), -radius, radius) * e.windInfluence / 255.0f;
        p.vel.x += g_fxWindDir.x * ws; p.vel.y += g_fxWindDir.y * ws; p.vel.z += g_fxWindDir.z * ws;
    }
    // Acceleration dir * magnitude + the cloud's constant accel (gravity).
    Vec3 adir = norm({fxSample(e.acceleration[0]), fxSample(e.acceleration[1]), fxSample(e.acceleration[2])});
    float amag = fxSample(e.acceleration[3]);
    adir = norm(toModel(adir));
    p.acc = {adir.x * amag, adir.y * amag, adir.z * amag};
    if (cloud >= 0) addCloud(p.acc, clouds[cloud].acceleration);

    p.life = fxSample(e.lifetime) * keys.lifetime;
    if (!(p.life > 0)) return;
    p.age = 0;
    for (int k = 0; k < 4; ++k) { p.c0[k] = e.colorBegin[0][k] + fxRand01()*e.colorBegin[1][k]; p.c1[k] = e.colorEnd[0][k] + fxRand01()*e.colorEnd[1][k]; }
    // A separate height rate denotes two animated extents. Treating the
    // height as an aspect there turned a 20 x 7 splash into a 20 x 140 strip.
    p.sx = 0.5f * std::max(0.0f, fxSample(e.scaleInitial[0]));
    const float height = fxSample(e.scaleInitial[1]);
    p.dx = 0.5f * fxSample(e.scaleChange[0]);
    if (e.scaleChange[1][0] || e.scaleChange[1][1]) {
        p.sy = 0.5f * height;
        p.dy = 0.5f * fxSample(e.scaleChange[1]);
    } else {
        const float aspect = height > 0 ? height : 1.0f;
        p.sy = p.sx * aspect;
        p.dy = p.dx * aspect;
    }
    // A uniformly scaled emitter defines both the spawn volume and the size
    // of its planes. The fountain uses 0.082 and 0.2 scale on its splash
    // joints. A stretched joint instead shapes the volume in local axes.
    if (!surface && !localCloud && e.boneJoint >= 0) {
        const auto x = toModel({1,0,0}), y = toModel({0,1,0}), z = toModel({0,0,1});
        const float xx = dot(x,x), yy = dot(y,y), zz = dot(z,z);
        if (std::isfinite(xx) && std::abs(xx-yy) <= xx * .001f && std::abs(xx-zz) <= xx * .001f) {
            const float scale = std::sqrt(xx);
            p.sx *= scale; p.sy *= scale;
            p.dx *= scale; p.dy *= scale;
        }
    }
    p.rot = fxSample(e.rotationInitial); p.rotVel = fxSample(e.rotationChange);
    particles.push_back(p);
}

void ParticleSystem::restart() {
    particles.clear();
    std::fill(accum.begin(), accum.end(), 0.f);
    time = 0;
    rng = 0x1234567u;
}

void ParticleSystem::advance(float dt, float radius, const model::Visibility& visibility, float clipTime, bool idle) {
    // Show a continuous idle effect at steady state on the first preview
    // frame. Never run ahead of an animation's visibility or emission keys.
    if (idle && time == 0 && g_show_effects) {
        float lifetime = 0;
        for (const auto& e : emitters)
            if ((!gameShaders || e.hasPlane) && visibility.shown(e.visBone, clipTime))
                lifetime = std::max(lifetime, e.lifetime[0] + e.lifetime[1]);
        // Bound preview startup work for long-lived environmental emitters.
        for (float s = std::min(lifetime, 2.f); s > 0; s -= 1.f / 30)
            update(std::min(s, 1.f / 30), radius, visibility, clipTime);
    }
    if (!visibility.tracks.empty())
        std::erase_if(particles, [&](const auto& p) { return !visibility.shown(emitters[p.emitter].visBone, clipTime); });
    // The speed multiplier can produce several integration steps per frame.
    // Keep the whole interval so high speeds work on slower machines too.
    for (dt = std::min(dt, 0.4f); dt > 0; dt -= 1.0f / 30)
        update(std::min(dt, 1.0f / 30), radius, visibility, clipTime);
}

void ParticleSystem::update(float dt, float radius, const model::Visibility& visibility, float clipTime) {
    if (!g_show_effects || dt <= 0 || clouds.empty()) { if (!particles.empty() && !g_show_effects) particles.clear(); return; }
    time += dt;
    const size_t kMaxParticles = 6000;
    // spawn per emitter that a cloud references
    for (int ei = 0; ei < (int)emitters.size(); ++ei) {
        if (emitterCloud[ei] < 0) continue;
        const ParticleEmitterCPU& e = emitters[ei];
        if (!visibility.shown(e.visBone, clipTime)) continue;
        if (gameShaders && !e.hasPlane) continue;
        if (!gameShaders && fxIsDistortion(e)) continue;
        // Store fractional emissions. A frequency key changes the rate from
        // this instant, without reinterpreting all previously elapsed time.
        const auto& keys = frame.emitter(e.visBone);
        const float rate = keys.frequency.value_or(e.spawnPeriod > 1e-5f ? 1 / e.spawnPeriod : 0);
        if (!(rate > 0)) continue;
        accum[ei] += dt * rate;
        const int groups = int(std::min(64.f, std::floor(accum[ei])));
        accum[ei] -= std::floor(accum[ei]);
        for (int group = 0; group < groups && particles.size() < kMaxParticles; ++group) {
            if (fxRand01() > e.spawnProbability) continue;
            int n = (int)std::lround(std::clamp(fxSample(e.spawnGroupSize), 0.f, float(kMaxParticles)));
            for (int k = 0; k < n && particles.size() < kMaxParticles; ++k) spawn(ei, radius);
        }
    }
    // integrate + age out
    for (size_t i = 0; i < particles.size();) {
        FxParticle& p = particles[i];
        p.age += dt;
        if (p.age >= p.life) { p = particles.back(); particles.pop_back(); continue; }
        const ParticleEmitterCPU& e = emitters[p.emitter];
        p.vel.x += p.acc.x * dt; p.vel.y += p.acc.y * dt; p.vel.z += p.acc.z * dt;
        // Gusting wind push (turbulent, per-particle phase) for wind-influenced
        // particles -> the "blown by the wind" sway of sand/dust.
        if (!gameShaders && e.windInfluence > 0) {
            float gust = g_fxWindGust * radius * (0.55f + 0.45f * std::sin(time * 1.9f + p.pos.x * 2.0f + p.pos.y));
            float infl = std::clamp(e.windInfluence / 255.0f, 0.15f, 1.0f);
            p.vel.x += g_fxWindDir.x * gust * infl * dt;
            p.vel.y += g_fxWindDir.y * gust * infl * dt;
            p.vel.z += g_fxWindDir.z * gust * infl * dt;
        }
        // Some versions store drag on the cloud, others on its emitter.
        const auto& cloud = clouds[emitterCloud[p.emitter]];
        float drag = std::clamp(1.0f - (e.drag + cloud.drag) * dt, 0.0f, 1.0f);
        p.vel.x *= drag; p.vel.y *= drag; p.vel.z *= drag;
        p.pos.x += p.vel.x * dt; p.pos.y += p.vel.y * dt; p.pos.z += p.vel.z * dt;
        p.rotVel *= std::clamp(1.0f - e.rotationDrag * dt, 0.0f, 1.0f);
        p.rot += p.rotVel * dt;
        ++i;
    }
}

// Evaluate a lifetime curve (keys (t,value)) at t.
float fxEvalCurve(const std::vector<std::pair<float,float>>& keys, float t, float dflt) {
    if (keys.empty()) return dflt;
    if (t <= keys.front().first) return keys.front().second;
    if (t >= keys.back().first) return keys.back().second;
    for (size_t i = 1; i < keys.size(); ++i)
        if (t <= keys[i].first) {
            float t0 = keys[i-1].first, t1 = keys[i].first;
            float f = (t1 > t0) ? (t - t0) / (t1 - t0) : 0;
            return keys[i-1].second + f * (keys[i].second - keys[i-1].second);
        }
    return keys.back().second;
}

Sprite ParticleSystem::sprite(const FxParticle& p, float defaultIntensity) const {
    const ParticleEmitterCPU& e = emitters[p.emitter];
    float t = p.age / p.life;
    const auto& keys = frame.emitter(e.visBone);
    float op = fxEvalCurve(e.opacityCurve, t, 1.0f);
    float sc = fxEvalCurve(e.scaleCurve, t, 1.0f) * keys.scale;
    // Some planes hold the hot start colour through much of their life.
    const float begin = e.colorFalloff[0], end = e.colorFalloff[1];
    const float fade = end > begin ? std::clamp((t - begin) / (end - begin), 0.0f, 1.0f) : t;
    float col[4];
    for (int k = 0; k < 4; ++k) col[k] = (p.c0[k] + (p.c1[k] - p.c0[k]) * fade) * keys.color[k];
    col[3] *= std::clamp(op, 0.0f, 1.0f) * (g_fxIntensity > 0 ? g_fxIntensity : defaultIntensity);
    // UV: start from the emitter's texCoordRect -- its assigned sub-rectangle of
    // the (usually shared, atlas) particle texture. Sampling the full [0,1] here
    // instead was THE bug that made effects look like fireworks: every billboard
    // showed the ENTIRE atlas (all the different flame/spark/glow sprites at once)
    // rather than the one sprite the emitter picks. Real data (Balthazar 556048)
    // has e.g. (0.5,0.5,1,1) or (0.45,0,0.5,0.25). Degenerate rects -> full.
    float ru0 = e.texCoordRect[0], rv0 = e.texCoordRect[1], ru1 = e.texCoordRect[2], rv1 = e.texCoordRect[3];
    if (ru1 <= ru0 || rv1 <= rv0) { ru0 = 0; rv0 = 0; ru1 = 1; rv1 = 1; }
    float u0 = ru0, v0 = rv0, u1 = ru1, v1 = rv1;
    float nextU = u0, nextV = v0, blend = 0;
    // Flipbook: subdivide the emitter's rect into columns x rows cells and step
    // the animation frame within THAT rect (not the whole texture).
    if (e.flipbook.present && e.flipbook.count > 0 && e.flipbook.columns > 0 && e.flipbook.rows > 0) {
        int total = e.flipbook.count;
        const float fps = keys.fps.value_or(e.flipbook.fps);
        const bool loop = fps > 0.01f;
        const float cursor = loop ? p.age * fps : t * total;
        const int index = int(cursor) % total;
        const int cells = e.flipbook.columns * e.flipbook.rows;
        const int frame = (e.flipbook.start + index) % cells;
        const int next = (e.flipbook.start + (loop ? (index+1)%total : std::min(index+1,total-1))) % cells;
        blend = cursor - std::floor(cursor);
        int col_ = frame % e.flipbook.columns, row_ = frame / e.flipbook.columns;
        float fw = (ru1 - ru0) / e.flipbook.columns, fh = (rv1 - rv0) / e.flipbook.rows;
        u0 = ru0 + col_ * fw; u1 = u0 + fw; v0 = rv0 + row_ * fh; v1 = v0 + fh;
        nextU = ru0 + (next % e.flipbook.columns) * fw;
        nextV = rv0 + (next / e.flipbook.columns) * fh;
    }
    return {p.pos, std::max(0.0f, p.sx + p.dx*p.age) * sc, std::max(0.0f, p.sy + p.dy*p.age) * sc,
            p.rot, u0, v0, u1, v1, nextU, nextV, blend,
            {col[0], col[1], col[2], col[3]}, p.material};
}

template<class Vertex>
static bool uploadVertices(const std::vector<Vertex>& vertices) {
    if (vertices.empty()) return false;
    const UINT bytes = UINT(vertices.size() * sizeof(Vertex));
    if (!g_partVb || g_partVbCap < bytes) {
        D3D11_BUFFER_DESC desc{};
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.ByteWidth = bytes + bytes / 2;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(g_dev->CreateBuffer(&desc, nullptr, g_partVb.ReleaseAndGetAddressOf()))) {
            g_partVbCap = 0;
            return false;
        }
        g_partVbCap = desc.ByteWidth;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(g_ctx->Map(g_partVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, vertices.data(), bytes);
    g_ctx->Unmap(g_partVb.Get(), 0);
    UINT stride = sizeof(Vertex), offset = 0;
    ID3D11Buffer* vb = g_partVb.Get();
    g_ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    return true;
}

// The game VS accepts the same unpacked input as the CPU-skinned meshes.
// Keep the coordinates in model space because its World matrix is still live.
std::vector<ParticleSpan> upload_game_particles(const ParticleSystem& fx, const Mat4& model) {
    std::vector<ParticleSpan> spans;
    std::vector<GVertex> vertices;
    const auto right = norm({model.m[0], model.m[4], model.m[8]});
    const auto up = norm({model.m[1], model.m[5], model.m[9]});
    const auto normal = cross(up, right);
    std::map<uint32_t, std::vector<const FxParticle*>> batches;
    for (const auto& p : fx.particles) {
        if (p.material < 0 || size_t(p.material) >= g_game_mats.size() ||
            !g_game_mats[p.material].ok || !fx.emitters[p.emitter].hasPlane) continue;
        batches[p.material].push_back(&p);
    }
    vertices.reserve(fx.particles.size() * 6);
    for (const auto& [material, batch] : batches) {
        spans.push_back({material, uint32_t(vertices.size()), uint32_t(6 * batch.size())});
        for (auto* particle : batch) {
            const auto q = fx.sprite(*particle);
            const float c = std::cos(q.rotation), s = std::sin(q.rotation);
            uint32_t color = 0;
            for (int i = 0; i < 4; ++i)
                color |= uint32_t(std::clamp(q.rgba[i], 0.f, 1.f) * 255.f + .5f) << (8 * i);
            auto vertex = [&](float x, float y, float u, float v) {
                GVertex a{};
                const float dx = c*x - s*y, dy = s*x + c*y;
                a.px = q.center.x + right.x*dx + up.x*dy;
                a.py = q.center.y + right.y*dx + up.y*dy;
                a.pz = q.center.z + right.z*dx + up.z*dy;
                a.nx = normal.x; a.ny = normal.y; a.nz = normal.z;
                a.rgba = color;
                a.u = u; a.v = v;
                a.uv1[0][0] = u + (q.nextU - q.u0);
                a.uv1[0][1] = v + (q.nextV - q.v0);
                a.uv1[1][0] = q.blend;
                return a;
            };
            const auto a = vertex(-q.sx, -q.sy, q.u0, q.v1), b = vertex(q.sx, -q.sy, q.u1, q.v1);
            const auto d = vertex(q.sx, q.sy, q.u1, q.v0), e = vertex(-q.sx, q.sy, q.u0, q.v0);
            vertices.insert(vertices.end(), {a,b,d,a,d,e});
        }
    }
    if (!uploadVertices(vertices)) return {};
    return spans;
}

void render_particles(const Mat4& mvp) {
    if (!g_show_effects || !g_partVs || !g_partIl) return;
    if (simulation.particles.empty() && lights.empty()) return;

    // Camera basis in model space (billboards face the camera): world right/up
    // are +X/+Y (fixed lookAt); the trackball model rotation g_rot maps model->
    // world for directions, so model-space basis = columns 0/1 of g_rot.
    Vec3 right{g_rot.m[0], g_rot.m[4], g_rot.m[8]};
    Vec3 up{g_rot.m[1], g_rot.m[5], g_rot.m[9]};

    std::vector<PartVtx> vtx;
    vtx.reserve((simulation.particles.size() + lights.size()) * 6);

    auto blendFor = [](int material) {
        if (material >= 0 && size_t(material) < g_mats.size() && g_mats[material].blend)
            return g_mats[material].blend.Get();
        return g_blendAdd.Get();
    };
    auto emitQuad = [&](Vec3 c, float sx, float sy, float rot, const float col[4], float u0, float v0,
                        float u1, float v1, float du, float dv, float blend, float straight) {
        float cs = std::cos(rot), sn = std::sin(rot);
        // rotated billboard axes
        Vec3 ax{ (right.x*cs + up.x*sn), (right.y*cs + up.y*sn), (right.z*cs + up.z*sn) };
        Vec3 ay{ (-right.x*sn + up.x*cs), (-right.y*sn + up.y*cs), (-right.z*sn + up.z*cs) };
        auto corner = [&](float dx, float dy, float u, float v) -> PartVtx {
            return { c.x + ax.x*dx*sx + ay.x*dy*sy, c.y + ax.y*dx*sx + ay.y*dy*sy, c.z + ax.z*dx*sx + ay.z*dy*sy,
                     u, v, dx, dy, col[0], col[1], col[2], col[3], du, dv, blend, straight };
        };
        PartVtx a = corner(-1,-1,u0,v1), b = corner(1,-1,u1,v1), d = corner(1,1,u1,v0), e = corner(-1,1,u0,v0);
        vtx.push_back(a); vtx.push_back(b); vtx.push_back(d);
        vtx.push_back(a); vtx.push_back(d); vtx.push_back(e);
    };

    // Group particles by material so we can bind each cloud material's texture in
    // one draw. We build all verts, tracking per-material spans.
    struct Span { int material; UINT start, count; };
    std::vector<Span> spans;
    // sort particle indices by material (stable enough: simple bucket by material)
    std::vector<int> order(simulation.particles.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    std::sort(order.begin(), order.end(), [](int a, int b){ return simulation.particles[a].material < simulation.particles[b].material; });

    int curMat = -2; UINT spanStart = 0;
    float straight = 0;
    for (int oi = 0; oi < (int)order.size(); ++oi) {
        const FxParticle& p = simulation.particles[order[oi]];
        if (p.material != curMat) {
            if (curMat != -2) spans.push_back({curMat, spanStart, (UINT)vtx.size() - spanStart});
            curMat = p.material; spanStart = (UINT)vtx.size();
            D3D11_BLEND_DESC desc{};
            if (auto state = blendFor(curMat)) state->GetDesc(&desc);
            straight = desc.RenderTarget[0].SrcBlend == D3D11_BLEND_SRC_ALPHA ? 1.0f : 0.0f;
        }
        auto q = simulation.sprite(p, blendFor(curMat) == g_blendAdd.Get() ? 0.55f : 1.0f);
        emitQuad(q.center, q.sx, q.sy, q.rotation, q.rgba, q.u0, q.v0, q.u1, q.v1,
                 q.nextU - q.u0, q.nextV - q.v0, q.blend, straight);
    }
    if (curMat != -2) spans.push_back({curMat, spanStart, (UINT)vtx.size() - spanStart});

    // Effect lights: a soft additive glow disc at the bone position.
    if (!lights.empty()) {
        UINT ls = (UINT)vtx.size();
        for (const auto& L : lights) {
            float rad = std::max(0.02f, L.farDistance * 0.5f);
            float inten = std::clamp(L.intensity, 0.05f, 4.0f);
            float col[4] = {L.color[0]*inten, L.color[1]*inten, L.color[2]*inten, 1.0f};
            emitQuad({L.pos[0], L.pos[1], L.pos[2]}, rad, rad, 0, col, 0, 0, 1, 1, 0, 0, 0, 0);
        }
        spans.push_back({-1, ls, (UINT)vtx.size() - ls});
    }
    if (!uploadVertices(vtx)) return;
    D3D11_MAPPED_SUBRESOURCE ms{};
    // upload mvp
    if (SUCCEEDED(g_ctx->Map(g_partCb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        std::memcpy(ms.pData, mvp.m, 64); g_ctx->Unmap(g_partCb.Get(), 0);
    }

    // Depth-test on, depth writes off. Each span binds its own AMAT blend.
    const float bf[4] = {0, 0, 0, 0};
    g_ctx->OMSetDepthStencilState(g_dssNoWrite.Get(), 0);
    g_ctx->RSSetState(g_rsSolid.Get());
    g_ctx->IASetInputLayout(g_partIl.Get());
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_partVs.Get(), nullptr, 0);
    g_ctx->PSSetShader(g_partPs.Get(), nullptr, 0);
    ID3D11Buffer* cbs[] = {g_partCb.Get()};
    g_ctx->VSSetConstantBuffers(0, 1, cbs);
    ID3D11SamplerState* samps[] = {g_samp.Get()};
    g_ctx->PSSetSamplers(0, 1, samps);

    for (const auto& s : spans) {
        if (s.count == 0) continue;
        g_ctx->OMSetBlendState(blendFor(s.material), bf, 0xffffffff);
        ID3D11ShaderResourceView* srv = g_softDisc.Get();
        if (s.material >= 0 && s.material < (int)g_mats.size() && g_mats[s.material].srv)
            srv = g_mats[s.material].srv.Get();
        ID3D11ShaderResourceView* srvs[] = {srv};
        g_ctx->PSSetShaderResources(0, 1, srvs);
        g_ctx->Draw(s.count, s.start);
    }
    // restore sane defaults for any following passes
    g_ctx->OMSetDepthStencilState(g_dss.Get(), 0);
    g_ctx->OMSetBlendState(g_blendOpaque.Get(), bf, 0xffffffff);
}

// ==========================================================================
// Blender-style interactive transform gizmo
// ==========================================================================

} // namespace castlemist::render

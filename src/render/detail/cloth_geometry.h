#pragma once

#include "castlemist/native/gw2model.hpp"
#include "castlemist/sim/GrCloth.h"
#include "gr_fvf.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace castlemist::gw2bgfxview::detail {

struct ClothVertex {
    float pos[3];
    uint8_t weights[4], indices[4], frame[3][4];
    float uv[2];

    void setFrame(const cloth::GrCloth& surface, size_t i) {
        const glm::vec3 basis[] = {surface.normals()[i], surface.tangents()[i], surface.bitangents()[i]};
        for (int axis = 0; axis < 3; ++axis)
            for (int c = 0; c < 3; ++c)
                frame[axis][2-c] = uint8_t(std::lround(127.5f * (std::clamp(basis[axis][c],-1.f,1.f)+1)));
    }
};
static_assert(sizeof(ClothVertex) == 40);

// Indices into clothPieces for the accepted tail of the mesh list. Keep
// the mapping explicit because malformed or coarse pieces may be skipped.
inline std::vector<size_t> appendCloth(const model::Model& source, std::vector<model::GeosetRaw>& meshes,
                                       const char* fallbackBone, bool standaloneOnly = false) {
    std::vector<size_t> accepted;
    const auto originalCount = meshes.size();
    for (size_t index = 0; index < source.clothPieces.size(); ++index) {
        const auto& piece = source.clothPieces[index];
        if (standaloneOnly && std::any_of(meshes.begin(),meshes.begin()+originalCount,[&](const auto& mesh) {
                return !mesh.lodProxy && mesh.materialIndex == piece.materialIndex;
            })) continue;
        const size_t n = piece.verts.size();
        if (!n || n > 65536 || piece.indices.empty() || piece.indices.size() % 3 ||
            std::any_of(piece.indices.begin(), piece.indices.end(), [n](auto i) { return i >= n; }))
            continue;
        std::vector<glm::vec3> pos;
        std::vector<glm::vec2> uv;
        for (const auto& v : piece.verts) {
            pos.emplace_back(v.px, v.py, v.pz);
            uv.emplace_back(v.u, v.v);
        }
        cloth::GrCloth surface;
        surface.init(pos, 0, {}, {}, {}, {}, piece.indices, {}, std::move(uv));
        surface.rebuildSurfaceFrame();
        model::GeosetRaw gs;
        gs.sourceIndex = uint32_t(meshes.size());
        gs.materialIndex = piece.materialIndex;
        gs.fvf = gw2bgfx::GR_FVF_POSITION | gw2bgfx::GR_FVF_WEIGHTS | gw2bgfx::GR_FVF_GROUP |
                 gw2bgfx::GR_FVF_TANGENT_FRAME | 0x100; // float2 UV0
        gs.vertexCount = uint32_t(n);
        gs.indices.assign(piece.indices.begin(), piece.indices.end());
        gs.boneBindings = piece.boneBindings;
        if (gs.boneBindings.empty()) gs.boneBindings.push_back(model::tokenizeBoneName(fallbackBone));
        gs.vertexBytes.resize(n * sizeof(ClothVertex));
        for (size_t i = 0; i < n; ++i) {
            const auto& v = piece.verts[i];
            ClothVertex vertex{{v.px, v.py, v.pz}, {}, {}, {}, {v.u, v.v}};
            for (int k = 0; k < 4; ++k) {
                vertex.indices[k] = v.boneIdx[k];
                vertex.weights[k] = uint8_t(std::lround(v.boneWt[k] * 255));
            }
            vertex.setFrame(surface,i);
            std::memcpy(gs.vertexBytes.data() + i * sizeof(vertex), &vertex, sizeof(vertex));
        }
        meshes.push_back(std::move(gs));
        accepted.push_back(index);
    }
    return accepted;
}

// Solve in model space. The normal shader still handles the material and
// world transform, but the CPU has already applied the pose to the pins.
struct ClothSurface {
    cloth::GrCloth solver;
    std::vector<ClothVertex> vertices;
    std::vector<glm::mat4> palette;
    std::vector<uint8_t> rest;
    glm::vec3 lastOrigin{};
    float gravity = 1, wind = 0;
    bool active = false, reset = false;

    ClothSurface(const model::ClothPiece& piece, const model::GeosetRaw& gs)
        : vertices(piece.verts.size()), palette(gs.boneBindings.size(),glm::mat4(1)),
          rest(gs.vertexBytes), gravity(piece.gravity), wind(piece.wind) {
        std::memcpy(vertices.data(),rest.data(),rest.size());
        std::vector<glm::vec3> pos;
        std::vector<glm::vec2> uv;
        std::vector<cloth::ClothBoneWeight> weights;
        for (const auto& v : piece.verts) {
            pos.emplace_back(v.px,v.py,v.pz);
            uv.emplace_back(v.u,v.v);
            auto& group = weights.emplace_back();
            for (int k=0; k<4; ++k) {
                group.bone[k] = v.boneIdx[k];
                group.weight[k] = v.boneWt[k];
            }
        }
        std::vector<cloth::ClothConstraint> constraints;
        std::vector<cloth::ClothWeld> welds;
        for (const auto& e : piece.edges) {
            if (e.a >= pos.size() || e.b >= pos.size()) continue;
            if (e.relationship == 2) {
                if (e.b >= piece.lockCount) welds.push_back({e.a,e.b});
                else if (e.a >= piece.lockCount) welds.push_back({e.b,e.a});
            } else if (std::isfinite(e.restLength) && e.restLength > 0)
                constraints.push_back({e.a,e.b,e.relationship,e.restLength});
        }
        cloth::ClothParams params;
        params.windResistance = piece.drag;
        params.inertiaMass = piece.weight;
        params.motionFollow = piece.translateWeight;
        params.gravityScale = 0; // apply world down through the actual attachment basis below
        solver.init(pos,piece.lockCount,std::move(constraints),std::move(welds),
                    std::move(weights),{},piece.indices,params,std::move(uv));
    }

    void update(float dt, const glm::mat4& world, bool underwater) {
        const glm::vec3 origin(world[3]);
        if (reset || !active || glm::length(origin-lastOrigin) > 160.f) solver.resetPose(palette);
        reset = false;
        lastOrigin = origin;
        active = true;
        const float down = -cloth::cloth_consts::kGravity*gravity*(underwater ? .15f : 1.f);
        const glm::vec3 force = glm::mat3(glm::affineInverse(world))*glm::vec3(45*wind,down,0);
        solver.update(dt,palette,world,force);
        for (size_t i=0; i<vertices.size(); ++i) {
            const auto& pos = solver.positions()[i];
            auto& v = vertices[i];
            for (int c=0; c<3; ++c) v.pos[c] = pos[c];
            v.setFrame(solver,i);
        }
    }
};

} // namespace castlemist::gw2bgfxview::detail

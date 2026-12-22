#pragma once

#include "castlemist/native/gw2model.hpp"
#include "castlemist/sim/GrCloth.h"
#include "gr_fvf.h"

#include <algorithm>
#include <cmath>

namespace castlemist::gw2bgfxview::detail {

// Hair and capes can live entirely in MODL.clothData. Draw the rest
// geometry with the authored skin weights alongside the static GEOM pieces.
inline void appendCloth(const model::Model& source, std::vector<model::GeosetRaw>& meshes,
                        const char* fallbackBone) {
    struct ClothVertex {
        float pos[3];
        uint8_t weights[4], indices[4], frame[3][4];
        float uv[2];
    };
    static_assert(sizeof(ClothVertex) == 40);
    for (const auto& piece : source.clothPieces) {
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
            const glm::vec3 basis[] = {surface.normals()[i], surface.tangents()[i], surface.bitangents()[i]};
            for (int axis = 0; axis < 3; ++axis)
                for (int c = 0; c < 3; ++c)
                    vertex.frame[axis][2-c] = uint8_t(std::lround(127.5f * (basis[axis][c] + 1)));
            std::memcpy(gs.vertexBytes.data() + i * sizeof(vertex), &vertex, sizeof(vertex));
        }
        meshes.push_back(std::move(gs));
    }
}

} // namespace castlemist::gw2bgfxview::detail

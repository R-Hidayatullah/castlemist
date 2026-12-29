#pragma once

#include "castlemist/core/packfile.h"
#include "castlemist/extract/composite.h"
#include "castlemist/native/granny_pose.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace castlemist::gw2bgfxview::detail {

struct Delta {
    uint16_t index;
    float xyz[3];
};

struct Target {
    uint64_t token;
    std::vector<Delta> positions, normals;
};

using Weights = std::map<uint64_t, float>;

// ModelMeshDataV66 has two independent sparse streams per target. Only
// resolve the source GEOM slot of a draw that survived LOD/visibility setup.
inline std::vector<Target> readTargets(const std::vector<uint8_t>& bytes, size_t slot,
                                       size_t vertices) {
    core::PackfileHeader header;
    if (!core::read_header(bytes, header)) return {};
    core::PackfileReader r(bytes, header.pointer_size);
    const auto width = r.pointer_size();
    const size_t ap = r.array_ptr_size();
    std::vector<Target> targets;
    for (auto& chunk : core::chunks(bytes)) {
        if (std::memcmp(chunk.name, "GEOM", 4) || chunk.version != 1) continue;
        auto inside = [&](size_t p, size_t n) {
            return p >= chunk.root && p <= chunk.end && n <= chunk.end - p;
        };
        size_t meshes, first;
        if (!inside(chunk.root, ap) || slot >= r.array(chunk.root, meshes) ||
            !inside(meshes, (slot+1)*width)) return {};
        const size_t mesh = r.deref(meshes + slot*width);
        if (!inside(mesh, 8+ap)) return {};
        const auto count = r.array(mesh+8, first);
        const size_t stride = 2*ap+8;
        if (count > 256 || !inside(first, stride*count)) return {};
        size_t budget = std::min<size_t>(chunk.payload_size()/14, 500000);
        auto read = [&](size_t field, std::vector<Delta>& deltas) {
            size_t p;
            const size_t n = r.array(field, p);
            if (!n) return r.u32(field) == 0;
            if (n > budget || !inside(p, n*14)) return false;
            budget -= n;
            for (size_t i = 0; i < n; ++i, p+=14) {
                Delta d{uint16_t(r.u16(p)), {r.f32(p+2), r.f32(p+6), r.f32(p+10)}};
                if (d.index >= vertices) return false;
                for (float f : d.xyz) if (!std::isfinite(f) || std::abs(f) > 1e5f) return false;
                deltas.push_back(d);
            }
            return true;
        };
        for (size_t i = 0; i < count; ++i) {
            const size_t row = first + i*stride;
            Target t{r.bytes().u64(row+2*ap), {}, {}};
            if (t.token && read(row, t.positions) && read(row+ap, t.normals) &&
                (!t.positions.empty() || !t.normals.empty())) targets.push_back(std::move(t));
        }
        break;
    }
    return targets;
}

struct MorphMesh {
    std::vector<Target> targets;
    std::vector<uint8_t> source;
    size_t stride = 0, normalOffset = 0;
    bool floatNormal = false, packedNormal = false;

    std::vector<uint8_t> evaluate(const Weights& weights) const {
        auto result = source;
        if (stride < 12) return result;
        for (const auto& target : targets) {
            auto it = weights.find(target.token);
            if (it == weights.end() || !std::isfinite(it->second) || std::abs(it->second) < 1e-6f) continue;
            auto add = [&](const Delta& d, size_t offset, bool packed) {
                if (d.index >= result.size()/stride || offset + (packed ? 4 : 12) > stride) return;
                auto p = result.data() + stride*d.index + offset;
                for (int i = 0; i < 3; ++i) {
                    const float delta = it->second*d.xyz[i];
                    if (packed) {
                        // BGRA signed normal in the packed tangent frame.
                        p[2-i] = uint8_t(std::clamp(p[2-i] + delta*127.5f + .5f, 0.f, 255.f));
                    } else {
                        float value;
                        std::memcpy(&value, p+4*i, 4);
                        value += delta;
                        std::memcpy(p+4*i, &value, 4);
                    }
                }
            };
            for (auto& d : target.positions) add(d, 0, false);
            if (floatNormal || packedNormal)
                for (auto& d : target.normals) add(d, normalOffset, packedNormal);
        }
        return result;
    }
};

inline void adjustBone(granny::LocalFactors& factors, const extract::composite::FaceBone& bone, float weight) {
    const float t = weight * (weight < 0 ? std::abs(bone.minimum) : bone.maximum);
    for (int k = 0; k < 3; ++k) {
        factors.scale[k] = std::max(.1f, factors.scale[k] * (1 + t * bone.scale[k]));
        factors.translation[k] = std::max(.1f, factors.translation[k] * (1 + t * bone.translate[k]));
    }
}

} // namespace castlemist::gw2bgfxview::detail

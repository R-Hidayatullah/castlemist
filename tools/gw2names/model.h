#pragma once

#include "castlemist/core/packfile.h"
#include "castlemist/extract/composite.h"

#include <set>
#include <string>
#include <utility>

namespace gw2names {

struct ModelHints {
    std::set<std::string> meshes, materials;
    std::set<std::pair<uint32_t, std::string>> uses;
};

// Walk only the naming fields and dependencies. Loading vertices, animations
// and shaders here would make scanning every model prohibitively expensive.
inline ModelHints model_hints(const std::vector<uint8_t>& bytes) {
    using namespace castlemist;
    ModelHints result;
    core::PackfileHeader h;
    if (!core::is_packfile(bytes, "MODL") || !core::read_header(bytes, h)) return result;
    const size_t w = h.pointer_size;
    core::PackfileReader r(bytes, h.pointer_size);
    for (const auto& chunk : core::chunks(bytes)) {
        if (chunk.size < 8 || chunk.size > bytes.size() - chunk.offset - 8) break;
        const size_t root = chunk.root, end = chunk.offset + 8 + chunk.size;
        auto fits = [&](size_t p, size_t n) { return p >= root && p <= end && n <= end - p; };
        auto array = [&](size_t p, size_t stride, auto visit) {
            if (!fits(p, 4 + w)) return;
            size_t first = r.deref(p + 4), count = r.u32(p);
            if (!fits(first, count * stride)) return;
            for (size_t i = 0; i < count; ++i) visit(first + i * stride);
        };
        auto link = [&](size_t p, const char* role) {
            if (!fits(p, w) || !fits(r.deref(p), 4)) return;
            if (auto id = r.fileref(p)) result.uses.emplace(id, role);
        };
        std::string_view tag(chunk.name);
        if (tag == "GEOM" && chunk.version == 1) {
            // ModelMeshDataV66. The token is a lossy authoring hint.
            array(root, w, [&](size_t slot) {
                size_t mesh = r.deref(slot);
                if (!fits(mesh, 60 + 4 * w)) return;
                auto token = r.bytes().u64(mesh + 20 + 2 * w);
                auto name = extract::composite::componentName(token);
                if (name.find_first_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos)
                    result.meshes.insert(name);
                size_t p = r.deref(mesh + 60 + 3 * w);
                if (!fits(p, 1)) return;
                size_t q = p;
                while (q < end && q - p < 128 && bytes[q] >= 32 && bytes[q] <= 126) ++q;
                if (q > p && q < end && !bytes[q])
                    result.materials.emplace(reinterpret_cast<const char*>(bytes.data() + p), q - p);
            });
        } else if (tag == "MODL" && chunk.version >= 65 && chunk.version <= 70) {
            // ModelPermutationDataV65/V66 -> ModelMaterialData -> ModelTextureData.
            array(root, 12 + w, [&](size_t permutation) {
                array(permutation + 8, w, [&](size_t slot) {
                    size_t mat = r.deref(slot);
                    if (!fits(mat, 24 + 2 * w)) return;
                    link(mat + 12, "material");
                    array(mat + 20 + w, 25 + w, [&](size_t tex) { link(tex, "texture"); });
                });
            });
        } else if (tag == "SKEL" && chunk.version == 1) {
            link(root + w, "skeleton");
        }
    }
    return result;
}

} // namespace gw2names

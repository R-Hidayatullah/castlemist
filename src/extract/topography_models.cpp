#include "topography_models.h"
#include "map_placements.h"
#include "castlemist/core/map_transform.h"
#include "castlemist/format/struct_template.h"

#include <cmath>
#include <unordered_map>

namespace castlemist::extract::topography {
namespace {

void collect_meshes(const model::Model& model, VisualModels::Geometry& dest) {
    const bool detailed = std::any_of(model.meshes.begin(), model.meshes.end(), [](const auto& m) {
        return !m.lodProxy && !m.indices.empty() && !m.vertices.empty();
    });
    for (const auto& mesh : model.meshes) {
        if ((detailed && mesh.lodProxy) || mesh.indices.empty()) continue;
        if (std::any_of(mesh.vertices.begin(),mesh.vertices.end(),[](const auto& v) {
            return !(std::abs(v.px)<1e7 && std::abs(v.py)<1e7 && std::abs(v.pz)<1e7);
        })) continue;
        const uint32_t base = uint32_t(dest.vertices.size());
        for (const auto& v : mesh.vertices) dest.vertices.push_back({v.px,v.py,v.pz});
        for (size_t i = 0; i+2 < mesh.indices.size(); i += 3) {
            const auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
            if (std::max({a,b,c}) >= mesh.vertices.size()) continue;
            dest.indices.insert(dest.indices.end(), {base+a,base+b,base+c});
        }
    }
}

} // namespace

void VisualModels::load(const std::vector<uint8_t>& bytes, const std::string& archive,
                        const MapTerrainSurface* ground) {
    auto schema = tpl::get_or_auto_load();
    if (!schema) throw std::runtime_error("Prop meshes need gw2_packfile.json from the data pack.");
    model::Extractor map(bytes,*schema);
    std::vector<MapFilePlacement> placements;
    append_props(placements,map.parseMapProps());
    propCount = placements.size();
    append_zones(placements,map.parseMapZones(),ground);
    zoneCount = placements.size()-propCount;
    std::vector<uint32_t> ids;
    std::unordered_map<uint32_t,size_t> slot;
    for (const auto& p : placements) {
        const auto& in = p.instance;
        auto finite = [](float x) { return std::isfinite(x); };
        if (!(in.scale > 0 && finite(in.scale)) ||
            !std::all_of(std::begin(in.pos),std::end(in.pos),finite) ||
            !std::all_of(std::begin(in.rot),std::end(in.rot),finite)) continue;
        auto [it,inserted] = slot.emplace(p.fileId,ids.size());
        if (inserted) {
            ids.push_back(p.fileId);
            models.emplace_back();
        }
        models[it->second].instances.push_back(p.instance);
    }

    Gw2Dat dat;
    load_dat_file(dat,archive);
    parallel_for(ids.size(), [&](size_t i) {
        try {
            auto data = load_modl_bytes_by_fileid(dat,ids[i]);
            if (data.empty()) return;
            collect_meshes(model::Extractor(data,*schema).extractStatic(false),models[i]);
        } catch (const std::exception&) {
            models[i].indices.clear();
        }
    });
    for (size_t i = 0; i < ids.size(); ++i)
        if (models[i].indices.empty()) missing.push_back(ids[i]);
    if (ids.empty() || missing.size() == ids.size())
        throw std::runtime_error("No visual geometry resolved. Check the archive and template or turn off meshes.");
}

void VisualModels::sample(Surface& grid) const {
    uint64_t budget = 4000000000ULL;
    std::vector<Point> points;
    for (const auto& model : models) {
        if (model.indices.empty()) continue;
        points.resize(model.vertices.size());
        for (const auto& in : model.instances) {
            const core::MapTransform transform(in.pos,in.rot,in.scale);
            bool valid = true;
            for (size_t i = 0; i < points.size(); ++i) {
                const auto& v = model.vertices[i];
                auto world = [&](int axis) {
                    const auto& r = transform.m[axis];
                    return double(r[0])*v.x + double(r[1])*v.y + double(r[2])*v.z + r[3];
                };
                points[i] = {(world(0)-grid.x0)/grid.dx, (world(1)-grid.y0)/grid.dy, -world(2)};
                const auto& p = points[i];
                if (!(std::abs(p.x)<1e10 && std::abs(p.y)<1e10 && std::abs(p.h)<1e7)) {
                    valid = false;
                    break;
                }
            }
            if (!valid) continue;
            for (size_t i = 0; i < model.indices.size(); i += 3) {
                const Point a = points[model.indices[i]], b = points[model.indices[i+1]],
                            c = points[model.indices[i+2]];
                // Foliage cards can face either way. Sample both windings, as
                // the texture-free view has no material data for face culling.
                if ((b.x-a.x)*(c.y-a.y) < (b.y-a.y)*(c.x-a.x))
                    sample_triangle(grid,a,c,b,budget);
                else
                    sample_triangle(grid,a,b,c,budget);
            }
        }
    }
}

nlohmann::json VisualModels::report() const {
    size_t props = 0, zones = 0;
    uint64_t triangles = 0;
    for (const auto& model : models) {
        if (model.indices.empty()) continue;
        triangles += model.instances.size()*(model.indices.size()/3);
        for (const auto& instance : model.instances) {
            if (instance.layer == 3) ++zones;
            else ++props;
        }
    }
    return {{"requestedFiles",models.size()}, {"loadedFiles",models.size()-missing.size()},
            {"missingFileIds",missing}, {"propPlacements",propCount}, {"resolvedProps",props},
            {"zonePlacements",zoneCount}, {"resolvedZones",zones}, {"triangles",triangles}};
}

} // namespace castlemist::extract::topography

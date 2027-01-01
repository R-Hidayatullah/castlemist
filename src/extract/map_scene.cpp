/// @file
/// @brief mapc/area packfile to a coordinated MapScene (props, terrain, collision, zones).

#include "internal.h"
#include "map_placements.h"
#include "prop_texture_cache.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

#include "castlemist/extract/homestead_preview.h"
#include <unordered_map>

#include "castlemist/format/struct_template.h"

#include "castlemist/core/packfile.h"

namespace castlemist::extract {

// Builds a renderable model from the Havok collision mesh (walls/floors/ramps).
// Rendered as a translucent orange overlay (material kind 3) so the collidable
// geometry is clearly distinguishable from props/terrain/water.
std::shared_ptr<ModelPreview> build_collision_model(const castlemist::model::Extractor::MapCollision& c) {
    if (!c.present) return nullptr;
    size_t nv = c.verts.size() / 3;
    if (nv < 3 || c.indices.size() < 3) return nullptr;

    std::vector<float> nrm(nv * 3, 0.0f);
    for (size_t t = 0; t + 2 < c.indices.size(); t += 3) {
        uint32_t a = c.indices[t], b = c.indices[t + 1], d = c.indices[t + 2];
        if (a >= nv || b >= nv || d >= nv) continue;
        const float* pa = &c.verts[a * 3]; const float* pb = &c.verts[b * 3]; const float* pd = &c.verts[d * 3];
        float u[3] = {pb[0]-pa[0], pb[1]-pa[1], pb[2]-pa[2]}, v[3] = {pd[0]-pa[0], pd[1]-pa[1], pd[2]-pa[2]};
        float fn[3] = {u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]};
        for (uint32_t idx : {a, b, d}) for (int k = 0; k < 3; ++k) nrm[idx * 3 + k] += fn[k];
    }

    auto model = std::make_shared<ModelPreview>();
    model->meshes.emplace_back();
    ModelMeshCPU& mesh = model->meshes[0];
    mesh.materialIndex = 0;
    mesh.vertices.reserve(nv);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (size_t i = 0; i < nv; ++i) {
        const float* p = &c.verts[i * 3];
        float n[3] = {nrm[i*3], nrm[i*3+1], nrm[i*3+2]};
        float nl = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]); if (nl < 1e-6f) { n[2] = 1; nl = 1; }
        mesh.vertices.push_back(GVertex{p[0], p[1], p[2], n[0]/nl, n[1]/nl, n[2]/nl, 0,0,0, 0,0,0, 0,0});
        for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
    }
    mesh.indices = c.indices;
    ModelMaterialCPU mat; mat.index = 0; mat.kind = 3; // collision (translucent orange)
    model->materials.push_back(mat);
    model->totalVerts = static_cast<uint32_t>(nv);
    model->totalTris = static_cast<uint32_t>(c.indices.size() / 3);
    for (int k = 0; k < 3; ++k) model->center[k] = (lo[k] + hi[k]) * 0.5f;
    float ext[3] = {hi[0]-lo[0], hi[1]-lo[1], hi[2]-lo[2]};
    model->radius = 0.5f * std::sqrt(ext[0]*ext[0] + ext[1]*ext[1] + ext[2]*ext[2]);
    return model;
}

// The orbit and fly views share the geometry. Choose a smaller native
// texture mip for large prop sets to limit peak CPU and GPU memory.
static int prop_texture_edge(size_t count) {
    return count > 1024 ? 128 : count > 128 ? 256 : 512;
}

static std::vector<std::shared_ptr<ModelPreview>> load_static_props(
        const std::vector<uint32_t>& ids, Gw2Dat& dat, const nlohmann::json& tpl) {
    std::vector<std::shared_ptr<ModelPreview>> loaded(ids.size());
    PropTextureCache cache(prop_texture_edge(ids.size()));
    parallel_for(ids.size(), [&](size_t i) {
        try {
            auto bytes = load_modl_bytes_by_fileid(dat, ids[i]);
            if (core::has_chunk(bytes,"GEOM"))
                loaded[i] = build_model_preview(bytes, dat, tpl, false, 0, &cache);
        } catch (const std::exception&) {
            // A malformed prop must not terminate a worker or hide the map.
        }
    });
    return loaded;
}

// Resolve every distinct file once, including models shared by props and zones.
// Compact failed reads without shifting any other instance's model index.
static void load_placements(MapScene& scene, Gw2Dat& dat, const nlohmann::json& tpl) {
    std::vector<uint32_t> ids;
    std::unordered_map<uint32_t, int> models;
    for (const auto& p : scene.nativePlacements)
        if (models.emplace(p.fileId,-1).second) ids.push_back(p.fileId);
    auto loaded = load_static_props(ids, dat, tpl);
    scene.models.reserve(ids.size());
    scene.modelFileIds.reserve(ids.size());
    for (size_t i = 0; i < ids.size(); ++i) {
        if (!loaded[i] || !loaded[i]->totalTris) continue;
        models.at(ids[i]) = int(scene.models.size());
        scene.models.push_back(std::move(*loaded[i]));
        scene.modelFileIds.push_back(ids[i]);
    }
    scene.loadedModels = uint32_t(scene.models.size());
    scene.instances.reserve(scene.nativePlacements.size());
    for (const auto& p : scene.nativePlacements) {
        const int model = models.at(p.fileId);
        if (model < 0) continue;
        auto& instance = scene.instances.emplace_back(p.instance);
        instance.model = model;
    }
}

std::shared_ptr<MapScene> build_map_scene(const std::vector<uint8_t>& map_bytes, const std::string& dat_path,
                                          const nlohmann::json& tpl, bool deferModels) {
    std::vector<castlemist::model::Extractor::MapProp> props;
    castlemist::model::Extractor::MapTerrain terr;
    castlemist::model::Extractor::MapCollision coll;
    castlemist::model::Extractor::MapEnvLight envLight;
    try {
        castlemist::model::Extractor ex(map_bytes, tpl);
        props = ex.parseMapProps();
        terr = ex.parseTerrain();
        coll = ex.parseMapCollision();
        try { envLight = ex.parseMapEnv(); } catch (const std::exception&) { /* env is optional */ }
    } catch (const std::exception&) {
        return nullptr;
    }

    Gw2Dat dat;
    try {
        load_dat_file(dat, dat_path);
    } catch (const std::exception&) {
        return nullptr;
    }

    auto scene = std::make_shared<MapScene>();
    scene->totalProps = static_cast<uint32_t>(props.size());
    if (envLight.present) {
        MapEnvRig& r = scene->env;
        r.present = true; r.sunIntensity = envLight.sunIntensity; r.fillIntensity = envLight.fillIntensity;
        r.lightCount = envLight.lightCount;
        for (int k = 0; k < 3; ++k) { r.sunDir[k] = envLight.sunDir[k]; r.sunColor[k] = envLight.sunColor[k]; r.fillColor[k] = envLight.fillColor[k]; }
    }

    scene->deferredNativeModels = deferModels;
    append_props(scene->nativePlacements, props);

    // Terrain has its own GPU grid. Never flatten it into prop geometry or bake
    // a second copy for the free camera.
    scene->terrain = build_terrain_grid(terr);
    if (scene->terrain) {
        auto& grid = *scene->terrain;
        grid.hasWater = coll.hasWater && std::isfinite(coll.waterZ);
        grid.waterZ = grid.hasWater ? coll.waterZ : 0;
        if (!deferModels) bind_terrain_materials(grid, map_bytes, dat);
    }
    try {
        auto zones = model::Extractor(map_bytes, tpl).parseMapZones();
        append_zones(scene->nativePlacements, zones, scene->terrain.get());
    } catch (const std::exception&) { /* optional zones */ }
    if (!deferModels) load_placements(*scene, dat, tpl);
    if (!deferModels) if (auto cm = build_collision_model(coll)) {
        MapInstance in;
        in.model = static_cast<int>(scene->models.size());
        in.scale = 1.0f; in.layer = 2;
        scene->models.push_back(std::move(*cm));
        scene->modelFileIds.push_back(0); // synthetic overlay, no AMAT to re-extract
        scene->instances.push_back(in);
    }

    if (!scene->terrain && scene->instances.empty() && scene->nativePlacements.empty()) return nullptr;
    return scene;
}


} // namespace castlemist::extract

// ---- public API (declared in castlemist/extract/entry_extractor.h) ----

using namespace castlemist::extract;

std::shared_ptr<MapScene> build_map_zone_layer(const std::vector<uint8_t>& map_bytes, const std::string& dat_path) {
    auto tplp = castlemist::tpl::get();
    if (!tplp || dat_path.empty()) return nullptr;
    const nlohmann::json& tpl = *tplp;
    std::vector<castlemist::model::Extractor::MapZoneInst> zones;
    std::shared_ptr<MapTerrainSurface> grid;
    try {
        castlemist::model::Extractor ex(map_bytes, tpl);
        zones = ex.parseMapZones();
        // Zone scatter sits ON the ground, so each placement's z comes from the
        // heightfield; parseMapZones only fills in the zone's flat zPos fallback.
        try { grid = build_terrain_grid(ex.parseTerrain()); } catch (const std::exception&) {}
    } catch (const std::exception&) {
        return nullptr;
    }
    if (zones.empty()) return nullptr;
    Gw2Dat dat;
    try { load_dat_file(dat, dat_path); } catch (const std::exception&) { return nullptr; }
    auto scene = std::make_shared<MapScene>();
    append_zones(scene->nativePlacements, zones, grid.get());
    load_placements(*scene, dat, tpl);
    if (scene->instances.empty()) return nullptr;
    return scene;
}

void append_homestead_preview(MapScene& scene, const std::string& dat_path,
                              uint32_t selectedBaseId, const std::filesystem::path& manifest) {
    append_homestead_preview(scene, dat_path, selectedBaseId, load_homestead_preview(manifest));
}

void castlemist::extract::append_homestead_preview(MapScene& scene, const std::string& dat_path,
                                                   uint32_t selectedBaseId, const HomesteadPreview& preview) {
    if (scene.homesteadPreview || scene.modelFileIds.size() != scene.models.size())
        throw std::runtime_error("Invalid or already augmented map scene");
    if (!selectedBaseId || preview.mapBaseId != selectedBaseId)
        throw std::runtime_error("Homestead preview is for a different map base ID");
    auto tpl = castlemist::tpl::get();
    if (!tpl) throw std::runtime_error("Load the current packfile template first");
    Gw2Dat dat;
    load_dat_file(dat, dat_path);
    if (get_by_base_id(dat, preview.mapFileId) != selectedBaseId)
        throw std::runtime_error("Homestead map file/base mapping has changed");
    std::unordered_set<uint32_t> seen;
    for (auto fid : scene.modelFileIds) if (fid) seen.insert(fid);
    std::vector<uint32_t> newIds;
    for (const auto& p : preview.placements) {
        if (!p.baseId || get_by_base_id(dat, p.fileId) != p.baseId)
            throw std::runtime_error("Homestead model file/base mapping has changed: " + std::to_string(p.fileId));
        if (seen.insert(p.fileId).second) newIds.push_back(p.fileId);
    }
    for (const auto& p : preview.placements) {
        auto instance = p.instance;
        instance.layer = kHomesteadPreviewLayer;
        scene.nativePlacements.push_back({p.fileId, instance});
    }
    if (scene.deferredNativeModels) {
        // Still validate every reference, but do not decode the legacy copies.
        append_homestead_instances(scene, preview);
        return;
    }
    // Use the same model/material path for additional decorations.
    auto loaded = load_static_props(newIds, dat, *tpl);
    for (size_t i = 0; i < newIds.size(); ++i) {
        if (!loaded[i] || loaded[i]->meshes.empty()) continue;
        scene.models.push_back(std::move(*loaded[i]));
        scene.modelFileIds.push_back(newIds[i]);
        ++scene.loadedModels;
    }
    if (!newIds.empty()) scene.gameMaterialsLoaded = false;
    append_homestead_instances(scene, preview);
}

bool augment_map_scene_game(MapScene& scene, const std::string& dat_path) {
    if (scene.gameMaterialsLoaded) return true;
    auto tplp = castlemist::tpl::get();
    if (!tplp || dat_path.empty()) return false;
    const nlohmann::json& tpl = *tplp;
    if (scene.modelFileIds.size() != scene.models.size()) return false;

    Gw2Dat dat;
    try { load_dat_file(dat, dat_path); } catch (const std::exception&) { return false; }

    PropTextureCache cache(prop_texture_edge(scene.loadedModels));
    std::atomic<bool> any{false};
    parallel_for(scene.models.size(), [&](size_t i) {
        if (!scene.models[i].gameMaterials.empty()) { any.store(true); return; } // already have
        uint32_t fid = scene.modelFileIds[i];
        if (!fid) return;
        try {
            auto modl = load_modl_bytes_by_fileid(dat, fid);
            if (!castlemist::core::has_chunk(modl, "GEOM")) return;
            // The same MODL keeps geometry and material indices stable, so
            // only the game samplers and shader resources need a GPU upload.
            auto mp = build_model_preview(modl, dat, tpl, true, 0, &cache);
            if (mp && !mp->gameMaterials.empty()) {
                scene.models[i] = std::move(*mp);
                any.store(true);
            }
        } catch (const std::exception&) {
            // Keep this prop's preview materials if game extraction fails.
        }
    });
    scene.gameMaterialsLoaded = any.load();
    return scene.gameMaterialsLoaded;
}

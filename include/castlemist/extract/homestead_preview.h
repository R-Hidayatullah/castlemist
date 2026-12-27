#pragma once

// Shared placement data for native Decorations XML and CMHOMESTEAD1 scenes.
#include "castlemist/extract/map_types.h"

#include <cmath>
#include <filesystem>
#include <istream>
#include <limits>
#include <locale>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace castlemist::extract {
struct HomesteadPlacement {
    uint32_t id = 0, fileId = 0, baseId = 0;
    MapInstance instance;
    bool payload = false;
};
struct HomesteadPreview {
    uint32_t mapId = 0, mapFileId = 0, mapBaseId = 0;
    std::vector<HomesteadPlacement> placements;
};

inline constexpr size_t maxHomesteadPlacements = 10000;
HomesteadPreview parse_homestead_xml(const std::string& xml);
// XML needs the open archive index. Scene manifests already carry file/base IDs.
HomesteadPreview load_homestead_preview(const std::filesystem::path& path);
void append_homestead_preview(MapScene& scene, const std::string& datPath,
                              uint32_t selectedBaseId, const HomesteadPreview& preview);

inline HomesteadPreview read_homestead_preview(std::istream& in) {
    in.imbue(std::locale::classic());
    auto uint = [&]() -> uint32_t {
        uint64_t v = 0;
        if (!(in >> v) || v > (std::numeric_limits<uint32_t>::max)()) throw std::runtime_error("Invalid homestead integer");
        return static_cast<uint32_t>(v);
    };
    std::string magic;
    if (!(in >> magic) || magic != "CMHOMESTEAD1") throw std::runtime_error("Invalid homestead preview header");
    HomesteadPreview out;
    out.mapId = uint(); out.mapFileId = uint(); out.mapBaseId = uint();
    const auto n = uint();
    // A local viewer resource limit, not a statement of game placement limits.
    if (!out.mapId || !out.mapFileId || !out.mapBaseId || n > maxHomesteadPlacements)
        throw std::runtime_error("Invalid homestead map or placement count");
    out.placements.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        HomesteadPlacement p;
        p.id = uint(); p.fileId = uint(); p.baseId = uint();
        auto number = [&]() -> float {
            float v = 0;
            if (!(in >> v) || !std::isfinite(v)) throw std::runtime_error("Invalid homestead transform");
            return v;
        };
        for (auto& v : p.instance.pos) v = number();
        for (auto& v : p.instance.rot) v = number();
        p.instance.scale = number();
        auto payload = uint();
        if (!p.id || !p.fileId || !p.baseId || p.instance.scale <= 0 || payload > 1)
            throw std::runtime_error("Invalid homestead placement");
        p.payload = payload != 0;
        out.placements.push_back(p);
    }
    in >> std::ws;
    if (!in.eof()) throw std::runtime_error("Unexpected trailing homestead preview data");
    return out;
}

// Add only instances whose models actually loaded. Existing static instances and
// synthetic collision overlays retain their original model indices.
inline void append_homestead_instances(MapScene& scene, const HomesteadPreview& preview) {
    if (scene.modelFileIds.size() != scene.models.size() || scene.homesteadPreview)
        throw std::runtime_error("Invalid or already augmented map scene");
    std::unordered_map<uint32_t, int> slots;
    for (size_t i = 0; i < scene.modelFileIds.size(); ++i)
        if (scene.modelFileIds[i]) slots.try_emplace(scene.modelFileIds[i], static_cast<int>(i));
    scene.homesteadPreview = true;
    scene.homesteadDeclared = static_cast<uint32_t>(preview.placements.size());
    for (const auto& p : preview.placements) {
        if (p.payload) ++scene.homesteadPayloads;
        auto it = slots.find(p.fileId);
        if (it == slots.end()) continue;
        auto instance = p.instance;
        instance.model = it->second;
        instance.layer = kHomesteadPreviewLayer;
        scene.instances.push_back(instance);
        ++scene.homesteadLoaded;
    }
}
} // namespace castlemist::extract

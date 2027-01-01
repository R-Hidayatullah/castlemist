#pragma once

#include "topography_grid.h"
#include "castlemist/extract/map_types.h"

namespace castlemist::extract::topography {

// Store only positions and triangle indices once per file. A lower surface
// can be sampled without rereading the archive or retaining preview textures.
struct VisualModels {
    struct Vertex { float x, y, z; };
    struct Geometry {
        std::vector<MapInstance> instances;
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
    };
    std::vector<Geometry> models;
    std::vector<uint32_t> missing;
    size_t propCount = 0, zoneCount = 0;

    void load(const std::vector<uint8_t>& bytes, const std::string& archive,
              const MapTerrainSurface* ground);
    void sample(Surface& surface) const;
    nlohmann::json report() const;
};

} // namespace castlemist::extract::topography

#pragma once

#include "internal.h"

namespace castlemist::extract {

// Keep static previews, native streaming and mesh-based topography on the
// same placement list. Only zone scatter needs the terrain to supply Z.
inline void append_props(std::vector<MapFilePlacement>& placements,
                         const std::vector<model::Extractor::MapProp>& props) {
    placements.reserve(placements.size()+props.size());
    for (const auto& p : props) {
        if (!p.fileId) continue;
        auto& n = placements.emplace_back();
        n.fileId = p.fileId;
        std::copy_n(p.pos, 3, n.instance.pos);
        std::copy_n(p.rot, 3, n.instance.rot);
        n.instance.scale = p.scale;
    }
}

inline void append_zones(std::vector<MapFilePlacement>& placements,
                         const std::vector<model::Extractor::MapZoneInst>& zones,
                         const MapTerrainSurface* ground) {
    placements.reserve(placements.size()+zones.size());
    for (const auto& z : zones) {
        if (!z.fileId) continue;
        auto& n = placements.emplace_back();
        n.fileId = z.fileId;
        std::copy_n(z.pos, 3, n.instance.pos);
        std::copy_n(z.rot, 3, n.instance.rot);
        n.instance.scale = z.scale;
        n.instance.layer = 3;
        if (ground && !z.hasTransform)
            sample_terrain_height(*ground,z.pos[0],z.pos[1],n.instance.pos[2]);
    }
}

} // namespace castlemist::extract

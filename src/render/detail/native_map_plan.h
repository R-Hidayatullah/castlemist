#pragma once

#include "castlemist/extract/map_types.h"
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <vector>

namespace castlemist::gw2bgfxview::detail {

// One job per File ID, independent of how many times it is placed. Pending
// jobs in disabled layers are not loaded. Re-evaluate priority as the camera
// moves. A model shared across layers is still only loaded once.
struct NativeMapJob {
    enum class Status { Pending, Loading, Ready, Failed, Budget };
    uint32_t fileId = 0;
    std::vector<size_t> placements;
    Status status = Status::Pending;
};
struct NativeMapPlan {
    std::vector<MapFilePlacement> placements;
    std::map<uint32_t, NativeMapJob> jobs;
    std::array<bool, 5> layers{true, true, false, false, true};

    void add(const MapFilePlacement& p) {
        const auto& i = p.instance;
        if (!p.fileId || i.layer < 0 || i.layer >= int(layers.size()) ||
            !std::isfinite(i.scale) || i.scale <= 0) return;
        for (int k=0;k<3;++k)
            if (!std::isfinite(i.pos[k]) || !std::isfinite(i.rot[k])) return;
        auto& j = jobs[p.fileId]; j.fileId = p.fileId;
        j.placements.push_back(placements.size()); placements.push_back(p);
    }
    uint32_t next(const float eye[3]) const {
        uint32_t best=0; int bestStage=2;
        double bestDist=std::numeric_limits<double>::infinity();
        for (const auto& [id,j] : jobs) {
            if (j.status != NativeMapJob::Status::Pending) continue;
            int stage=2; double dist=std::numeric_limits<double>::infinity();
            for (size_t n : j.placements) {
                const auto& i=placements[n].instance;
                if (!layers[i.layer]) continue;
                const int st=i.layer==3 ? 1 : 0;
                if (st>stage) continue;
                double d=0;
                for (int k=0;k<3;++k) { double v=double(i.pos[k])-eye[k]; d+=v*v; }
                if (st<stage) {stage=st; dist=d;} else if (d<dist) dist=d;
            }
            if (stage<bestStage || (stage==bestStage && dist<bestDist)) {
                best=id; bestStage=stage; bestDist=dist;
            }
        }
        return best;
    }
};

// These are conservative preview budgets, not the game's resource limits.
// A scene that exceeds them reports skipped resources; the next iteration
// can replace that policy with residency/eviction and higher mip streaming.
inline constexpr size_t mapTextureBudget=384ull*1024*1024;
inline constexpr size_t mapGeometryBudget=192ull*1024*1024;
inline constexpr size_t mapTextureLimit=1800;
inline constexpr size_t mapProgramLimit=384;
inline constexpr size_t mapDrawLimit=6000;
inline constexpr size_t mapBufferLimit=2500;
inline constexpr int mapTextureEdge=256;

} // namespace castlemist::gw2bgfxview::detail

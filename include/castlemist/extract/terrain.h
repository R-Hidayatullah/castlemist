#pragma once

#include "castlemist/native/gw2dat.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// A copy of the archive row lets the renderer stream after the map entry or
// archive has been closed. Solid PIMG pages need no archive reads.
struct TerrainSource {
    uint32_t fileId = 0;
    MftData entry{};
    uint32_t rgba = 0;
};

struct TerrainPage {
    uint32_t slice = 0;
    float u = 0, v = 0, du = 1, dv = 1;
};

struct TerrainChunk {
    uint32_t x = 0, y = 0; // First tile in the shared grid.
    float minZ = 0, maxZ = 0;
    std::array<uint32_t, 4> colors{}, normals{};
    TerrainPage blend, modx;
    uint32_t material = 0;
    uint32_t repeats = 8;
};

struct MapTerrainSurface {
    static constexpr uint32_t tiles = 32;
    uint32_t width = 0, height = 0; // Samples, including the last shared edge.
    float x0 = 0, y0 = 0, dx = 1, dy = 1;
    float minZ = 0, maxZ = 0;
    bool hasWater = false;
    float waterZ = 0;
    std::vector<float> heights;
    std::vector<TerrainChunk> chunks;
    uint32_t pimgFileId = 0;
    std::string path;
    // Slice zero means unavailable. Nonzero values index these tables at slice-1.
    std::vector<TerrainSource> details, pages;
};

#pragma once

#include "castlemist/extract/topography.h"

namespace castlemist::extract::topography {

struct Surface {
    uint32_t width, height;
    double x0, y0, dx, dy;
    const Options& options;
    const std::vector<float>* above;
    std::vector<float> samples;

    // A second pass finds the highest hit under the previous rank at each
    // pixel. This makes separation independent of triangle submission order.
    void consider(size_t i, float h) {
        if ((options.lower && h < *options.lower) || (options.upper && h > *options.upper)) return;
        if (above && !(double((*above)[i]) - h >= options.gap)) return;
        if (!(samples[i] >= h)) samples[i] = h; // NaN marks an empty sample.
    }
};

struct CollisionStats {
    uint32_t placements = 0, sequenceFallbacks = 0;
    uint64_t triangles = 0;
};

struct Point { double x, y, h; };
void sample_triangle(Surface& grid, Point a, Point b, Point c, uint64_t& budget);

CollisionStats add_collision(const std::vector<uint8_t>& bytes, Surface& surface);

void write_product(const std::filesystem::path& path, const std::string& type,
                   const Surface& grid, double low, double high, double interval);

} // namespace castlemist::extract::topography

#pragma once

namespace castlemist::extract {

// Coordinates and apparent size in the original square chart, before
// rasterization. The interactive viewer projects these directly onto the pane.
struct ChartStar {
    static constexpr int side = 1024;
    float x, y, sigma;
};

} // namespace castlemist::extract

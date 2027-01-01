#include "topography_grid.h"
#include "castlemist/format/wic_image.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <stdexcept>

namespace castlemist::extract::topography {
namespace {

uint32_t byte(double value) {
    return uint32_t(std::clamp(value, 0., 255.) + .5);
}

uint32_t relief(double t, double shade, double ink) {
    // Elevation tints run from deep green through sand to pale summits.
    constexpr double ramp[][3] = {
        {36,87,85}, {79,133,106}, {153,178,122}, {214,201,148},
        {200,156,111}, {157,113,89}, {186,170,157}, {251,250,243}
    };
    const double p = t*(std::size(ramp)-1);
    const size_t k = std::min(size_t(p), std::size(ramp)-2);
    uint32_t color = 255;
    for (int c = 0; c < 3; ++c) {
        double tint = std::lerp(ramp[k][c], ramp[k+1][c], p-k);
        color = (color << 8) | byte(std::lerp(tint*(.52+.64*shade), 24., ink));
    }
    return color;
}

uint32_t pixel(const Surface& g, size_t i, double t, double interval,
               bool topo, bool contours, bool slope) {
    const double h = g.samples[i];
    const uint32_t x = uint32_t(i%g.width), y = uint32_t(i/g.width);
    const double l = x ? g.samples[i-1] : NAN;
    const double r = x+1 < g.width ? g.samples[i+1] : NAN;
    const double u = y ? g.samples[i-g.width] : NAN;
    const double d = y+1 < g.height ? g.samples[i+g.width] : NAN;
    auto gradient = [h](double a, double b, double spacing) {
        if (!std::isfinite(a)) return std::isfinite(b) ? (b-h)/spacing : 0.;
        return std::isfinite(b) ? (b-a)/(2*spacing) : (h-a)/spacing;
    };
    const double gx = gradient(l,r,g.dx), gy = gradient(u,d,g.dy);
    const double grade2 = gx*gx + gy*gy;
    if (slope) {
        const double angle = std::atan(std::sqrt(grade2));
        return 0xff000000 | byte(angle*510/std::numbers::pi)*0x010101;
    }
    // Unit light vector (-.5,-.5,sqrt(.5)), toward the upper left of the raster.
    const double shade = std::clamp((.5*(gx+gy) + std::sqrt(.5))/std::sqrt(1+grade2), 0., 1.);
    if (!topo && !contours) return 0xff000000 | byte(255*shade)*0x010101;

    // Mark one side of a crossing. Exclude missing neighbours so gaps don't
    // acquire phantom contour lines. Every fifth interval gets darker ink.
    auto crosses = [&](double step) {
        const double band = std::floor(h/step);
        return (std::isfinite(r) && std::floor(r/step) != band) ||
               (std::isfinite(d) && std::floor(d/step) != band);
    };
    const bool line = crosses(interval), major = line && crosses(5*interval);
    if (contours) return major ? 0xff4c3524 : line ? 0xffa88156 : 0xfffaf8ef;
    return relief(t, shade, major ? .55 : line ? .23 : 0.);
}

} // namespace

void write_product(const std::filesystem::path& path, const std::string& type,
                   const Surface& grid, double low, double high, double interval) {
    const auto& data = grid.samples;
    auto fraction = [&](double h) { return high > low ? (h-low)/(high-low) : .5; };
    if (type == "raw") {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()*sizeof(float)));
        out.close();
        if (out) return;
    } else if (type == "height") {
        std::vector<uint16_t> pixels(data.size());
        for (size_t i = 0; i < data.size(); ++i)
            if (std::isfinite(data[i])) pixels[i] = uint16_t(1.5 + fraction(data[i])*65534);
        if (wic::save_gray16_png(path.c_str(), grid.width, grid.height, std::move(pixels))) return;
    } else {
        const bool topo = type == "topo", contours = type == "contours", slope = type == "slope";
        std::vector<uint32_t> pixels(data.size());
        for (size_t i = 0; i < data.size(); ++i)
            if (std::isfinite(data[i]))
                pixels[i] = pixel(grid, i, fraction(data[i]), interval, topo, contours, slope);
        if (wic::save_bgra_png(path.c_str(), grid.width, grid.height, std::move(pixels))) return;
    }
    throw std::runtime_error("Failed writing " + type + " output. Check permissions and disk space.");
}

} // namespace castlemist::extract::topography

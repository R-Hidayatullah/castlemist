/// Direct map export. Only the packfile's geometry is needed.
#include "topography_grid.h"
#include "topography_models.h"
#include "internal.h"
#include "castlemist/core/packfile.h"

#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace castlemist::extract::topography {
namespace {
namespace fs = std::filesystem;
using nlohmann::json;

void validate(const Options& o) {
    if (o.resolution && (o.resolution < 2 || o.resolution > 8192))
        throw std::invalid_argument("Use native resolution or a long edge of 2 to 8192 pixels.");
    if (o.layers > 8 || !std::isfinite(o.gap) || o.gap <= 0)
        throw std::invalid_argument("Choose 0 to 8 layers and a positive separation.");
    if (!o.modelArchive.empty() && !o.layers)
        throw std::invalid_argument("Choose at least one surface to include model meshes.");
    if (!std::isfinite(o.interval) || o.interval < 0)
        throw std::invalid_argument("Use a positive contour interval or 0 for automatic.");
    if ((o.lower && !std::isfinite(*o.lower)) || (o.upper && !std::isfinite(*o.upper)) ||
        (o.lower && o.upper && *o.lower > *o.upper))
        throw std::invalid_argument("Invalid elevation window. Minimum must not exceed maximum.");
    if (o.types.empty()) throw std::invalid_argument("Select at least one map type.");
    for (auto it = o.types.begin(); it != o.types.end(); ++it) {
        if (std::find(std::begin(products), std::end(products), *it) == std::end(products))
            throw std::invalid_argument("Unknown topography type: " + *it);
        if (std::find(o.types.begin(), it, *it) != it)
            throw std::invalid_argument("Duplicate topography type: " + *it);
    }
}

// The fixed prefixes let a standalone MAPC work without a type registry.
// Use the same padded-block stitching as the viewer, but require real world
// bounds and reject corrupt heights before the preview can replace them by 0.
model::Extractor::MapTerrain read_terrain(const std::vector<uint8_t>& bytes) {
    core::PackfileHeader header;
    if (!core::read_header(bytes, header) ||
        !(core::is_packfile(bytes, "mapc") || core::is_packfile(bytes, "area")))
        throw std::runtime_error("Expected a decompressed mapc or area packfile.");
    const core::PackfileReader r(bytes, header.pointer_size);
    model::Extractor::MapTerrain t;
    for (const auto& chunk : core::chunks(bytes)) {
        const auto root = chunk.root;
        const std::string_view tag(chunk.name);
        if (tag == "parm" && chunk.version == 0 && chunk.payload_size() >= 16) {
            for (int i = 0; i < 4; ++i) t.rect[i] = r.f32(root+4*i);
            t.hasRect = true;
        }
        if (tag != "trn") continue;
        const size_t side = 12 + 3*r.array_ptr_size() + r.pointer_size();
        if (chunk.version < 10 || chunk.version > 15 ||
            chunk.payload_size() < (chunk.version == 15 ? side+4 : 12+r.array_ptr_size()))
            throw std::runtime_error("Unsupported or incomplete trn layout.");
        t.dimX = r.u32(root);
        t.dimY = r.u32(root+4);
        if (chunk.version == 15) t.vertsPerChunkSide = r.u32(root+side);
        size_t start = 0;
        const auto n = r.array(root+12, start);
        if (!n && !r.u32(root+12)) continue;
        if (!n || n > 16u*1024*1024 || start < root || start > chunk.end || n > (chunk.end-start)/4)
            throw std::runtime_error("Invalid trn height array.");
        t.heights.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
            t.heights[i] = r.f32(start+4*i);
            if (!(std::abs(t.heights[i]) <= 1e6f))
                throw std::runtime_error("Invalid terrain height sample.");
        }
        t.present = true;
    }
    if (!t.hasRect || !std::isfinite(t.rect[2]-t.rect[0]) || !std::isfinite(t.rect[3]-t.rect[1]) ||
        t.rect[2] <= t.rect[0] || t.rect[3] <= t.rect[1])
        throw std::runtime_error("Map has no usable parm world rectangle.");
    return t;
}

void sample_ground(const MapTerrainSurface& g, Surface& grid) {
    for (uint32_t row = 0; row < grid.height; ++row) {
        // Output rows increase in world Y, opposite the TRN sample rows.
        const double y = double(grid.height-1-row)*(g.height-1)/(grid.height-1);
        const uint32_t j = uint32_t(y);
        for (uint32_t col = 0; col < grid.width; ++col) {
            const double x = double(col)*(g.width-1)/(grid.width-1);
            const uint32_t i = uint32_t(x);
            auto line = [&](uint32_t r) {
                const float* p = g.heights.data()+size_t(r)*g.width;
                return std::lerp(p[i], p[std::min(i+1,g.width-1)], float(x-i));
            };
            const float z = std::lerp(line(j), line(std::min(j+1,g.height-1)), float(y-j));
            grid.consider(size_t(row)*grid.width+col, -z);
        }
    }
}

double auto_interval(double range) {
    if (range <= 0) return 1;
    const double target = range/24;
    const double unit = std::pow(10., std::floor(std::log10(target)));
    for (double step : {1., 2., 5.}) if (step*unit >= target) return step*unit;
    return 10*unit;
}

} // namespace

json export_map(const std::vector<uint8_t>& bytes, const Options& o, const fs::path& directory) {
    validate(o);
    if (directory.empty() || fs::exists(directory))
        throw std::runtime_error("Choose a new output folder. Existing files are kept intact.");
    auto t = read_terrain(bytes);
    const auto ground = build_terrain_grid(t);
    if (t.present && (!ground || ground->width-1 != t.dimX || ground->height-1 != t.dimY))
        throw std::runtime_error("Unsupported terrain grid. Check tile dimensions and sample count.");
    if (!ground && (!o.layers || !o.resolution))
        throw std::runtime_error("No terrain grid. Choose placed surfaces with an explicit resolution.");
    const double spanX = double(t.rect[2])-t.rect[0], spanY = double(t.rect[3])-t.rect[1];
    auto scaled = [&](double length) {
        return uint32_t(std::max(2., std::round(o.resolution*length/std::max(spanX,spanY))));
    };
    const auto width = o.resolution ? scaled(spanX) : ground->width;
    const auto height = o.resolution ? scaled(spanY) : ground->height;
    const auto ranks = std::max(1u, o.layers);
    const size_t size = size_t(width)*height;
    if (size*ranks > 128u*1024*1024)
        throw std::runtime_error("Over 128 Mi samples. Reduce the resolution or layer count.");

    const double dx = spanX/(width-1), dy = spanY/(height-1);
    VisualModels models;
    if (!o.modelArchive.empty()) models.load(bytes, o.modelArchive, ground.get());
    std::vector<Surface> layers;
    layers.reserve(ranks);
    CollisionStats stats;
    double low = std::numeric_limits<double>::infinity(), high = -low;
    json records = json::array();
    for (uint32_t rank = 0; rank < ranks; ++rank) {
        Surface surface{width, height, t.rect[0], t.rect[1], dx, dy, o,
                        rank ? &layers.back().samples : nullptr,
                        std::vector<float>(size, std::numeric_limits<float>::quiet_NaN())};
        if (ground) sample_ground(*ground, surface);
        if (o.layers) stats = add_collision(bytes, surface);
        if (!o.modelArchive.empty()) models.sample(surface);
        size_t count = 0;
        for (double h : surface.samples) {
            if (!std::isfinite(h)) continue;
            low = std::min(low,h);
            high = std::max(high,h);
            ++count;
        }
        if (!count) break;
        records.push_back({{"name", o.layers ? "surface-"+std::to_string(rank+1) : "terrain"},
                           {"validSamples", count}, {"files", json::object()}});
        layers.push_back(std::move(surface));
        if (!stats.triangles && o.modelArchive.empty()) break;
    }
    if (layers.empty()) throw std::runtime_error("No surfaces in the selected elevation window.");
    const double interval = o.interval ? o.interval : auto_interval(high-low);
    json manifest = {
        {"width", width}, {"height", height}, {"worldRect", t.rect},
        {"spacing", {dx,dy}}, {"origin", {t.rect[0], t.rect[1]}},
        {"axes", "columns +X, rows +Y, endpoints included, elevation = -world Z"},
        {"minElevation", low}, {"maxElevation", high}, {"contourInterval", interval},
        {"heightEncoding", "Gray16. 0 missing, elevation = minElevation + (value - 1) * (maxElevation - minElevation) / 65534"},
        {"raw", "little-endian float32 elevation, row-major, NaN missing"},
        {"slope", "grayscale 0..255 = 0..90 degrees"},
        {"terrain", ground != nullptr}, {"nativeTiles", {t.dimX,t.dimY}},
        {"requestedSurfaces", o.layers},
        {"sampling", o.layers ? "terrain and upward collision, highest first per pixel"
                              : "bilinear terrain only"}
    };
    if (o.baseId) manifest["baseId"] = o.baseId;
    if (o.lower) manifest["lower"] = *o.lower;
    if (o.upper) manifest["upper"] = *o.upper;
    if (o.layers) {
        manifest["minimumGap"] = o.gap;
        manifest["collision"] = {{"placements",stats.placements}, {"triangles",stats.triangles},
                                 {"sequenceFallbacks",stats.sequenceFallbacks}};
        if (!o.modelArchive.empty()) {
            manifest["sampling"] = "terrain, collision and visual meshes, highest first per pixel";
            manifest["models"] = models.report();
            if (!models.missing.empty())
                manifest["warning"] = std::to_string(models.missing.size()) +
                    " model files had no usable geometry. See topography.json.";
        } else if (!stats.triangles) manifest["warning"] = "No placed collision triangles. Terrain only.";
    }

    if (!fs::create_directories(directory))
        throw std::runtime_error("Could not create a new output folder.");
    std::vector<fs::path> outputs;
    try {
        for (size_t i = 0; i < layers.size(); ++i) {
            for (const auto& type : o.types) {
                const auto name = records[i]["name"].get<std::string>() + "-" + type +
                                  (type == "raw" ? ".f32" : ".png");
                outputs.push_back(directory/name);
                write_product(outputs.back(), type, layers[i], low, high, interval);
                records[i]["files"][type] = name;
            }
        }
        manifest["layers"] = std::move(records);
        outputs.push_back(directory/"topography.json");
        std::ofstream file(outputs.back());
        file << manifest.dump(2) << '\n';
        file.close();
        if (!file) throw std::runtime_error("Could not write topography.json.");
    } catch (...) {
        std::error_code ignored;
        for (const auto& path : outputs) fs::remove(path, ignored);
        fs::remove(directory, ignored);
        throw;
    }
    return manifest;
}

} // namespace castlemist::extract::topography

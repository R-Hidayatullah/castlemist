#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace castlemist::extract::topography {

inline constexpr const char* products[] = {"height", "topo", "contours", "hillshade", "slope", "raw"};

struct Options {
    uint32_t resolution = 0; // Native samples, or pixels on the longer world axis.
    uint32_t layers = 0;     // 0 terrain only, 1..8 terrain plus placed collision, highest first.
    float gap = 64;          // Minimum vertical separation between successive surfaces.
    float interval = 0;      // Automatic contour interval, or a positive world distance.
    std::optional<float> lower, upper; // Inclusive elevation window, elevation = -world Z.
    std::vector<std::string> types = {"height", "topo", "raw"};
    uint32_t baseId = 0;     // Optional source identifier for the manifest.
    std::string modelArchive; // Optional Gw2.dat for texture-free prop and foliage meshes.
};

/// Export a decompressed mapc/area directly to a new directory. Returns the
/// manifest, throws on invalid geometry, unsupported options or output errors.
nlohmann::json export_map(const std::vector<uint8_t>& bytes, const Options& options,
                          const std::filesystem::path& directory);

} // namespace castlemist::extract::topography

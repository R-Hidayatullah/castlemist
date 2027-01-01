#pragma once

#include "castlemist/extract/pimg.h"
#include <array>
#include <string_view>

namespace castlemist::extract {

// Continent coordinates per PIMG pixel. Zero for terrain weights, local
// interiors and any other image without a known world-space registration.
unsigned tyria_units(std::span<const uint32_t> file_ids, const PimgView& view);
inline constexpr unsigned tyria_width = 81920, tyria_height = 114688;
bool tyria_detail(std::span<const uint32_t> file_ids, const PimgView& view);

enum class MapKind { Region, Map, Sector, Waypoint, Heart, Landmark, Vista, Hero, Mastery, Unlock, Adventure };
enum class MapLayer { Names, Waypoints, Hearts, Interests, Challenges, Coverage, Borders, Count };
inline constexpr std::array map_layers = {"Area names", "Waypoints", "Hearts", "Points of interest & vistas",
                                          "Challenges & adventures", "Heart coverage", "Sector borders"};
constexpr unsigned layer_bit(MapLayer layer) { return 1u << unsigned(layer); }
inline constexpr unsigned default_layers = layer_bit(MapLayer::Borders) - 1;

struct MapStyle {
    const char *kind, *label;
    MapLayer layer;
    unsigned symbol, color;
    float minimum, maximum; // screen pixels per continent unit
};
// Both viewers use the same zoom bands and screen-sized symbols.
inline constexpr MapStyle map_styles[] = {
    {"region", "Region", MapLayer::Names, 0, 0xffefbc, 0, .033f},
    {"map", "Map", MapLayer::Names, 0, 0xfff4d4, .033f, .15f},
    {"sector", "Area", MapLayer::Names, 0, 0xfff8e9, .15f, 10000},
    {"waypoint", "Waypoint", MapLayer::Waypoints, 0x25c8, 0x66ebff, .045f, 10000},
    {"heart", "Renown heart", MapLayer::Hearts, 0x2665, 0xffcb45, .07f, 10000},
    {"landmark", "Point of interest", MapLayer::Interests, 0x25a0, 0xffab60, .12f, 10000},
    {"vista", "Vista", MapLayer::Interests, 0x25b2, 0xff696b, .10f, 10000},
    {"hero", "Hero challenge", MapLayer::Challenges, 0x2726, 0xffed76, .10f, 10000},
    {"mastery", "Mastery insight", MapLayer::Challenges, 0x2605, 0xaef795, .10f, 10000},
    {"unlock", "Unlock", MapLayer::Interests, 0x25cf, 0xc6b3ff, .10f, 10000},
    {"adventure", "Adventure", MapLayer::Challenges, 0x2691, 0xffad74, .10f, 10000},
};

struct MapPoint { float x, y; };
struct MapMark {
    MapKind kind{};
    MapPoint coord{};
    std::string name;
    unsigned level = 0;
    std::vector<MapPoint> bounds; // NW/SE for maps, polygon vertices for hearts and sectors
    const MapStyle& style() const { return map_styles[unsigned(kind)]; }
};

std::vector<MapMark> parse_map_overlay(std::string_view text);
const std::vector<MapMark>& map_overlay();

// The detail atlas contains two placements of older zones. Use one
// continent-sized background, then only the current map footprints.
using MapClip = std::array<float, 4>; // left, top, right, bottom in local tile UV
struct TyriaLayout {
    size_t background_count = 0;
    unsigned background_span = 1; // in detail cells
    std::vector<std::vector<MapClip>> clips; // one list per detail page
};
TyriaLayout compose_tyria(PimgView& detail, unsigned units, const PimgView& background,
                           std::span<const MapMark> marks);
TyriaLayout prepare_tyria(Gw2Dat& dat, std::span<const uint32_t> ids, PimgView& view);

} // namespace castlemist::extract

#pragma once

#include "castlemist/extract/pimg.h"
#include <array>
#include <optional>
#include <string_view>

namespace castlemist::extract {

enum class World { Tyria = 1, Mists = 2 };
struct WorldSize { unsigned width, height; };
constexpr WorldSize world_size(World world) {
    return world == World::Mists ? WorldSize{16384, 16384} : WorldSize{81920, 114688};
}

enum class MapKind { Region, Map, Sector, Waypoint, Heart, Landmark, Vista, Hero, Mastery, Unlock, Adventure, Objective };
enum class MapLayer { Names, Waypoints, Hearts, Interests, Challenges, Objectives, Coverage, Borders, Count };
inline constexpr std::array map_layers = {"Area names", "Waypoints", "Hearts", "Points of interest & vistas",
                                          "Challenges & adventures", "WvW objectives", "All heart areas", "Sector borders"};
constexpr unsigned layer_bit(MapLayer layer) { return 1u << unsigned(layer); }
inline constexpr unsigned default_layers = layer_bit(MapLayer::Coverage) - 1;

struct MapStyle {
    const char *kind, *label;
    MapLayer layer;
    unsigned symbol, color;
    float minimum, maximum; // screen pixels per continent unit
    unsigned file = 0, pixels = 32;
};
// Both viewers use the same zoom bands and screen-sized symbols.
inline constexpr MapStyle map_styles[] = {
    {"region", "Region", MapLayer::Names, 0, 0xffefbc, 0, .033f},
    {"map", "Map", MapLayer::Names, 0, 0xffe6a2, .033f, .17f},
    {"sector", "Area", MapLayer::Names, 0, 0xfff8e9, .50f, 10000},
    {"waypoint", "Waypoint", MapLayer::Waypoints, 0x25c8, 0x66ebff, .17f, 10000, 157353},
    {"heart", "Renown heart", MapLayer::Hearts, 0x2665, 0xffcb45, .17f, 10000, 102439},
    {"landmark", "Point of interest", MapLayer::Interests, 0x25a0, 0xffab60, .23f, 10000, 97461},
    {"vista", "Vista", MapLayer::Interests, 0x25b2, 0xff696b, .22f, 10000, 358415},
    {"hero", "Hero challenge", MapLayer::Challenges, 0x2726, 0xffed76, .22f, 10000, 156626},
    {"mastery", "Mastery insight", MapLayer::Challenges, 0x2605, 0xffe6a2, .22f, 10000},
    {"unlock", "Entrance", MapLayer::Interests, 0x25cf, 0xc6b3ff, .22f, 10000, 102478},
    {"adventure", "Adventure", MapLayer::Challenges, 0x2691, 0xffad74, .22f, 10000, 961368},
    {"objective", "WvW objective", MapLayer::Objectives, 0x25c6, 0xffefbc, .10f, 10000},
};

struct MapPoint { float x, y; };
struct MapMark {
    MapKind kind{};
    MapPoint coord{};
    std::string name;
    unsigned level = 0, max_level = 0, icon = 0;
    std::vector<MapPoint> bounds; // NW/SE for maps, polygon vertices for hearts and sectors
    unsigned map_id = 0, point_id = 0;
    unsigned icon_file() const { return icon ? icon : style().file; }
    const MapStyle& style() const { return map_styles[unsigned(kind)]; }
};

std::vector<MapMark> parse_map_overlay(std::string_view text, World world = World::Tyria);
void prepare_map_preview(Gw2Dat& dat, PimgView& view);
void clip_detail(PimgView& view, unsigned units, std::span<const MapMark> marks);

// The detail atlas contains two placements of older zones. Use one
// continent-sized background, then only the current map footprints.
struct WorldLayout {
    unsigned units = 1; // continent units per pixel
    float minimum = 0; // screen pixels per continent unit
    size_t background_count = 0;
    unsigned background_span = 1; // in detail cells
    std::vector<std::vector<MapClip>> clips; // one list per detail page
};
WorldLayout compose_world(World world, PimgView& detail, unsigned units, const PimgView& background,
                           std::span<const MapMark> marks, WorldSize size = {});
struct MapArea {
    unsigned id = 0;
    std::string name, group;
    int default_floor = 1;
    std::vector<int> floors;
};
struct MapSelection {
    unsigned map = 0;
    std::optional<int> floor;
    bool operator==(const MapSelection&) const = default;
};
struct WorldMap {
    World world = World::Tyria;
    WorldSize size{};
    MapSelection selection;
    int floor = 1;
    std::vector<int> floors;
    std::vector<MapArea> areas;
    std::vector<MapMark> marks;
    PimgImage image;
    std::vector<WorldLayout> levels; // same order as image.views
    std::map<unsigned, PimgPixels> icons;
    size_t level(double scale) const;
};
std::string floor_label(World world, int floor);
WorldMap load_world(Gw2Dat& dat, World world, MapSelection selection = {});

} // namespace castlemist::extract

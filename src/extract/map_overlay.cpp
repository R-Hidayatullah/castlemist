#include "castlemist/extract/map_overlay.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <windows.h>

namespace castlemist::extract {

unsigned tyria_units(std::span<const uint32_t> ids, const PimgView& v) {
    if (v.layer || v.tileW != 512 || v.tileH != 512 || v.pages.empty() || v.pages.front().raw) return 0;
    // The explored layers are sparse. Their outermost occupied cell does
    // not describe the size of the continent. Use the original file aliases.
    for (auto id : ids) {
        switch (id) {
        case 96106: case 100139: case 100261: case 100271: return 1;
        case 97460: case 94310: case 100083: case 100169: case 100270: return 2;
        case 96435: case 93767: case 100071: case 100154: case 100269: return 4;
        case 96178: case 93586: case 100062: case 100147: case 100268: return 8;
        case 96113: case 93526: case 100054: case 100142: case 100267: return 32;
        }
    }
    return 0;
}

std::vector<MapMark> parse_map_overlay(std::string_view text) {
    using nlohmann::json;
    std::vector<MapMark> marks;
    if (text.empty() || text.size() > 8u << 20) return {};
    try {
        const auto data = json::parse(text);
        const auto& rows = data.at("marks");
        if (data.at("size") != json::array({81920, 114688}) || !rows.is_array() || rows.size() > 30000)
            return {};
        auto point = [](const json& value) {
            MapPoint p{value.at(0).get<float>(), value.at(1).get<float>()};
            if (!(p.x >= 0 && p.y >= 0 && p.x <= 81920 && p.y <= 114688))
                throw std::out_of_range("Invalid continent coordinate");
            return p;
        };
        for (const auto& row : rows) {
            const auto& key = row.at("kind");
            auto style = std::find_if(std::begin(map_styles), std::end(map_styles),
                                      [&](auto& s) { return s.kind == key; });
            if (style == std::end(map_styles)) continue;
            MapMark mark;
            mark.kind = MapKind(style - map_styles);
            mark.coord = point(row.at("coord"));
            mark.name = row.value("name", "");
            mark.level = row.value("level", 0u);
            if (mark.name.size() > 1024) return {};
            if (row.contains("bounds")) {
                const auto& bounds = row.at("bounds");
                if (!bounds.is_array() || bounds.size() > 4096) return {};
                for (const auto& p : bounds) mark.bounds.push_back(point(p));
                // Some published task rings (including Farmer Eda's) only
                // contain A, B, A. Closing them draws a line across the map.
                if (mark.kind == MapKind::Heart || mark.kind == MapKind::Sector) {
                    auto& ring = mark.bounds;
                    if (ring.size() > 1 && ring.front().x == ring.back().x && ring.front().y == ring.back().y)
                        ring.pop_back();
                    if (ring.size() < 3) ring.clear();
                }
                if (mark.kind == MapKind::Map && (mark.bounds.size() != 2 ||
                    mark.bounds[0].x >= mark.bounds[1].x || mark.bounds[0].y >= mark.bounds[1].y))
                    mark.bounds.clear();
            }
            marks.push_back(std::move(mark));
        }
    } catch (const std::exception&) { return {}; }
    return marks;
}

const std::vector<MapMark>& map_overlay() {
    static const auto marks = [] {
        namespace fs = std::filesystem;
        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr, path, std::size(path));
        auto dir = fs::path(path).parent_path();
        const fs::path relative = "dumps/gw2_data/map_overlays.json";
        for (const auto& file : {dir / "map_overlays.json", dir / relative,
                                 dir / "../../.." / relative, relative}) {
            std::ifstream input(file, std::ios::binary | std::ios::ate);
            if (!input || input.tellg() <= 0 || input.tellg() > (8 << 20)) continue;
            std::string text(size_t(input.tellg()), '\0');
            if (input.seekg(0).read(text.data(), text.size())) {
                auto parsed = parse_map_overlay(text);
                if (!parsed.empty()) return parsed;
            }
        }
        // A portable build can include the local public snapshot.
        if (auto info = FindResourceW(nullptr, L"MAP_OVERLAYS", RT_RCDATA)) {
            auto bytes = static_cast<const char*>(LockResource(LoadResource(nullptr, info)));
            if (bytes) return parse_map_overlay({bytes, SizeofResource(nullptr, info)});
        }
        return std::vector<MapMark>{};
    }();
    return marks;
}

} // namespace castlemist::extract

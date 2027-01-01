#include "castlemist/extract/map_overlay.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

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

bool tyria_detail(std::span<const uint32_t> ids, const PimgView& v) {
    for (auto id : ids)
        if (id == 97460 || id == 96435 || id == 96178 || id == 96113) return false;
    return tyria_units(ids, v) != 0;
}

TyriaLayout compose_tyria(PimgView& detail, unsigned units, const PimgView& background,
                           std::span<const MapMark> marks) {
    if (!units || units > 32 || detail.tileW != 512 || detail.tileH != 512 ||
        background.pages.empty() || background.tileW != 512 || background.tileH != 512 ||
        background.minX || background.minY || !background.width() || !background.height()) return {};
    const unsigned edge = 512 * units;
    const unsigned span = tyria_width / background.width() / units;
    if (!span || background.width() * span * units != tyria_width ||
        background.height() * span * units != tyria_height ||
        background.pages.size() != size_t(background.maxX + 1) * (background.maxY + 1)) return {};

    TyriaLayout layout;
    layout.background_span = span;
    layout.background_count = background.pages.size();
    auto pages = background.pages;
    for (auto& page : pages) {
        page.x *= span;
        page.y *= span;
    }
    // Clip at map edges, not just page edges. Several legacy and current
    // zones occupy different parts of the same 512-pixel page.
    std::vector<MapClip> areas;
    for (const auto& mark : marks) {
        if (mark.kind != MapKind::Map || mark.bounds.size() != 2) continue;
        auto a = mark.bounds[0], b = mark.bounds[1];
        areas.push_back({a.x/edge, a.y/edge, b.x/edge, b.y/edge});
    }
    if (areas.empty()) return {};
    for (const auto& page : detail.pages) {
        if (page.x >= tyria_width/edge || page.y >= tyria_height/edge ||
            page.is_solid() || !page.fileId) continue;
        std::vector<MapClip> clips;
        for (const auto& area : areas) {
            float left = std::max(0.f, area[0] - page.x), top = std::max(0.f, area[1] - page.y);
            float right = std::min(1.f, area[2] - page.x), bottom = std::min(1.f, area[3] - page.y);
            if (left < right && top < bottom) clips.push_back({left, top, right, bottom});
        }
        if (clips.empty()) continue;
        pages.push_back(page);
        layout.clips.push_back(std::move(clips));
    }
    detail.pages = std::move(pages);
    detail.minX = detail.minY = 0;
    detail.maxX = tyria_width/edge - 1;
    detail.maxY = tyria_height/edge - 1;
    detail.label = "Tyria world map";
    return layout;
}

TyriaLayout prepare_tyria(Gw2Dat& dat, std::span<const uint32_t> ids, PimgView& view) {
    if (!tyria_detail(ids, view) || map_overlay().empty()) return {};
    const auto units = tyria_units(ids, view);
    // The 20 x 28 painted atlas is inexpensive at fit and covers all gaps
    // between maps. The smallest detail layer has its own 5 x 7 companion.
    const auto base = get_by_base_id(dat, units == 32 ? 96113 : 96178);
    if (!base || base > dat.mft_data_list.size()) return {};
    const auto& entry = dat.mft_data_list[base - 1];
    constexpr size_t limit = 1u << 20;
    if (entry.size > limit) return {};
    try {
        auto bytes = read_entry_bytes(dat.file_info.file_path, entry);
        auto data = cmp::decode_archive_payload_with_policy(bytes, entry.extra_bytes(), limit);
        PimgImage background;
        if (parse_pimg(data, background))
            return compose_tyria(view, units, background.views.front(), map_overlay());
    } catch (const std::exception&) {
        // The source atlas is still inspectable in a partial archive.
    }
    return {};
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

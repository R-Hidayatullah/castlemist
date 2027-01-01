#include "castlemist/extract/map_overlay.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <windows.h>

namespace castlemist::extract {

WorldLayout compose_world(World world, PimgView& detail, unsigned units, const PimgView& background,
                           std::span<const MapMark> marks) {
    if (!units || units > 32 || detail.tileW != 512 || detail.tileH != 512 ||
        background.pages.empty() || background.tileW != 512 || background.tileH != 512 ||
        background.minX || background.minY || !background.width() || !background.height()) return {};
    const auto [width, height] = world_size(world);
    const unsigned edge = 512 * units;
    const unsigned span = width / background.width() / units;
    if (!span || background.width() * span * units != width ||
        background.height() * span * units != height ||
        background.pages.size() != size_t(background.maxX + 1) * (background.maxY + 1)) return {};

    WorldLayout layout;
    layout.units = units;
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
    // With no snapshot we can still render the unambiguous painted background.
    if (areas.empty() && !detail.pages.empty()) return {};
    for (const auto& page : detail.pages) {
        if (page.x >= width/edge || page.y >= height/edge ||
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
    detail.maxX = width/edge - 1;
    detail.maxY = height/edge - 1;
    detail.label = world == World::Tyria ? "Tyria" : "The Mists";
    return layout;
}

static PimgView read_view(Gw2Dat& dat, unsigned file) {
    const auto base = get_by_base_id(dat, file);
    if (!base || base > dat.mft_data_list.size()) return {};
    const auto& entry = dat.mft_data_list[base - 1];
    constexpr size_t limit = 1u << 20;
    if (entry.size > limit) return {};
    try {
        auto bytes = read_entry_bytes(dat.file_info.file_path, entry);
        if (cmp::inspect_archive_payload(bytes, entry.extra_bytes()).decoded_size > limit) return {};
        auto data = cmp::decode_archive_payload_with_policy(bytes, entry.extra_bytes(), limit);
        PimgImage image;
        if (parse_pimg(data, image) && image.views.front().tileW == 512 &&
            image.views.front().tileH == 512) return std::move(image.views.front());
    } catch (const std::exception&) {} // Partial archive. Try the next available level.
    return {};
}

size_t WorldMap::level(double scale) const {
    size_t i = 0;
    while (i + 1 < levels.size() && scale >= levels[i + 1].minimum) ++i;
    return i;
}

WorldMap load_world(Gw2Dat& dat, World world) {
    WorldMap result;
    result.world = world;
    const auto& marks = map_overlay(world);
    // These are distinct paintings. In particular, Queensdale switches
    // from the overview painting to top-down terrain at the last step.
    struct Source { float minimum; unsigned units, background, detail; };
    static constexpr Source tyria[] = {
        {0, 8, 96178, 93586}, {.13f, 4, 96435, 93767},
        {.26f, 2, 97460, 94310}, {.50f, 1, 97460, 96106}
    };
    static constexpr Source mists[] = {
        {0, 8, 101892, 101318}, {.13f, 4, 101949, 101367},
        {.26f, 2, 102158, 101499}, {.50f, 1, 102158, 101870}
    };
    const auto& sources = world == World::Mists ? mists : tyria;
    PimgView background;
    unsigned previous = 0;
    for (const auto& source : sources) {
        if (previous != source.background) {
            background = read_view(dat, source.background);
            previous = source.background;
        }
        if (background.pages.empty()) continue;
        auto view = marks.empty() ? PimgView{} : read_view(dat, source.detail);
        if (view.pages.empty()) {
            if (!result.levels.empty()) continue;
            view.tileW = view.tileH = 512;
        }
        auto layout = compose_world(world, view, source.units, background, marks);
        if (!layout.background_count) continue;
        layout.minimum = result.levels.empty() ? 0 : source.minimum;
        result.image.views.push_back(std::move(view));
        result.levels.push_back(std::move(layout));
    }
    if (result.levels.empty()) return result;
    for (const auto& m : marks) {
        const auto file = m.icon_file();
        if (!file || result.icons.contains(file) || result.icons.size() >= 96) continue;
        auto& icon = result.icons[file];
        const auto base = get_by_base_id(dat, file);
        if (!base || base > dat.mft_data_list.size()) continue;
        const auto& entry = dat.mft_data_list[base - 1];
        if (entry.size > 256 * 1024) continue;
        try { icon = decode_pimg_page(dat.file_info.file_path, entry, 64); }
        catch (const std::exception&) {} // Render the fallback glyph.
    }
    return result;
}

std::vector<MapMark> parse_map_overlay(std::string_view text, World world) {
    using nlohmann::json;
    std::vector<MapMark> marks;
    if (text.empty() || text.size() > 8u << 20) return {};
    try {
        const auto root = json::parse(text);
        const auto& data = world == World::Mists ? root.at("mists") : root;
        const auto [width, height] = world_size(world);
        const auto& rows = data.at("marks");
        if (data.at("size") != json::array({width, height}) || !rows.is_array() || rows.size() > 30000)
            return {};
        auto point = [&](const json& value) {
            MapPoint p{value.at(0).get<float>(), value.at(1).get<float>()};
            if (!(p.x >= 0 && p.y >= 0 && p.x <= width && p.y <= height))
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
            mark.max_level = row.value("maxLevel", 0u);
            mark.icon = row.value("icon", 0u);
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

const std::vector<MapMark>& map_overlay(World world) {
    auto load = [](World world) {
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
                auto parsed = parse_map_overlay(text, world);
                if (!parsed.empty()) return parsed;
            }
        }
        // A portable build can include the local public snapshot.
        if (auto info = FindResourceW(nullptr, L"MAP_OVERLAYS", RT_RCDATA)) {
            auto bytes = static_cast<const char*>(LockResource(LoadResource(nullptr, info)));
            if (bytes) return parse_map_overlay({bytes, SizeofResource(nullptr, info)}, world);
        }
        return std::vector<MapMark>{};
    };
    if (world == World::Mists) {
        static const auto mists = load(World::Mists);
        return mists;
    }
    static const auto tyria = load(World::Tyria);
    return tyria;
}

} // namespace castlemist::extract

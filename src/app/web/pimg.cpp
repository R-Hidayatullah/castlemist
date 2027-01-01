#include "browser.h"
#include "castlemist/extract/map_blend.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <charconv>
#include <nlohmann/json.hpp>

namespace castlemist::web {
namespace {
using nlohmann::json;

json overlay(const extract::WorldMap& world) {
    json styles = json::array(), marks = json::array();
    for (const auto& style : extract::map_styles) {
        styles.push_back({{"kind", style.kind}, {"label", style.label}, {"layer", style.layer},
                          {"symbol", style.symbol}, {"pixels", style.pixels}, {"color", style.color},
                          {"min", style.minimum}, {"max", style.maximum}});
    }
    for (const auto& mark : world.marks) {
        json bounds = json::array();
        for (auto p : mark.bounds) bounds.push_back({p.x, p.y});
        marks.push_back({{"kind", mark.kind}, {"map",mark.map_id}, {"name", mark.name}, {"level", mark.level},
                         {"icon", mark.icon_file()}, {"maxLevel", mark.max_level}, {"x", mark.coord.x}, {"y", mark.coord.y}, {"bounds", std::move(bounds)}});
    }
    json areas = json::array(), floors = json::array();
    for (const auto& area : world.areas)
        areas.push_back({{"id",area.id},{"name",area.name},{"group",area.group}});
    for (auto n : world.floors)
        floors.push_back({{"number",n},{"name",extract::floor_label(world.world,n)}});
    return {{"layers", extract::map_layers}, {"defaults", extract::default_layers},
            {"areas",std::move(areas)}, {"floors",std::move(floors)}, {"floor",world.floor},
            {"objectives", extract::MapLayer::Objectives}, {"hearts", extract::MapLayer::Hearts},
            {"coverage", extract::MapLayer::Coverage}, {"borders", extract::MapLayer::Borders},
            {"styles", std::move(styles)}, {"marks", std::move(marks)}};
}

bool index_value(std::string_view value, uint32_t& index) {
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, index);
    return result.ec == std::errc{} && result.ptr == end;
}
} // namespace

Response Browser::pimg(uint32_t id, bool tiles, Query& query, extract::WorldMap* world) {
    const auto& source = dat.file_info.file_path;
    if (!world && id != atlas_id) {
        const auto& entry = dat.mft_data_list.at(id - 1);
        constexpr size_t limit = 32u << 20;
        if (entry.size > limit) return Response::error(413, "PIMG table exceeds 32 MiB");
        auto bytes = read_entry_bytes(source, entry);
        if (cmp::inspect_archive_payload(bytes, entry.extra_bytes()).decoded_size > limit)
            return Response::error(413, "PIMG table exceeds 32 MiB");
        auto data = cmp::decode_archive_payload_with_policy(bytes, entry.extra_bytes(), limit);
        if (data.size() < 12 || std::memcmp(data.data() + 8, "PIMG", 4))
            return Response::error(415, "Expected a PIMG packfile");
        extract::PimgImage image;
        if (!extract::parse_pimg(data, image)) return Response::error(422, "Invalid PIMG page table");
        for (auto& view : image.views) {
            view.source_base = id;
            extract::prepare_map_preview(dat,view);
        }
        atlas = std::move(image);
        atlas_id = id;
    }
    const auto& image = world ? world->image : atlas;
    if (!tiles) {
        json views = json::array();
        size_t total = 0;
        for (const auto& v : image.views) {
            total += v.pages.size();
            if (total > 100000) return Response::error(413, "PIMG exceeds 100,000 pages");
            const auto units = world ? world->levels[views.size()].units : 0;
            // Cell coordinates are relative to the cropped image. Preserve
            // the absolute pixel origin separately for continent projections.
            auto pages = json::array();
            for (const auto& p : v.pages) {
                json page = {p.x - v.minX, p.y - v.minY};
                if (p.is_solid()) page.push_back(p.rgba);
                pages.push_back(std::move(page));
            }
            views.push_back({{"name", v.label}, {"w", v.width()}, {"h", v.height()},
                             {"tw", v.tileW}, {"th", v.tileH}, {"units", units},
                             {"ox", uint64_t(v.minX) * v.tileW}, {"oy", uint64_t(v.minY) * v.tileH},
                             {"pages", std::move(pages)}});
            if (!v.clips.empty()) views.back()["clips"] = v.clips;
            if (world) {
                const auto& layout = world->levels[views.size()-1];
                auto& map = views.back();
                map["minimum"] = layout.minimum;
                map["backgroundCount"] = layout.background_count;
                map["backgroundSpan"] = layout.background_span;
                map["clips"] = layout.clips;
                map["detailScale"] = extract::map_styles[unsigned(extract::MapKind::Map)].minimum;
            }
        }
        json info = {{"views", std::move(views)}};
        if (world) info["overlay"] = overlay(*world);
        return Response::text("application/json", info.dump());
    }

    uint32_t layer, edge;
    if (!index_value(query["view"], layer) || layer >= image.views.size() ||
        !index_value(query["size"], edge) || !edge || edge > 1024)
        return Response::error(400, "Invalid view or tile size");
    const auto& view = image.views[layer];
    std::vector<uint32_t> indices;
    std::string_view list = query["pages"];
    for (;;) {
        const auto comma = list.find(',');
        uint32_t index;
        if (!index_value(list.substr(0, comma), index) || index >= view.pages.size() ||
            indices.size() >= 48 || (indices.size() + 1) * edge * edge > 4u * 1024 * 1024)
            return Response::error(400, "Invalid page index or tile batch size");
        indices.push_back(index);
        if (comma == list.npos) break;
        list.remove_prefix(comma + 1);
    }
    // Repeated little-endian width, height, RGBA. A failed tile has two
    // zero dimensions so the other cells in this batch can still be shown.
    std::vector<uint8_t> pixels;
    for (auto i : indices) {
        const auto& page = view.pages[i];
        extract::PimgPixels tile;
        if (!page.is_solid() && page.fileId) {
            auto base = get_by_base_id(dat, page.fileId);
            if (base && base <= dat.mft_data_list.size()) {
                try {
                    tile = extract::decode_pimg_page(source, dat.mft_data_list[base - 1], edge);
                } catch (const std::exception&) {}
            }
        }
        if (world && i >= world->levels[layer].background_count)
            extract::blend_map_edge(tile, page, world->levels[layer].units, world->marks);
        auto offset = pixels.size();
        pixels.resize(offset + 8);
        std::memcpy(pixels.data() + offset, &tile.width, 4);
        std::memcpy(pixels.data() + offset + 4, &tile.height, 4);
        pixels.insert(pixels.end(), tile.rgba.begin(), tile.rgba.end());
    }
    return {"application/octet-stream", std::move(pixels)};
}
} // namespace castlemist::web

#include "castlemist/extract/map_overlay.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <nlohmann/json.hpp>
#include <windows.h>

namespace castlemist::extract {

static PimgView read_view(Gw2Dat& dat, unsigned file);

// Decode each pack once per archive revision. Keep only the relationships
// needed by the atlas, never the hundreds of MB of decompressed content.
static std::shared_ptr<const core::MapCatalog> catalog_for(Gw2Dat& dat) {
    static std::mutex mutex;
    static std::string path;
    static std::vector<uint32_t> revision;
    static std::shared_ptr<const core::MapCatalog> cached;
    std::lock_guard lock(mutex);
    std::vector<uint32_t> crcs;
    for (unsigned i=0; i<32; ++i) {
        const auto base = get_by_base_id(dat,core::content_root_file_id+i);
        crcs.push_back(base && base<=dat.mft_data_list.size() ? dat.mft_data_list[base-1].crc : 0);
    }
    if (!cached || path!=dat.file_info.file_path || crcs!=revision) {
        auto read = [&](unsigned file) -> std::vector<uint8_t> {
            const auto base = get_by_base_id(dat,file);
            if (!base || base>dat.mft_data_list.size()) return {};
            const auto& entry = dat.mft_data_list[base-1];
            constexpr size_t limit = 64u<<20;
            if (entry.size>limit) return {};
            try {
                auto raw = read_entry_bytes(dat.file_info.file_path,entry);
                return cmp::decode_archive_payload_with_policy(raw,entry.extra_bytes(),limit);
            } catch (const std::exception&) { return {}; }
        };
        auto catalog = core::read_map_catalog(read);
        // An existing file ID can still name a PGTB with zero pages. Check
        // the smallest interactive level first and stop at the first usable one.
        std::erase_if(catalog.floors,[&](const core::MapFloor& floor) {
            return std::none_of(floor.detail.begin()+1,floor.detail.end(),[&](unsigned file) {
                return file && !read_view(dat,file).pages.empty();
            });
        });
        cached = std::make_shared<core::MapCatalog>(std::move(catalog));
        path = dat.file_info.file_path;
        revision = std::move(crcs);
    }
    return cached;
}

static MapMark map_mark(const core::MapPlacement& map, std::string name) {
    const auto [x,y,r,b] = map.rect;
    MapMark mark;
    mark.kind = MapKind::Map;
    mark.name = std::move(name);
    mark.map_id = map.id;
    mark.bounds = {{x,y},{r,b}};
    mark.coord = {(x+r)/2,(y+b)/2};
    return mark;
}

// Account for legacy pages and for cells that contain parts of both
// placements. Restrict only known detail images, never ordinary PIMG data.
void prepare_map_preview(Gw2Dat& dat, PimgView& view) {
    if (!view.source_base || view.tileW!=512 || view.tileH!=512 || !view.clips.empty()) return;
    auto catalog = catalog_for(dat);
    constexpr unsigned units[] = {32,8,4,2,1};
    for (const auto& floor : catalog->floors) {
        if (floor.width!=81920) continue;
        for (size_t i=0; i<floor.detail.size(); ++i) {
            if (!floor.detail[i] || get_by_base_id(dat,floor.detail[i])!=view.source_base) continue;
            std::vector<MapMark> marks;
            for (const auto& map : floor.maps) marks.push_back(map_mark(map,{}));
            clip_detail(view,units[i],marks);
            return;
        }
    }
}

void clip_detail(PimgView& view, unsigned units, std::span<const MapMark> marks) {
    if (!units || units>32 || view.tileW!=512 || view.tileH!=512) return;
    const unsigned edge = 512*units;
    std::vector<MapClip> areas;
    for (const auto& mark : marks) {
        if (mark.kind != MapKind::Map || mark.bounds.size() != 2) continue;
        auto a = mark.bounds[0], b = mark.bounds[1];
        areas.push_back({a.x/edge, a.y/edge, b.x/edge, b.y/edge});
    }
    std::sort(areas.begin(),areas.end());
    areas.erase(std::unique(areas.begin(),areas.end()),areas.end());
    if (areas.empty()) return;
    std::vector<PimgPage> pages;
    std::vector<std::vector<MapClip>> clips;
    for (const auto& page : view.pages) {
        if (page.is_solid() || !page.fileId || page.x>=262144/edge || page.y>=262144/edge) continue;
        std::vector<MapClip> cells;
        for (const auto& area : areas) {
            float left = std::max(0.f, area[0] - page.x), top = std::max(0.f, area[1] - page.y);
            float right = std::min(1.f, area[2] - page.x), bottom = std::min(1.f, area[3] - page.y);
            if (left < right && top < bottom) cells.push_back({left, top, right, bottom});
        }
        if (cells.empty()) continue;
        pages.push_back(page);
        clips.push_back(std::move(cells));
    }
    view.pages = std::move(pages);
    view.clips = std::move(clips);
    if (view.pages.empty()) return;
    view.minX = view.minY = UINT32_MAX;
    view.maxX = view.maxY = 0;
    for (const auto& pg : view.pages) {
        view.minX = std::min(view.minX,pg.x); view.maxX = std::max(view.maxX,pg.x);
        view.minY = std::min(view.minY,pg.y); view.maxY = std::max(view.maxY,pg.y);
    }
}

WorldLayout compose_world(World world, PimgView& detail, unsigned units, const PimgView& background,
                           std::span<const MapMark> marks, WorldSize size) {
    if (!units || units > 32 || detail.tileW != 512 || detail.tileH != 512 ||
        background.pages.empty() || background.tileW != 512 || background.tileH != 512 ||
        background.minX || background.minY || !background.width() || !background.height()) return {};
    const auto [width, height] = size.width ? size : world_size(world);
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
    if (marks.empty() && !detail.pages.empty()) return {};
    std::erase_if(detail.pages,[&](const PimgPage& p) { return p.x>=width/edge || p.y>=height/edge; });
    clip_detail(detail,units,marks);
    if (!detail.pages.empty() && detail.clips.empty()) return {};
    layout.clips = std::move(detail.clips);
    pages.insert(pages.end(),detail.pages.begin(),detail.pages.end());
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

static std::string load_snapshot();

std::string floor_label(World world, int floor) {
    if (floor==1) return "Ground";
    if (world==World::Tyria) {
        if (floor==0) return "Underground";
        if (floor==2) return "Upper";
        if (floor==3) return "Upper 2";
    }
    return "Floor " + std::to_string(floor);
}

static std::string category(const core::MapPlacement& map) {
    if (map.type==2) return "Activities";
    if (map.type!=4) return "Other maps";
    if ((map.flags & 0x1c000)==0x1c000) return "Activities";
    if (map.flags & 0x8000) return "Personal story & missions";
    if (map.flags & 0x800) return "Fractals";
    if ((map.flags & 0x30000)==0x30000) return "Raids & strikes";
    if ((map.flags & 0xffff)==0x95) return "Dungeons";
    return "Other instances";
}

WorldMap load_world(Gw2Dat& dat, World world, MapSelection selection) {
    WorldMap result;
    result.world = world;
    result.selection = selection;
    result.size = world_size(world);
    static const auto snapshot = load_snapshot();
    static const auto names = [] {
        auto data = nlohmann::json::parse(snapshot,nullptr,false);
        return data.contains("names") && data["names"].is_object() ? std::move(data["names"]) : nlohmann::json{};
    }();
    static const auto tyria = parse_map_overlay(snapshot, World::Tyria);
    static const auto mists = parse_map_overlay(snapshot, World::Mists);
    const auto& overlay = world==World::Mists ? mists : tyria;
    const auto catalog = catalog_for(dat);
    std::map<unsigned,MapArea> areas;
    for (const auto& mark : overlay) {
        if (mark.kind==MapKind::Map && mark.map_id)
            areas[mark.map_id] = {mark.map_id,mark.name,"",1,{}};
    }
    std::vector<const core::MapFloor*> sources;
    for (const auto& floor : catalog->floors) {
        if (floor.width!=result.size.width && !(world==World::Tyria && floor.width==49152)) continue;
        const bool main = floor.width==result.size.width &&
            (floor.number==1 || floor.number==3 || (world==World::Tyria && (floor.number==0 || floor.number==2)));
        if (main) result.floors.push_back(floor.number);
        bool selected = !selection.map && main;
        for (const auto& map : floor.maps) {
            auto& area = areas[map.id];
            if (!area.id) {
                auto name = names.find(std::to_string(map.id));
                area.name = name!=names.end() && name->is_string() && name->get_ref<const std::string&>().size()<=1024
                          ? name->get<std::string>() : "Map";
                area.id = map.id;
                area.name += " (#"+std::to_string(map.id)+")";
                area.group = category(map);
            }
            area.default_floor = map.default_floor;
            area.floors.push_back(floor.number);
            if (map.id==selection.map) selected = true;
        }
        if (selected) sources.push_back(&floor);
    }
    auto sorted = [](auto& list) {
        std::sort(list.begin(),list.end());
        list.erase(std::unique(list.begin(),list.end()),list.end());
    };
    sorted(result.floors);
    for (auto& [id,area] : areas) {
        sorted(area.floors);
        if (area.floors.empty()) continue;
        if (!std::binary_search(area.floors.begin(),area.floors.end(),area.default_floor))
            area.default_floor = area.floors.front();
        result.areas.push_back(area);
    }
    std::sort(result.areas.begin(),result.areas.end(),[](const auto& a,const auto& b) {
        return std::tie(a.group,a.name)<std::tie(b.group,b.name);
    });
    if (selection.map) {
        const auto found = areas.find(selection.map);
        if (found==areas.end()) return result;
        result.floors = found->second.floors;
        result.floor = found->second.default_floor;
    }
    if (selection.floor) result.floor = *selection.floor;
    const core::MapFloor* source = nullptr;
    for (auto* candidate : sources) if (candidate->number==result.floor) source=candidate;
    if (!source && (selection.map || result.floor!=1)) return result;
    if (source) result.size = {source->width,source->height};

    const std::map<unsigned,unsigned> icons(catalog->insights.begin(),catalog->insights.end());
    const bool isolated = selection.map && (!areas.at(selection.map).group.empty() ||
        (world==World::Tyria && (result.floor<0 || result.floor>3)));
    std::set<unsigned> active;
    if (source) for (const auto& m : source->maps) active.insert(m.id);
    for (const auto& mark : overlay) {
        if (isolated && mark.map_id!=selection.map) continue;
        if (source && mark.map_id && !active.contains(mark.map_id)) continue;
        auto& m = result.marks.emplace_back(mark);
        if (m.kind==MapKind::Mastery) {
            if (auto it=icons.find(m.point_id); it!=icons.end()) m.icon=it->second;
        }
    }
    if (source) for (const auto& map : source->maps) {
        // Keep coincident story instances out of the continent overlay.
        if (selection.map && map.id!=selection.map) continue;
        if (!selection.map && (!overlay.empty() || map.type!=5)) continue;
        if (std::none_of(result.marks.begin(),result.marks.end(),
                [&](const auto& mark){return mark.kind==MapKind::Map && mark.map_id==map.id;}))
            result.marks.push_back(map_mark(map,areas.at(map.id).name));
    }
    const auto& marks = result.marks;
    // Ground artwork is also available on partial installations without cntc.
    const unsigned ground[] = {0,100062,100071,100083,100139};
    const unsigned pvp[] = {0,101318,101367,101499,101870};
    const unsigned* details = source ? source->detail.data() : (world==World::Tyria ? ground : pvp);
    const unsigned backgrounds[] = {96178,96435,97460,97460};
    const unsigned mist_art[] = {101892,101949,102158,102158};
    const unsigned adventure[] = {562884,563184,563107,563107};
    const auto* art = result.size.width==49152 ? adventure : (world==World::Tyria ? backgrounds : mist_art);
    constexpr float minimum[] = {0,.13f,.26f,.50f};
    PimgView background;
    for (unsigned i=0; i<4; ++i) {
        if (!i || art[i]!=art[i-1]) background=read_view(dat,art[i]);
        if (background.pages.empty()) continue;
        auto view = marks.empty() ? PimgView{} : read_view(dat,details[i+1]);
        if (view.pages.empty()) {
            if (selection.map || !result.levels.empty()) continue;
            view.tileW = view.tileH = 512;
        }
        auto layout = compose_world(world, view, 8u>>i, background, marks, result.size);
        if (!layout.background_count || (selection.map && layout.clips.empty())) continue;
        layout.minimum = result.levels.empty() ? 0 : minimum[i];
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
            mark.map_id = row.value("map", 0u);
            mark.point_id = row.value("point", 0u);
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

static std::string load_snapshot() {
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
            if (!parse_map_overlay(text).empty()) return text;
        }
    }
    // A portable build can include the local public snapshot.
    if (auto info = FindResourceW(nullptr, L"MAP_OVERLAYS", RT_RCDATA)) {
        auto bytes = static_cast<const char*>(LockResource(LoadResource(nullptr, info)));
        if (bytes) return {bytes, SizeofResource(nullptr, info)};
    }
    return {};
}

} // namespace castlemist::extract

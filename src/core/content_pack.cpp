#include "castlemist/core/content_pack.h"
#include "castlemist/core/packfile.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <unordered_map>

namespace castlemist::core {

// Build 211934. See docs/research/asset-names.md for the evidence behind
// these fields. The same offset can hold a different kind of ID in each type.
ContentFields content_fields(uint32_t type) {
    switch (type) {
    //                 Label                       Name  Icon Model
    case 0:   return {"Achievement",                104,   48,   0};
    case 1:   return {"Achievement Category",        68,   48,   0};
    case 8:   return {"Collection Category",         80,    0,   0};
    case 9:   return {"Color",                       72,    0,   0};
    case 10:  return {"Ranger Pet",                   0,   48,   0};
    case 11:  return {"Continent",                   44,    0,   0};
    case 12:  return {"Crafting Recipe",              0,    0,   0};
    case 14:  return {"Currency",                    64,   72,   0};
    case 23:  return {"Glider",                      44,   56,   0};
    case 24:  return {"Guild Mission",               48,    0,   0};
    case 25:  return {"Guild Permission",            56,    0,   0};
    case 27:  return {"Guild Upgrade",               48,   64, 264};
    case 30:  return {"Homestead Decoration",       144,  152,  64};
    case 35:  return {"Item",                       128,   64,   0};
    case 38:  return {"Jade Bot Skin",              128,  120,   0};
    case 42:  return {"Conjured Doorway",            44,   56,  64};
    case 44:  return {"Mail Carrier",                88,   80,   0};
    case 45:  return {"Map",                        360,    0,   0};
    case 48:  return {"Minipet",                      0,   64,   0};
    case 51:  return {"Outfit",                      60,   48,   0};
    case 52:  return {"Point of Interest",           64,    0,   0};
    case 54:  return {"PvP Amulet",                  64,   72,   0};
    case 55:  return {"Finisher",                     0,   56,   0};
    case 56:  return {"PvP Hero Skin",               56,   88,   0};
    case 57:  return {"Quest",                       44,    0,   0};
    case 59:  return {"Expansion",                   60,    0,   0};
    case 60:  return {"Region",                      96,    0,   0};
    case 62:  return {"Wizard's Vault Objective",    44,    0,   0};
    case 63:  return {"Sector",                      48,    0,   0};
    case 64:  return {"Skill",                       52,   80,   0};
    case 66:  return {"Skin",                       104,   88,  48};
    case 67:  return {"Species",                    404,    0, 240};
    case 68:  return {"Story",                       44,    0,   0};
    case 73:  return {"Title",                       44,    0,   0};
    case 74:  return {"Mastery Region",              44,   64,   0};
    case 75:  return {"Mastery",                     80,    0,   0};
    case 77:  return {"Trait",                      100,   80,   0};
    case 81:  return {"WvW Ability",                 56,   48,   0};
    case 82:  return {"WvW Objective",               64,    0,   0};
    // Stable GEOM references, object type names unknown.
    case 146: return {nullptr,                        0,    0,  40};
    case 183:
    case 199: return {nullptr,                        0,    0, 120};
    case 256: return {nullptr,                        0,    0,  48};
    case 302: return {"Mount skin",                  76,   56,  64};
    case 386: return {"Specialization",              44,  136,   0};
    case 410: return {"Novelty",                     44,   56,   0};
    default: return {};
    }
}

namespace {
struct Array {
    size_t start = 0;
    uint32_t count = 0;
};

struct Main {
    PackfileReader r;
    size_t root = 0, end = 0;

    explicit Main(const std::vector<uint8_t>& blob) {
        if (!is_packfile(blob, "cntc") || !(blob[2] & 4)) return;
        for (const auto& c : chunks(blob)) {
            if (std::memcmp(c.name, "Main", 4)) continue;
            if (c.size < 8 + 136 || c.size > blob.size() - c.offset - 8) return;
            r = PackfileReader(blob, 8);
            root = c.root;
            end = c.offset + 8 + c.size;
            return;
        }
    }

    bool fits(size_t p, size_t size) const {
        return p >= root && p <= end && size <= end - p;
    }

    bool array(int i, size_t stride, Array& a) const {
        const size_t p = root + 4 + i * 12;
        a = {r.deref(p + 4), r.u32(p)};
        return !a.count || fits(a.start, stride * a.count);
    }

    bool files(std::vector<uint32_t>& out) const {
        Array a;
        if (!array(2, 8, a)) return false;
        out.resize(a.count);
        for (size_t i = 0; i < a.count; ++i) {
            size_t field = a.start + 8 * i;
            if (fits(r.deref(field), 4)) out[i] = r.fileref(field);
        }
        return true;
    }
};
} // namespace

std::vector<uint32_t> content_files(const std::vector<uint8_t>& bytes) {
    Main m(bytes);
    std::vector<uint32_t> files;
    if (m.root) m.files(files);
    return files;
}

ContentPack read_content_pack(const std::vector<uint8_t>& bytes, bool read_strings, bool snapshot_records, uint32_t only_type) {
    Main m(bytes);
    Array index, files, offsets, strings, data;
    ContentPack pack;
    if (!m.root || !m.files(pack.files) || !m.array(3, 16, index) ||
        !m.array(6, 4, files) || !m.array(10, 1, data) ||
        (read_strings && (!m.array(7, 4, offsets) || !m.array(9, 8, strings)))) return {};

    const auto& r = m.r;
    std::vector<std::pair<uint32_t, uint32_t>> objects;
    for (size_t i = 0; i < index.count; ++i) {
        size_t p = index.start + i * 16;
        objects.emplace_back(r.u32(p + 4), r.u32(p));
    }
    std::sort(objects.begin(), objects.end());
    auto fixups = [&](Array a) {
        std::vector<uint32_t> result;
        result.reserve(a.count);
        for (size_t i = 0; i < a.count; ++i) result.push_back(r.u32(a.start + 4 * i));
        std::sort(result.begin(), result.end());
        return result;
    };
    const auto fi = fixups(files), si = fixups(offsets);
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto [o, type] = objects[i];
        uint32_t end = i + 1 < objects.size() ? objects[i + 1].first : data.count;
        if (only_type != UINT32_MAX && type != only_type) continue;
        if (end > data.count || o >= end || end - o < 24) {
            ++pack.skipped_records;
            continue;
        }
        const size_t p = data.start + o;
        const uint32_t size = end - o;
        ContentRecord rec{};
        rec.type = type;
        rec.uid = r.u32(p + 20);
        if (size >= 44) rec.data_id = r.u32(p + 40);
        ContentFields fields;
        if (r.u32(p + 16) == type) {
            std::copy_n(bytes.data() + p, rec.guid.size(), rec.guid.begin());
            fields = content_fields(type);
        } else if (only_type != UINT32_MAX) {
            ++pack.skipped_records;
            continue;
        }
        if (fields.name && fields.name <= size - 4)
            rec.name_text_id = r.u32(p + fields.name);

        // Skin +56 points into the content array. Require the entire array of
        // 32-byte entries to fit this object before interpreting their +8 slots.
        uint32_t variants = 0;
        if (type == 66 && fields.model && size >= 216 && r.u32(p + 56) == o + 216) {
            const auto count = r.u32(p + 64);
            if (count <= (size - 216) / 32) variants = count;
        }
        for (auto f = std::lower_bound(fi.begin(), fi.end(), o); f != fi.end() && *f <= end - 4; ++f) {
            const uint32_t off = *f - o, slot = r.u32(data.start + *f);
            rec.file_indices.push_back(slot);
            if (fields.icon && off == fields.icon) rec.icon_index = slot;
            if (fields.model && off == fields.model) rec.model_index = slot;
            if (type == 66 && fields.model && off == 72) rec.sound_index = slot;
            if (off >= 224 && (off - 224) % 32 == 0 && (off - 224) / 32 < variants)
                rec.additional_model_indices.push_back(slot);
            // A fixup takes precedence over a coincident integer field.
            if (off == 40) rec.data_id = 0; // e.g. the model slot on type 146
            if (off == fields.name) rec.name_text_id = 0;
        }
        for (auto s = std::lower_bound(si.begin(), si.end(), o);
             s != si.end() && *s <= end - 4 && rec.strings.size() < 256; ++s) {
            size_t idx = r.u32(data.start + *s);
            if (idx >= strings.count) continue;
            size_t q = r.deref(strings.start + 8 * idx);
            std::string label;
            while (m.fits(q, 2) && r.u16(q) && label.size() < 96) {
                label += r.u16(q) < 128 ? char(r.u16(q)) : '?';
                q += 2;
            }
            if (!label.empty()) rec.strings.push_back(std::move(label));
        }
        if (snapshot_records) {
            // FNV-1a over the serialized data, excluding shared-table indices.
            // Do not confuse a reordering of fileRefs with a changed object.
            uint64_t hash = 14695981039346656037ull;
            auto f = std::lower_bound(fi.begin(), fi.end(), o);
            for (uint32_t at = o; at < end; ++at) {
                while (f != fi.end() && uint64_t(*f) + 4 <= at) ++f;
                const bool fixup = f != fi.end() && *f <= at && *f <= end - 4;
                hash ^= fixup ? uint8_t{0} : bytes[data.start + at];
                hash *= 1099511628211ull;
            }
            rec.snapshot_hash = hash;
        }
        if (only_type != UINT32_MAX || snapshot_records || rec.name_text_id ||
            !rec.file_indices.empty() || !rec.strings.empty())
            pack.records.push_back(std::move(rec));
    }
    pack.valid = true;
    return pack;
}

namespace {
using Key = uint64_t;
// In PF64 cntc, a reference is an offset into the target pack's data array.
// External fixups carry the target pack ordinal, local fixups stay in this
// pack. File slots, public IDs and offsets can all have the same value.
template<class Filter, class Visit>
unsigned visit_content(const std::function<std::vector<uint8_t>(uint32_t)>& load,
                       Filter wanted, Visit visit) {
    constexpr unsigned packCount = 32;
    auto key = [](uint32_t pack, uint32_t offset) { return (Key(pack) << 32) | offset; };
    unsigned missing = 0;
    std::vector<uint32_t> files;
    for (unsigned pack = 0; pack < packCount; ++pack) {
        auto bytes = load(content_root_file_id + pack);
        Main m(bytes);
        Array index, local, external, slots, data;
        if (!m.root || (!pack && !m.files(files)) || !m.array(3,16,index) ||
            !m.array(4,4,local) || !m.array(5,8,external) ||
            !m.array(6,4,slots) || !m.array(10,1,data)) {
            ++missing;
            continue;
        }
        const auto& r = m.r;
        std::vector<std::pair<uint32_t,uint32_t>> objects, refs;
        std::vector<uint32_t> fixes;
        objects.reserve(index.count);
        refs.reserve(size_t(local.count)+external.count);
        for (size_t i=0; i<index.count; ++i) {
            const auto p = index.start + 16*i;
            objects.emplace_back(r.u32(p+4),r.u32(p));
        }
        for (size_t i=0; i<local.count; ++i) refs.emplace_back(r.u32(local.start+4*i),pack);
        for (size_t i=0; i<external.count; ++i) {
            const auto p = external.start + 8*i;
            refs.emplace_back(r.u32(p),r.u32(p+4));
        }
        for (size_t i=0; i<slots.count; ++i) fixes.push_back(r.u32(slots.start+4*i));
        std::sort(objects.begin(),objects.end());
        std::sort(refs.begin(),refs.end());
        std::sort(fixes.begin(),fixes.end());
        for (size_t i=0; i<objects.size(); ++i) {
            auto [start,type] = objects[i];
            if (!wanted(type)) continue;
            const auto end = i+1 < objects.size() ? objects[i+1].first : data.count;
            if (end > data.count || end <= start || end-start < 44) continue;
            const auto size = end-start;
            auto field = [&](uint32_t off) {
                return off <= size-4 ? r.u32(data.start+start+off) : 0u;
            };
            if (field(16)!=type) continue;
            auto ref = [&](uint32_t off) -> Key {
                if (off > size-8 || field(off+4)) return UINT64_MAX;
                auto it = std::lower_bound(refs.begin(),refs.end(),std::pair{start+off,0u});
                if (it==refs.end() || it->first!=start+off || it->second>=packCount) return UINT64_MAX;
                return key(it->second,field(off));
            };
            auto list = [&](uint32_t off) {
                std::vector<Key> links;
                const auto pos = field(off), count = field(off+8);
                if (!count || count>4096 || pos<start || pos>end || count>(end-pos)/8 ||
                    ref(off)!=key(pack,pos)) return links;
                for (uint32_t j=0; j<count; ++j) links.push_back(ref(pos-start+8*j));
                return links;
            };
            auto file = [&](uint32_t off) {
                const auto slot = field(off);
                return off && off<=size-4 && slot<files.size() &&
                       std::binary_search(fixes.begin(),fixes.end(),start+off) ? files[slot] : 0u;
            };
            const auto owner = key(pack,start);
            auto dependencies = [&](auto& links, auto& assets) {
                // A local fixup can also point inside the current object
                // (e.g. to an array). Do not turn it into a page link.
                for (auto it = std::lower_bound(refs.begin(), refs.end(), std::pair{start, 0u});
                     it != refs.end() && it->first <= end - 8; ++it) {
                    auto target = ref(it->first - start);
                    if (target != UINT64_MAX && (target < owner || target >= key(pack, end)))
                        links.push_back(target);
                }
                for (auto it = std::lower_bound(fixes.begin(), fixes.end(), start);
                     it != fixes.end() && *it <= end - 4; ++it) {
                    if (auto id = file(*it - start)) assets.push_back(id);
                }
            };
            auto scalar = [&](uint32_t off) {
                if (!off || off > size-4 || std::binary_search(fixes.begin(), fixes.end(), start+off))
                    return 0u;
                auto it = std::lower_bound(refs.begin(), refs.end(), std::pair{start+off, 0u});
                return it != refs.end() && it->first == start+off ? 0u : field(off);
            };
            visit(type, owner, field, ref, list, file, dependencies, scalar);
        }
    }
    return missing;
}
} // namespace

std::vector<WikiRecord> read_wiki_content(const std::function<std::vector<uint8_t>(uint32_t)>& load) {
    std::vector<WikiRecord> records;
    visit_content(load, [](unsigned type) { return content_fields(type).label != nullptr; },
        [&](unsigned type, Key key, auto field, auto, auto, auto file, auto dependencies, auto scalar) {
            auto& row = records.emplace_back();
            row.key = key;
            row.type = type;
            row.uid = field(20);
            row.data_id = scalar(40);
            const auto fields = content_fields(type);
            row.icon = file(fields.icon);
            row.model = file(fields.model);
            if (type == 66) row.sound = file(72);
            // PF64, build 211934. These are global text IDs, distinct from
            // local string fixups and from file or object references.
            const auto& text = scalar;
            row.name = text(fields.name);
            switch (type) {
            case 0:   row.description = text(116); row.note = text(108); break;
            case 14:  row.description = text(68); break;
            case 23: case 62: case 68: case 386: case 410: row.description = text(48); break;
            case 24:  row.description = text(44); break;
            case 30:  row.description = text(148); break;
            case 35:  row.description = text(132); break;
            case 66:  row.description = text(112); row.note = text(108); break;
            case 67:  row.description = text(400); break;
            case 77:  row.description = text(104); break;
            case 302: row.description = text(72); break;
            }
            dependencies(row.links, row.files);
        });
    // The visitor walks packs and object offsets in order. Keep this order
    // for resolving both forward and backward cross-pack links.
    auto unique = [](auto& ids) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    };
    for (auto& row : records) {
        unique(row.files);
        unique(row.links);
        std::erase_if(row.links, [&](Key k) {
            auto it = std::lower_bound(records.begin(), records.end(), k,
                [](const WikiRecord& r, Key key) { return r.key < key; });
            return it == records.end() || it->key != k;
        });
    }
    return records;
}

MapCatalog read_map_catalog(const std::function<std::vector<uint8_t>(uint32_t)>& load) {
    MapCatalog catalog;
    std::unordered_map<Key,uint32_t> icons;
    std::vector<std::pair<uint32_t,Key>> points;
    std::unordered_map<Key,MapPlacement> maps;
    std::unordered_map<Key,MapFloor> floors;
    std::unordered_map<Key,Key> labels;
    struct Group { Key target; std::vector<Key> members; };
    struct Bounds { Key label; std::array<float,4> rect; };
    std::vector<Group> layers;
    std::unordered_map<Key,std::vector<Key>> regions;
    std::unordered_map<Key,Bounds> bounds;
    visit_content(load, [](unsigned t) {
        return t==45 || t==74 || t==76 || t==275 || t==277 || (t>=281 && t<=283);
    }, [&](unsigned type, Key owner, auto field, auto ref, auto list, auto file, auto...) {
        switch (type) {
        case 45:
            maps[owner] = {field(40), field(152), field(44), std::bit_cast<int>(field(392)), {}};
            break;
        case 74: icons[owner] = file(64); break;
        case 76: points.emplace_back(field(40), ref(48)); break;
        case 275:
            floors[owner] = {field(60), field(64), std::bit_cast<int>(field(56)),
                             {file(104), file(144), file(176), file(160), file(184)}, {}};
            break;
        case 277: labels[owner] = ref(72); break;
        case 281: layers.push_back({ref(40),list(48)}); break;
        case 282: regions[owner] = list(48); break;
        case 283: {
            auto& b = bounds[owner];
            b.label = ref(40);
            for (unsigned i=0; i<4; ++i) b.rect[i] = std::bit_cast<float>(field(176+4*i));
            break;
        }
        }
    });
    for (auto [id,region] : points) {
        auto it = icons.find(region);
        if (id && it!=icons.end() && it->second) catalog.insights.emplace_back(id,it->second);
    }
    // Walk the floor's actual placement list. The label list by itself
    // includes maps with no artwork on that floor.
    for (auto& layer : layers) {
        auto it = floors.find(layer.target);
        if (it==floors.end()) continue;
        auto& floor = it->second;
        if (!floor.width || !floor.height || floor.width>262144 || floor.height>262144) continue;
        for (auto group : layer.members) {
            auto region = regions.find(group);
            if (region==regions.end()) continue;
            for (auto key : region->second) {
                auto b = bounds.find(key);
                if (b==bounds.end()) continue;
                auto label = labels.find(b->second.label);
                if (label==labels.end()) continue;
                auto map = maps.find(label->second);
                if (map==maps.end() || !map->second.id) continue;
                const auto [x,y,r,bottom] = b->second.rect;
                if (!(0<=x && x<r && r<=floor.width && 0<=y && y<bottom && bottom<=floor.height)) continue;
                floor.maps.push_back(map->second);
                floor.maps.back().rect = b->second.rect;
            }
        }
        if (!floor.maps.empty()) catalog.floors.push_back(std::move(floor));
    }
    return catalog;
}

ExplorerCatalog read_explorer_catalog(const std::function<std::vector<uint8_t>(uint32_t)>& load) {
    struct Node {
        uint32_t type, id, name = 0, model = 0;
        Key target = UINT64_MAX;
    };
    struct Pending {
        ExplorerItem item;
        Key owner, itemName;
        std::vector<Key> previews;
    };
    ExplorerCatalog result;
    std::unordered_map<Key,Node> nodes;
    std::unordered_map<Key,std::vector<Key>> groups;
    std::vector<Pending> pending;
    result.missing_packs = visit_content(load, [](unsigned t) {
        return t==35 || t==48 || t==67 || t==183 || t==298 || t==302 || t==410;
    }, [&](unsigned type, Key owner, auto field, auto ref, auto list, auto file, auto...) {
        const auto fields = content_fields(type);
        auto& node = nodes[owner] = Node{type,field(40)};
        if (fields.name) node.name = field(fields.name);
        node.model = file(fields.model);
        if (type==183 && field(40)==1) groups[owner] = list(96);
        if (type==298) node.target = ref(160);
        if (type!=48 && type!=302 && type!=410) return;
        if (!node.id) return;
        auto& row = pending.emplace_back();
        row.owner = owner;
        auto& item = row.item;
        item.type = type;
        item.id = node.id;
        item.name_text_id = node.name;
        item.icon = file(fields.icon);
        if (type==410) {
            item.family = field(72);
            row.previews = list(112);
        } else {
            node.target = ref(48);
            if (type==48) row.itemName = ref(72);
        }
    });
    auto find = [&](Key k, uint32_t type) -> const Node* {
        auto it = nodes.find(k);
        return it!=nodes.end() && it->second.type==type ? &it->second : nullptr;
    };
    for (auto& row : pending) {
        auto& item = row.item;
        const auto& owner = nodes.at(row.owner);
        auto add = [&](uint32_t file) {
            if (file && std::find(item.models.begin(),item.models.end(),file)==item.models.end())
                item.models.push_back(file);
        };
        if (item.type==302) {
            add(owner.model);
            if (auto mount = find(owner.target,298))
                if (auto skin = find(mount->target,302)) item.family = skin->id;
        } else if (item.type==48) {
            if (auto unlock = find(row.itemName,35)) item.name_text_id = unlock->name;
            if (auto species = find(owner.target,67)) {
                add(species->model);
                if (!item.name_text_id) item.name_text_id = species->name;
            }
        } else {
            for (auto preview : row.previews) {
                if (auto part = find(preview,183)) add(part->model);
                // Some previews group several props. Offer each for inspection.
                if (auto it=groups.find(preview); it!=groups.end())
                    for (auto child : it->second)
                        if (auto part = find(child,183)) add(part->model);
            }
        }
        result.items.push_back(std::move(item));
    }
    return result;
}
} // namespace castlemist::core

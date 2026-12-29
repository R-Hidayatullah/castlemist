#include "castlemist/core/content_pack.h"
#include "castlemist/core/packfile.h"

#include <algorithm>
#include <cstring>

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
    case 74:  return {"Mastery Region",              44,    0,   0};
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
} // namespace castlemist::core

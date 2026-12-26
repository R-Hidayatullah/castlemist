#include "castlemist/core/content_pack.h"
#include "castlemist/core/packfile.h"

#include <algorithm>
#include <cstring>

namespace castlemist::core {
namespace {
// Offsets in the serialized 64-bit content object, measured against English
// names. See docs/research/asset-names.md. Never guess from an arbitrary
// in-range dword: file indices, fixups and public IDs overlap the text ID space.
size_t name_offset(uint32_t type) {
    switch (type) {
    case 0: return 104;   // achievement
    case 1: return 68;    // achievement category
    case 9: return 72;    // color
    case 14: return 64;   // currency
    case 23: return 44;   // glider
    case 27: return 48;   // guild upgrade
    case 30: return 144;  // homestead decoration
    case 35: return 128;  // item
    case 44: return 88;   // mail carrier
    case 45: return 360;  // map
    case 51: return 60;   // outfit
    case 54: return 64;   // PvP amulet
    case 64: return 52;   // skill
    case 66: return 104;  // skin
    case 67: return 404;  // species name (+400 is the description)
    case 75: return 80;   // mastery
    case 77: return 100;  // trait
    case 81: return 56;   // WvW ability
    case 302: return 76;  // mount skin
    case 386: return 44;  // specialization
    case 410: return 44;  // novelty
    default: return 0;
    }
}

struct Array {
    size_t start = 0;
    uint32_t count = 0;
};

struct Main {
    PackfileReader r;
    size_t root = 0, end = 0;

    explicit Main(const std::vector<uint8_t>& blob) {
        if (!is_packfile(blob, "cntc")) return;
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
        ContentRecord rec{type, r.u32(p + 20), end - o >= 44 ? r.u32(p + 40) : 0, {}, {}};
        if (r.u32(p + 16) == type) {
            std::copy_n(bytes.data() + p, rec.guid.size(), rec.guid.begin());
        } else if (only_type != UINT32_MAX) {
            ++pack.skipped_records;
            continue;
        }
        if (auto off = name_offset(type); off && off + 4 <= end - o && r.u32(p + 16) == type)
            rec.name_text_id = r.u32(p + off);
        for (auto f = std::lower_bound(fi.begin(), fi.end(), o); f != fi.end() && *f <= end - 4; ++f)
            rec.file_indices.push_back(r.u32(data.start + *f));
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
        if (only_type != UINT32_MAX || snapshot_records || !rec.file_indices.empty() || !rec.strings.empty())
            pack.records.push_back(std::move(rec));
    }
    pack.valid = true;
    return pack;
}
} // namespace castlemist::core

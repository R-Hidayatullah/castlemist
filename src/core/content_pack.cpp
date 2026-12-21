#include "castlemist/core/content_pack.h"
#include "castlemist/core/packfile.h"

#include <algorithm>
#include <cstring>

namespace castlemist::core {
namespace {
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

ContentPack read_content_pack(const std::vector<uint8_t>& bytes, bool read_strings) {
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
        if (end > data.count || o >= end || end - o < 24) continue;
        const size_t p = data.start + o;
        ContentRecord rec{type, r.u32(p + 20), end - o >= 44 ? r.u32(p + 40) : 0, {}, {}};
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
        if (!rec.file_indices.empty() || !rec.strings.empty()) pack.records.push_back(std::move(rec));
    }
    pack.valid = true;
    return pack;
}
} // namespace castlemist::core

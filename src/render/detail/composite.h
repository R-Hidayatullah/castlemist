#pragma once

#include "castlemist/core/packfile.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>

namespace castlemist::gw2bgfxview::detail {

// Preview colors operate on the diffuse input before AMAT shading. Preserve
// texture detail and coverage. Skin retains the source's warm/cool variation.
inline void recolor(std::span<uint8_t> rgba, COLORREF color, bool skin = false) {
    if (color == CLR_INVALID) return;
    const unsigned rgb[] = {GetRValue(color), GetGValue(color), GetBValue(color)};
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        auto* p = rgba.data() + i;
        unsigned light = std::max({p[0], p[1], p[2]});
        for (int c = 0; c < 3; ++c) {
            unsigned value = skin ? (light + 2 * p[c]) / 3 : light;
            p[c] = uint8_t((value * rgb[c] + 127) / 255);
        }
    }
}

// cmpc/comp chunk 19 maps to PackCompositeV20 in the client template.
// Its filerefs are pointers to encoded filenames, including inside fileData.
struct Component {
    uint64_t token;
    uint32_t model, overlap, color, normal;
    uint8_t type, layout;
};

struct Race {
    std::wstring name;
    uint64_t token, inherits;
    uint32_t skeleton;
    std::vector<Component> files;
    std::array<uint32_t, 6> pattern{};
};

struct Region {
    uint32_t x, y, width, height;
};
using Layout = std::array<std::vector<Region>, 16>;

struct Catalog {
    std::vector<Layout> layouts;
    std::vector<Race> races;

    const Component* find(uint32_t file, int& race) const {
        auto search = [&](int i) -> const Component* {
            if (i < 0 || i >= int(races.size())) return nullptr;
            for (const auto& entry : races[i].files)
                if (entry.model == file || entry.overlap == file) return &entry;
            return nullptr;
        };
        if (const auto* entry = search(race)) return entry;
        for (int i = 0; i < int(races.size()); ++i) {
            if (const auto* entry = search(i)) { race = i; return entry; }
        }
        return nullptr;
    }
};

inline std::string componentName(uint64_t token) {
    std::string name;
    for (int i = 0; i < 12; ++i) {
        unsigned c = (token >> (5*i)) & 31;
        name += c >= 1 && c <= 26 ? char('a' + c - 1) : ' ';
    }
    while (!name.empty() && name.back() == ' ') name.pop_back();
    if (token >> 60) name += std::to_string(token >> 60);
    return name;
}

inline Slot componentSlot(unsigned type) {
    switch (type) {
    case 5: return Slot::Face;
    case 6: return Slot::Hair;
    case 8: return Slot::Boots;
    case 9: return Slot::Chest;
    case 10: return Slot::Gloves;
    case 11: case 13: return Slot::Head;
    case 12: return Slot::Legs;
    case 14: return Slot::Shoulders;
    default: return Slot::Count;
    }
}

// fileData.type and rectIndex use different orders. The order here follows
// UV0 occupancy of the component meshes, in 1024x1024 atlas coordinates.
inline int regionIndex(unsigned type) {
    constexpr int regions[] = {12, 13, 14, 15, 11, 9, 10, 11, 2, 0, 5, 6, 1, 7, 8};
    return type < std::size(regions) ? regions[type] : -1;
}

inline Catalog readCatalog(const std::vector<uint8_t>& bytes) {
    core::PackfileReader r;
    size_t root;
    if (!core::is_packfile(bytes, "cmpc") || !core::open_chunk(bytes, "comp", r, root) ||
        r.pointer_size() != 8 || root < 16 || r.u16(root - 8) != 19) return {};
    auto table = [&](size_t at, size_t stride, size_t limit, size_t& first) -> uint32_t {
        if (!r.bytes().has(at, 12) || !r.sptr(at + 4)) return 0;
        auto n = r.array(at, first);
        return n <= limit && r.bytes().has(first, stride * n) ? n : 0;
    };
    Catalog out;
    size_t layouts = 0;
    uint32_t count = table(root + 12, 40, 64, layouts);
    out.layouts.resize(count);
    for (unsigned i = 0; i < count; ++i) {
        size_t p = layouts + 40*i, offsets = 0, rects = 0;
        if (r.u32(p+8) != 1024 || r.u32(p+12) != 1024 ||
            table(p+16, 1, 64, offsets) != 17) return {};
        auto n = table(p+28, 16, 255, rects);
        for (unsigned k = 0; k < 16; ++k) {
            unsigned end = r.u8(offsets+k+1);
            if (end > n || end < r.u8(offsets+k)) return {};
            for (unsigned j = r.u8(offsets+k); j < end; ++j) {
                size_t rc = rects + j*16;
                auto x = r.u32(rc), y = r.u32(rc+4), x1 = r.u32(rc+8), y1 = r.u32(rc+12);
                if (x1 <= x || y1 <= y || x1 > 1024 || y1 > 1024) return {};
                out.layouts[i][k].push_back({x,y,x1-x,y1-y});
            }
        }
    }
    size_t races = 0;
    count = table(root + 36, 224, 128, races);
    for (unsigned i = 0; i < count; ++i) {
        size_t p = races + i*224, files = 0;
        auto name = r.wstring(p, 64);
        constexpr std::wstring_view playable[] = {L"AsuraMale", L"AsuraFemale", L"CharrMale",
            L"CharrFemale", L"HumanMale", L"HumanFemale", L"NornMale", L"NornFemale",
            L"SylvariMale", L"SylvariFemale"};
        if (std::find(std::begin(playable), std::end(playable), name) == std::end(playable)) continue;
        Race race{name, r.bytes().u64(p+8), r.bytes().u64(p+192), r.fileref(p+140), {}};
        size_t patterns = 0;
        if (table(p+148, 48, 1024, patterns))
            for (size_t k = 0; k < race.pattern.size(); ++k)
                race.pattern[k] = r.fileref(patterns+k*8);
        auto n = table(p+104, 103, 50000, files);
        if (!n || !race.skeleton) continue;
        for (unsigned j = 0; j < n; ++j) {
            auto f = files + j*103;
            Component entry{r.bytes().u64(f), r.fileref(f+18), r.fileref(f+26),
                            r.fileref(f+74), r.fileref(f+82), r.u8(f+8), r.u8(f+102)};
            if (entry.layout < out.layouts.size() && regionIndex(entry.type) >= 0)
                race.files.push_back(entry);
        }
        out.races.push_back(std::move(race));
    }
    for (auto& race : out.races) {
        for (auto& parent : out.races) {
            if (!race.inherits || race.inherits != parent.token || &race == &parent) continue;
            for (auto& entry : parent.files)
                if (entry.type >= 8) race.files.push_back(entry);
        }
    }
    return out;
}
} // namespace castlemist::gw2bgfxview::detail

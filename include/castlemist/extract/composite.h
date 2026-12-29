#pragma once

#include "castlemist/core/packfile.h"
#include "castlemist/extract/dye.h"
#include "castlemist/extract/model_types.h"
#include "castlemist/native/gw2dat.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <string_view>

namespace castlemist::extract::composite {

// cmpc/comp chunk 19 maps to PackCompositeV20 in the client template.
// Its filerefs are pointers to encoded filenames, including inside fileData.
struct Component {
    uint64_t token;
    uint32_t model, overlap, color, normal;
    uint8_t type, layout;
    std::array<uint32_t, 4> dye_masks{};
    uint32_t hideFlags = 0;
};

struct FaceBone {
    uint64_t region, bone;
    float minimum, maximum;
    std::array<float, 3> scale, translate;
};

struct Race {
    std::wstring name;
    uint64_t token, inherits;
    uint32_t skeleton;
    std::vector<Component> files;
    std::array<uint32_t, 6> pattern{};
    std::map<uint64_t, std::vector<FaceBone>> faceBones{};
};

struct Region {
    uint32_t x, y, width, height;
};
using Layout = std::array<std::vector<Region>, 16>;

struct Catalog {
    std::vector<Layout> layouts;
    std::vector<Race> races;

    // Public skins often reference just one rig's mesh. A matching
    // component type and token identify the corresponding pieces on others.
    template<class Visit>
    void variants(const Component& piece, Visit visit) const {
        for (const auto& race : races)
            for (const auto& other : race.files)
                if (other.type == piece.type && other.token == piece.token && other.model)
                    visit(other);
    }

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
    size_t boneBudget = 250000; // Also bounds repeated references to the same array.
    count = table(root + 36, 224, 128, races);
    for (unsigned i = 0; i < count; ++i) {
        size_t p = races + i*224, files = 0;
        auto name = r.wstring(p, 64);
        constexpr std::wstring_view playable[] = {L"AsuraMale", L"AsuraFemale", L"CharrMale",
            L"CharrFemale", L"HumanMale", L"HumanFemale", L"NornMale", L"NornFemale",
            L"SylvariMale", L"SylvariFemale"};
        if (std::find(std::begin(playable), std::end(playable), name) == std::end(playable)) continue;
        Race race{name, r.bytes().u64(p+8), r.bytes().u64(p+192), r.fileref(p+140), {}};
        // Face tokens and scales are parallel arrays with different counts.
        // Variant suffixes select geometry, but share the same local pose.
        size_t faces = 0, scales = 0;
        auto faceCount = std::min(table(p+92, 8, 512, faces), table(p+80, 24, 512, scales));
        for (unsigned j = 0; j < faceCount; ++j) {
            size_t regions = 0;
            auto regionCount = table(scales+j*24, 24, 32, regions);
            for (unsigned k = 0; k < regionCount; ++k) {
                size_t region = regions+k*24, bones = 0;
                auto boneCount = table(region+12, 53, 32, bones);
                if (boneCount > boneBudget) return {};
                boneBudget -= boneCount;
                for (unsigned l = 0; l < boneCount; ++l) {
                    size_t b = bones+l*53;
                    FaceBone bone{r.bytes().u64(region), r.bytes().u64(b), r.f32(b+13), r.f32(b+9), {}, {}};
                    auto valid = [](float f) { return std::isfinite(f) && std::abs(f) <= 4; };
                    bool ok = bone.region && bone.bone && valid(bone.minimum) && valid(bone.maximum);
                    for (int axis = 0; axis < 3; ++axis) {
                        bone.scale[axis] = r.f32(b+29+4*axis);
                        bone.translate[axis] = r.f32(b+41+4*axis);
                        ok &= valid(bone.scale[axis]) && valid(bone.translate[axis]);
                    }
                    if (ok) race.faceBones[r.bytes().u64(faces+j*8) & 0x0fffffffffffffffULL].push_back(bone);
                }
            }
        }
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
            for (size_t k = 0; k < entry.dye_masks.size(); ++k)
                entry.dye_masks[k] = r.fileref(f+34+8*k);
            entry.hideFlags = r.u32(f+94);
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

inline int channel(uint64_t token) {
    switch (token) {
    case 0x2cc22: return 0;          // base
    case 0x100b5816c9ee: return 1;   // normalmap
    case 0x5cc2dbbd87: return 2;     // glowmask
    default: return -1;
    }
}

struct Atlas {
    ModelTextureCPU texture;
    std::vector<Region> skin, equipment;
};

std::shared_ptr<const Catalog> catalog(Gw2Dat& dat);
const Component* findModel(Gw2Dat& dat, const Catalog& catalog, uint32_t base, int& race);
Atlas assemble(Gw2Dat& dat, const Catalog& catalog, const Component& piece, int race,
               int channel, uint32_t face = 0, bool use_default_dyes = true,
               uint32_t skin_id = 0, const DyeColors& colors = original_colors,
               const db::DyeIds& api_dyes = {});

} // namespace castlemist::extract::composite

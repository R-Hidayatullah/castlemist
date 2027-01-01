/// Resolve Havok hulls at their placements and sample upward-facing triangles.
#include "topography_grid.h"
#include "castlemist/core/map_transform.h"
#include "castlemist/core/packfile.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace castlemist::extract::topography {
namespace {

struct Point { double x, y, h; };

void sample_triangle(Surface& grid, Point a, Point b, Point c, uint64_t& budget) {
    const double ux = b.x-a.x, uy = b.y-a.y, vx = c.x-a.x, vy = c.y-a.y;
    const double area = ux*vy - uy*vx;
    if (area <= 1e-10) return; // Vertical, degenerate or underside.
    const double left = std::max(0., std::ceil(std::min({a.x,b.x,c.x})));
    const double right = std::min(grid.width-1., std::floor(std::max({a.x,b.x,c.x})));
    const double top = std::max(0., std::ceil(std::min({a.y,b.y,c.y})));
    const double bottom = std::min(grid.height-1., std::floor(std::max({a.y,b.y,c.y})));
    if (left > right || top > bottom) return;
    const uint64_t work = uint64_t(right-left+1) * uint64_t(bottom-top+1);
    if (work > budget) throw std::runtime_error("Too much overlapping geometry. Reduce resolution.");
    budget -= work;
    for (uint32_t y = uint32_t(top); y <= bottom; ++y) {
        for (uint32_t x = uint32_t(left); x <= right; ++x) {
            const double u = (x-a.x)*vy - (y-a.y)*vx;
            const double v = (y-a.y)*ux - (x-a.x)*uy;
            if (u < -area*1e-9 || v < -area*1e-9 || u+v > area*(1+1e-9)) continue;
            grid.consider(size_t(y)*grid.width+x, float(a.h + (u*(b.h-a.h) + v*(c.h-a.h))/area));
        }
    }
}

struct Array {
    size_t base, stride;
    uint32_t count;
    size_t operator[](uint32_t index) const {
        if (index >= count) throw std::runtime_error("Invalid map collision reference.");
        return base + index*stride;
    }
};

// PackMapCollideV14 has a navMeshes array. V15/16 replace it with flags,
// waterSurfaceZ and a trailing waterVolumes array. All offsets are packed.
CollisionStats project(const core::PackfileReader& r, const core::PackfileChunk& chunk, Surface& grid) {
    if (chunk.version < 14 || chunk.version > 16)
        throw std::runtime_error("Unsupported havk version. Try terrain only.");
    const size_t arr = r.array_ptr_size();
    auto array = [&](size_t field, size_t stride) {
        size_t base = 0;
        if (field < chunk.root || field > chunk.end || arr > chunk.end-field)
            throw std::runtime_error("Truncated havk field.");
        const uint32_t count = r.array(field, base);
        if (count != r.u32(field) ||
            (count && (base < chunk.root || base > chunk.end || count > (chunk.end-base)/stride)))
            throw std::runtime_error("Invalid havk array.");
        return Array{base, stride, count};
    };
    const bool v14 = chunk.version == 14;
    const size_t first = chunk.root + (v14 ? 24 : 32);
    const size_t anim = first + (v14 ? 3 : 2)*arr;
    const auto collisions = array(first, 4*arr);
    const auto animations = array(anim, 8+2*arr);
    const auto geometries = array(anim+arr, 3+arr);
    CollisionStats stats;
    std::vector<Point> points;
    // Limit work amplification from repeated references in malformed maps.
    uint64_t pixels = 4000000000ULL, records = 200000000;
    auto spend = [&](size_t amount) {
        if (amount > records) throw std::runtime_error("Map collision data exceeds export limits.");
        records -= amount;
    };
    auto place = [&](size_t hull, const core::MapTransform& t) {
        const auto indices = array(hull, 2);
        const auto verts = array(hull+arr, 12);
        if (!indices.count) return;
        if (indices.count%3 || verts.count > 65536)
            throw std::runtime_error("Invalid havk triangle list.");
        spend(verts.count + indices.count/3);
        stats.triangles += indices.count/3;
        points.resize(verts.count);
        for (uint32_t i = 0; i < verts.count; ++i) {
            const size_t p = verts[i];
            // Local collision vertices use 1/32 scale with positive Z up.
            // Placement translations and rotations already use map coordinates.
            const double x = r.f32(p), y = r.f32(p+4), z = -r.f32(p+8);
            auto world = [&](int axis) {
                const auto& row = t.m[axis];
                return row[0]*x + row[1]*y + row[2]*z + row[3];
            };
            Point v{(world(0)-grid.x0)/grid.dx, (world(1)-grid.y0)/grid.dy, -world(2)};
            if (!(std::abs(v.x) < 1e10 && std::abs(v.y) < 1e10 && std::abs(v.h) < 1e7))
                throw std::runtime_error("Invalid map collision coordinates.");
            points[i] = v;
        }
        for (uint32_t i = 0; i < indices.count; i += 3) {
            const auto a = r.u16(indices[i]), b = r.u16(indices[i+1]), c = r.u16(indices[i+2]);
            if (std::max({a,b,c}) >= points.size())
                throw std::runtime_error("Invalid havk vertex index.");
            sample_triangle(grid, points[a], points[b], points[c], pixels);
        }
    };

    // Obstacles have only translation. Props also carry a sequence token,
    // which selects a single animation state instead of merging all states.
    const auto obs = array(anim+2*arr, 16);
    const auto props = array(anim+3*arr, 48);
    const auto zones = array(anim+4*arr, 32);
    auto visit = [&](Array models, bool obstacle, bool prop) {
        spend(models.count);
        for (uint32_t i = 0; i < models.count; ++i) {
            const size_t model = models[i];
            const size_t p = model + (obstacle ? 0 : prop ? 20 : 4);
            const size_t geo = geometries[r.u32(model+models.stride-4)];
            const auto states = array(geo+1, 4);
            if (!states.count) continue;
            spend(states.count);
            size_t state = animations[r.u32(states[0])];
            if (prop) {
                const auto sequence = r.bytes().u64(model+8);
                for (uint32_t j = 0; j < states.count; ++j) {
                    const auto candidate = animations[r.u32(states[j])];
                    if (r.bytes().u64(candidate) == sequence) { state = candidate; break; }
                }
                if (r.bytes().u64(state) != sequence) ++stats.sequenceFallbacks;
            }
            const auto hulls = array(state+8, 4);
            if (!hulls.count) continue;
            spend(hulls.count);
            const float pos[]{r.f32(p), r.f32(p+4), r.f32(p+8)};
            float rot[3]{};
            if (!obstacle) for (int j = 0; j < 3; ++j) rot[j] = r.f32(p+12+4*j);
            const core::MapTransform transform(pos, rot, obstacle ? 32.f : 32.f*r.f32(p-4));
            ++stats.placements;
            for (uint32_t j = 0; j < hulls.count; ++j)
                place(collisions[r.u32(hulls[j])], transform);
        }
    };
    visit(obs, true, false);
    visit(props, false, true);
    visit(zones, false, false);
    return stats;
}

} // namespace

CollisionStats add_collision(const std::vector<uint8_t>& bytes, Surface& surface) {
    core::PackfileHeader header;
    if (core::read_header(bytes, header))
        for (const auto& chunk : core::chunks(bytes))
            if (std::string_view(chunk.name) == "havk")
                return project({bytes, header.pointer_size}, chunk, surface);
    return {};
}

} // namespace castlemist::extract::topography

/// Diffuse transport for a frozen Game 1:1 frame. The AMAT pass supplies the
/// primary colour. Secondary rays intersect the entire opaque bind-pose mesh.
#include "castlemist/render/path_trace.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

#include <glm/geometric.hpp>
#include <glm/common.hpp>
#include <glm/vec4.hpp>

namespace castlemist::pathtrace {
namespace {
using glm::vec3;
constexpr float epsilon = .00002f; // scene coordinates are in model radii
constexpr uint32_t miss = UINT32_MAX;

struct Surface {
    vec3 a, ab, ac, normal;
    vec3 centre() const { return a + (ab + ac) / 3.f; }
};

struct Hit {
    float distance;
    uint32_t surface = miss;
};

struct Node {
    vec3 lo{1e30f}, hi{-1e30f};
    uint32_t first = 0, count = 0, right = 0;

    bool intersects(vec3 origin, vec3 inverse, float start, float end) const {
        const vec3 a = (lo - origin) * inverse, b = (hi - origin) * inverse;
        const vec3 near = glm::min(a, b), far = glm::max(a, b);
        return std::max({near.x, near.y, near.z, start}) <= std::min({far.x, far.y, far.z, end});
    }
};

// Median splits bound the stack depth even for concentric surfaces. A branch's
// left child is the following node. Leaves reference contiguous triangles.
struct Scene {
    std::vector<Surface> surfaces;
    std::vector<Node> nodes;

    void build(uint32_t begin, uint32_t end, std::stop_token stop) {
        if (stop.stop_requested()) return;
        Node node;
        for (uint32_t i = begin; i < end; ++i) {
            const auto& s = surfaces[i];
            node.lo = glm::min(node.lo, s.a + glm::min(vec3(0), glm::min(s.ab, s.ac)));
            node.hi = glm::max(node.hi, s.a + glm::max(vec3(0), glm::max(s.ab, s.ac)));
        }
        const size_t index = nodes.size();
        nodes.push_back(node);
        if (end - begin <= 6) {
            nodes[index].first = begin;
            nodes[index].count = end - begin;
            return;
        }
        const vec3 span = node.hi - node.lo;
        int axis = span.x > span.y ? 0 : 1;
        if (span.z > span[axis]) axis = 2;
        const auto mid = begin + (end - begin) / 2;
        auto first = surfaces.begin();
        std::nth_element(first + begin, first + mid, first + end,
            [axis](const Surface& a, const Surface& b) { return a.centre()[axis] < b.centre()[axis]; });
        build(begin, mid, stop);
        nodes[index].right = uint32_t(nodes.size());
        build(mid, end, stop);
    }

    Hit intersect(vec3 origin, vec3 direction, float start, float end) const {
        // Parallel axes must also work for rays exactly on a box face.
        auto inv = [](float v) { return v == 0 ? 1e30f : 1.f / v; };
        const vec3 inverse{inv(direction.x), inv(direction.y), inv(direction.z)};
        Hit hit{end};
        uint32_t stack[32] = {0};
        int top = 1;
        while (top) {
            const auto index = stack[--top];
            const auto& node = nodes[index];
            if (!node.intersects(origin, inverse, start, hit.distance)) continue;
            if (!node.count) {
                stack[top++] = node.right;
                stack[top++] = index + 1;
                continue;
            }
            for (uint32_t i = node.first; i < node.first + node.count; ++i) {
                const auto& s = surfaces[i];
                const vec3 p = glm::cross(direction, s.ac);
                const float det = glm::dot(s.ab, p);
                if (std::abs(det) < 1e-12f) continue;
                const vec3 delta = origin - s.a;
                const float u = glm::dot(delta, p) / det;
                if (u < 0 || u > 1) continue;
                const vec3 q = glm::cross(delta, s.ab);
                const float v = glm::dot(direction, q) / det;
                if (v < 0 || u + v > 1) continue;
                const float t = glm::dot(s.ac, q) / det;
                if (t > start && t < hit.distance) hit = {t, i};
            }
        }
        return hit;
    }
};

struct Sampler {
    uint32_t state;
    float random() {
        // PCG output permutation. Each pixel has its own reproducible stream.
        state = state * 747796405u + 2891336453u;
        const uint32_t x = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
        return float(((x >> 22) ^ x) >> 8) / 16777216.f;
    }

    vec3 cosine(vec3 normal) {
        // Adding a uniform unit vector to the normal and normalizing samples
        // cos(theta)/pi. This cancels the diffuse BRDF and cosine in throughput.
        float x, y, r;
        do {
            x = 2 * random() - 1;
            y = 2 * random() - 1;
            r = x*x + y*y;
        } while (r >= 1);
        const float scale = 2 * std::sqrt(1 - r);
        const vec3 dir = normal + vec3(x * scale, y * scale, 1 - 2*r);
        return glm::dot(dir, dir) > 1e-10f ? glm::normalize(dir) : normal;
    }
};

vec3 linear(uint32_t bgra) {
    const vec3 rgb = vec3((bgra >> 16) & 255, (bgra >> 8) & 255, bgra & 255) / 255.f;
    return rgb * rgb;
}

uint32_t composite(uint32_t base, vec3 light) {
    // Keep some of the original direct illumination even in enclosed regions.
    vec3 rgb = glm::sqrt(linear(base) * (.42f + .58f * light));
    rgb = glm::min(rgb * 255.f + .5f, vec3(255));
    return (base & 0xff000000) | (uint32_t(rgb.r) << 16) | (uint32_t(rgb.g) << 8) | uint32_t(rgb.b);
}

struct Transport {
    const Frame& frame;
    const Scene& scene;
    const std::vector<Hit>& primary;

    // Reuse colours from the AMAT pass only where the hit is visible to the
    // camera. A neutral reflector approximates the back and off-screen surfaces.
    vec3 reflectance(vec3 p) const {
        if (p.z >= frame.nearZ) {
            const float x = (.5f + .5f * p.x * frame.scaleX / p.z) * frame.width;
            const float y = (.5f - .5f * p.y * frame.scaleY / p.z) * frame.height;
            if (x >= 0 && y >= 0 && x < frame.width && y < frame.height) {
                const size_t i = size_t(y) * frame.width + size_t(x);
                if (primary[i].surface != miss &&
                    std::abs(primary[i].distance - p.z) < 3.f * p.z / frame.height)
                    return .08f + .8f * linear(frame.bgra[i]);
            }
        }
        return vec3(.4f);
    }

    vec3 sample(vec3 ray, Hit hit, Sampler& rng) const {
        vec3 origin(0), weight(1);
        for (int bounce = 0; bounce < 3; ++bounce) {
            vec3 n = scene.surfaces[hit.surface].normal;
            if (glm::dot(n, ray) > 0) n = -n;
            origin += ray * hit.distance;
            if (bounce) weight *= reflectance(origin);
            origin += n * epsilon;
            ray = rng.cosine(n);
            hit = scene.intersect(origin, ray, epsilon, 1e30f);
            if (hit.surface == miss) {
                // A broad studio sky with a warm key above and left of camera.
                const float key = std::max(0.f, glm::dot(ray, vec3(-.48f, .72f, -.5f)));
                const vec3 sky = vec3(.82f, .87f, .94f) * (1.f + .36f * ray.y);
                return weight * (sky + vec3(1.25f, 1.05f, .81f) * (key * key * key * key));
            }
        }
        return vec3(0);
    }
};

template<class F>
void parallelRows(int height, std::stop_token stop, F row) {
    std::atomic<int> next = 0;
    const unsigned count = std::min({std::max(1u, std::thread::hardware_concurrency() / 2),
                                     12u, unsigned(height)});
    auto run = [&] {
        while (!stop.stop_requested()) {
            const int y = next.fetch_add(1, std::memory_order_relaxed);
            if (y >= height) break;
            row(y);
        }
    };
    std::vector<std::jthread> workers;
    for (unsigned i = 1; i < count; ++i) workers.emplace_back(run);
    run();
}
} // namespace

std::string render(const Mesh& mesh, const Frame& frame, int samples, std::stop_token stop,
                   const Progress& progress) {
    if (frame.width <= 0 || frame.height <= 0 || frame.scaleX <= 0 || frame.scaleY <= 0 ||
        frame.bgra.size() != size_t(frame.width) * frame.height || samples <= 0 || !progress)
        return "Invalid frame or sample count.";
    if (frame.bgra.size() > 16 * 1024 * 1024) return "Resize the window below 16 megapixels to trace.";
    Scene scene;
    scene.surfaces.reserve(mesh.size());
    auto position = [&](vec3 v) { return vec3(frame.modelToView * glm::vec4(v, 1)); };
    for (const auto& triangle : mesh) {
        if (stop.stop_requested()) return {};
        const vec3 a = position(triangle.a);
        const vec3 ab = position(triangle.b) - a, ac = position(triangle.c) - a;
        const vec3 n = glm::cross(ab, ac);
        const float area2 = glm::dot(n, n);
        if (area2 > 1e-22f && std::isfinite(area2))
            scene.surfaces.push_back({a, ab, ac, n / std::sqrt(area2)});
    }
    if (scene.surfaces.empty()) return "No opaque triangles to trace.";
    scene.build(0, uint32_t(scene.surfaces.size()), stop);
    if (stop.stop_requested()) return {};

    // Centre rays are invariant across passes. Leave clear pixels and effects
    // without opaque geometry exactly as they appeared in the captured frame.
    const auto direction = [&](int x, int y) {
        return vec3(((2*x + 1.f) / frame.width - 1) / frame.scaleX,
                    (1 - (2*y + 1.f) / frame.height) / frame.scaleY, 1);
    };
    std::vector<Hit> primary(frame.bgra.size());
    parallelRows(frame.height, stop, [&](int y) {
        for (int x = 0; x < frame.width; ++x) {
            const size_t i = size_t(y) * frame.width + x;
            if ((frame.bgra[i] & 0xffffff) != frame.background)
                primary[i] = scene.intersect(vec3(0), direction(x, y), frame.nearZ, frame.farZ);
        }
    });
    if (stop.stop_requested()) return {};
    if (std::none_of(primary.begin(), primary.end(), [](Hit h) { return h.surface != miss; }))
        return "No visible opaque surfaces. Try resetting the view.";
    Transport transport{frame, scene, primary};
    std::vector<vec3> sum(primary.size(), vec3(0));
    auto output = frame.bgra;
    for (int pass = 1; pass <= samples; ++pass) {
        parallelRows(frame.height, stop, [&](int y) {
            for (int x = 0; x < frame.width; ++x) {
                const size_t i = size_t(y) * frame.width + x;
                if (primary[i].surface == miss) continue;
                Sampler rng{uint32_t(i) + uint32_t(pass) * 0x9e3779b9u};
                sum[i] += transport.sample(direction(x, y), primary[i], rng);
                output[i] = composite(frame.bgra[i], sum[i] / float(pass));
            }
        });
        if (stop.stop_requested()) return {};
        progress(pass, output);
    }
    return {};
}
} // namespace castlemist::pathtrace

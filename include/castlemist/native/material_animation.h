#pragma once

#include "granny_anim.hpp"

#include <optional>
#include <string_view>
#include <unordered_map>

namespace castlemist::model {

struct EmitterAnimation {
    // ModelCloudAnim.bone addresses the emitter. Scalars correspond to
    // lifetimeKey, colorKey*, colorAlphaKey, flipFpsKey, frequencyKey,
    // radiusMinKey, radiusMaxKey and scaleKey in Granny's vector groups.
    float lifetime = 1, color[4] = {1,1,1,1}, scale = 1;
    std::optional<float> fps, frequency, radiusMin, radiusMax;
};

// A draw's MODL identifiers survive texture decoding and GPU upload. The
// material's position in the permutation can differ from its authored ID.
struct MaterialTarget {
    uint32_t index = 0, id = 0;
    struct UV { uint32_t id; uint8_t input; };
    std::vector<UV> uv;
    struct Scroll { uint8_t input; float u, v; };
    std::vector<Scroll> scrolls{};
};

// Sample each referenced vector once per clip time. Clear even on bind pose
// so a previous clip cannot leak into the next draw or an attached item.
class MaterialFrame {
    using Kind = granny::VectorBinding::Kind;
    using Float4 = std::array<float, 4>;
    struct Value {
        Kind kind;
        uint64_t target;
        uint32_t property;
        Float4 value;
    };
    std::vector<Value> values;
    std::unordered_map<uint64_t, EmitterAnimation> emitters;

public:
    void update(const granny::Anim* clip, float seconds) {
        values.clear();
        emitters.clear();
        if (!clip) return;
        for (const auto& v : clip->vectors) {
            const auto& b = v.binding;
            const auto sample = granny::sampleVector(v, seconds);
            if (b.kind != Kind::Cloud) {
                values.push_back({b.kind, b.target, b.property, sample});
                continue;
            }
            auto& e = emitters[b.target];
            switch (b.property) {
                case 0: e.lifetime = sample[0]; break;
                case 1: case 2: case 3: case 4: e.color[b.property-1] = sample[0]; break;
                case 5: e.fps = sample[0]; break;
                case 6: e.frequency = sample[0]; break;
                case 7: e.radiusMin = sample[0]; break;
                case 8: e.radiusMax = sample[0]; break;
                case 9: e.scale = sample[0]; break;
            }
        }
    }

    bool hasUniforms() const { return !values.empty(); }
    const EmitterAnimation& emitter(uint64_t bone) const {
        static const EmitterAnimation defaults;
        auto found = emitters.find(bone);
        return found == emitters.end() ? defaults : found->second;
    }

    std::optional<Float4> uniform(const MaterialTarget& mat, uint32_t token, std::string_view name,
                                  float effectTime = 0) const {
        if (values.empty() && mat.scrolls.empty()) return {};
        if (token) {
            for (const auto& v : values) {
                if (v.property != token) continue;
                if ((v.kind == Kind::MaterialId && v.target == mat.id) ||
                    (v.kind == Kind::MaterialIndex && v.target == mat.index)) return v.value;
            }
        }
        // TexTransformNA and NB are the two dot-product rows used by the
        // game's vertex shader. The track types are rotateUV (radians),
        // repeatU, repeatV, offsetU and offsetV, in that order.
        constexpr std::string_view prefix = "TexTransform";
        if (name.size() != prefix.size() + 2 || !name.starts_with(prefix)) return {};
        const int input = name[prefix.size()] - '0';
        if (input < 0 || input > 7 || (name.back() != 'A' && name.back() != 'B')) return {};
        const bool u = name.back() == 'A';
        // MODL texTransforms scroll independently of the selected ANIM clip.
        // Keep the signed offsets (some samplers clamp instead of wrapping).
        float scroll = 0;
        bool scrolling = false;
        for (const auto& s : mat.scrolls) {
            if (s.input != input) continue;
            scroll = effectTime * (u ? s.u : s.v);
            scrolling = true;
            break;
        }
        for (const auto& ref : mat.uv) {
            if (ref.input != input) continue;
            float transform[] = {0, 1, 1, 0, 0};
            bool found = false;
            for (const auto& v : values) {
                if (v.kind != Kind::UV || v.target != ref.id || v.property >= 5) continue;
                transform[v.property] = v.value[0];
                found = true;
            }
            if (!found) continue;
            const auto [angle, su, sv, du, dv] = transform;
            const float c = std::cos(angle), s = std::sin(angle);
            // Rotate about the centre of the UV tile.
            if (u) return Float4{c * su, -s * sv, 0, scroll + du + .5f * (1 - c + s)};
            return Float4{s * su, c * sv, 0, scroll + dv + .5f * (1 - c - s)};
        }
        if (scrolling) return u ? Float4{1,0,0,scroll} : Float4{0,1,0,scroll};
        return {};
    }
};

} // namespace castlemist::model

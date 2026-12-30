/// @file
/// @brief AMAT effect-selection primitives: token decoding and quality ranking.
///
/// These are the rules the engine itself uses to decide which shader in an AMAT
/// draws a material (`sub_140BFAD20` / `sub_140BFBFD0`, BgfxShader.cpp). They are
/// pure functions over values that are documented and reproducible, so unlike the
/// end-to-end model tests they need no Gw2.dat and never skip.

#include "test_framework.h"

#include "castlemist/native/gw2model.hpp"

using castlemist::model::amatQualityRank;
using castlemist::model::amatRemapEffectToken;
using castlemist::model::decodeToken23;
using castlemist::model::kAmatDefaultEffectToken;

CM_TEST(amat, material_scroll_uses_the_effect_clock_in_bind_pose_and_with_uv_keys) {
    using namespace castlemist::model;
    Material mat;
    mat.scrolls = {{0, 0, -.2f}, {1, .05f, -.25f}};
    MaterialFrame frame;
    auto target = mat.animationTarget();
    CHECK_EQ(frame.uniform(target, 0, "TexTransform0B", 2).value()[3], -.4f);
    CHECK_EQ(frame.uniform(target, 0, "TexTransform1B", 2).value()[3], -.5f);
    CHECK_EQ(frame.uniform(target, 0, "TexTransform1A", 2).value()[3], .1f);
    CHECK_FALSE(frame.uniform(target, 0, "TexTransform2A", 2));
    CHECK_FALSE(frame.uniform(target, 0, "Time", 2));
    target.uv.push_back({17, 1});
    castlemist::granny::Anim clip;
    clip.vectors.push_back({{castlemist::granny::VectorBinding::Kind::UV, 17, 4,
                             UINT32_MAX, UINT32_MAX, {.125f,0,0,0}}, {}});
    frame.update(&clip, .1f);
    CHECK_EQ(frame.uniform(target, 0, "TexTransform1B", 2).value()[3], -.375f);
}

CM_TEST(visibility, transitions_are_timed_in_seconds_and_restart_at_loop_boundaries) {
    using namespace castlemist::model;
    Visibility vis;
    vis.tracks[1] = {0, .266667f, .500001f};
    vis.tracks[2] = {2.96667f};
    vis.tracks[3] = {0, 3.33333f};
    CHECK_FALSE(vis.shown(1, .26f));
    CHECK(vis.shown(1, .266667f));
    CHECK_FALSE(vis.shown(1, .51f));
    CHECK(vis.shown(2, 2.9f));
    CHECK_FALSE(vis.shown(2, 3.f));
    CHECK_FALSE(vis.shown(3, 3.f));
    CHECK(vis.shown(3, 3.5f));
    CHECK_FALSE(vis.shown(3, clip_time(7.3f, 7.16667f)));
    CHECK(vis.shown(3, clip_time(-.1f, 7.16667f)));
    CHECK(vis.settled().shown(3));
    CHECK_FALSE(vis.settled().shown(1));
}

CM_TEST(amat, material_vectors_keep_magnitude_and_signed_values_at_both_pointer_widths) {
    using namespace castlemist::granny;
    for (int p : {4, 8}) {
        // Group 0 is empty. Group 1, vector 1 has a float4 linear curve.
        std::vector<uint8_t> bytes(320);
        auto put = [&](size_t at, auto value) { std::memcpy(bytes.data()+at, &value, 4); };
        put(p, 2.f);
        put(p+4, .04f);
        put(p+12, 2);
        put(p+16, 40);
        put(40+p, 64);
        put(64+p, 2);
        put(68+p, 112);
        const size_t track = 112 + 3*p + 8;
        put(track+p+4, 4);
        put(track+2*p+8, 192);
        bytes[192] = F_K32fC32f;
        bytes[193] = 1;
        put(196, 2);
        put(200, 240);
        put(200+p, 8);
        put(204+p, 248);
        put(244, 2.f);
        put(248, 4.f);
        put(264, -2.f);
        put(268, 6.f);
        VectorBinding binding{VectorBinding::Kind::MaterialId, 51, 123, 1, 1, {9,0,0,0}};
        auto clip = parse(bytes.data(), bytes.size(), p, {&binding,1});
        CHECK(clip.valid);
        CHECK_EQ(clip.vectors.size(), 1u);
        auto value = sampleVector(clip.vectors[0], 1);
        CHECK(value[0] == 1 && value[1] == 3);
        castlemist::model::MaterialFrame frame;
        frame.update(&clip, 1);
        CHECK(frame.uniform({8,51,{}}, 123, "value") == value);
        CHECK_FALSE(frame.uniform({51,8,{}}, 123, "value").has_value());
        CHECK_FALSE(frame.uniform({8,51,{}}, 321, "value").has_value());
        frame.update(nullptr, 0);
        CHECK_FALSE(frame.hasUniforms());

        // A bad control pointer must leave this vector at its initial
        // value, without discarding the rest of the clip.
        put(204+p, 314);
        auto bad = parse(bytes.data(), bytes.size(), p, {&binding,1});
        CHECK(sampleVector(bad.vectors.at(0), 1) == binding.initial);
    }
}

CM_TEST(amat, unkeyed_uv_and_cloud_values_are_local_to_the_selected_clip) {
    using namespace castlemist::granny;
    using Kind = VectorBinding::Kind;
    Anim clip;
    auto add = [&](Kind kind, uint64_t key, uint32_t field, float x) {
        clip.vectors.push_back({{kind, key, field, UINT32_MAX, UINT32_MAX, {x,0,0,0}}, {}});
    };
    add(Kind::UV, 7, 1, 2);
    add(Kind::UV, 7, 4, -.25f);
    add(Kind::Cloud, 0x100000007ull, 6, 0);
    add(Kind::Cloud, 0x100000007ull, 4, .3f);
    add(Kind::Cloud, 7, 9, 1.5f);
    castlemist::model::MaterialFrame frame;
    frame.update(&clip, .2f);
    const castlemist::model::MaterialTarget mat{5, 0, {{7,2}}};
    CHECK_FALSE(frame.uniform(mat, 0, "TexTransform0A").has_value());
    CHECK_EQ(frame.uniform(mat, 0, "TexTransform2A").value()[0], 2.f);
    CHECK_EQ(frame.uniform(mat, 0, "TexTransform2B").value()[3], -.25f);
    CHECK_EQ(frame.emitter(0x100000007ull).frequency.value(), 0.f);
    CHECK_EQ(frame.emitter(0x100000007ull).color[3], .3f);
    CHECK_EQ(frame.emitter(7).scale, 1.5f);
    CHECK_FALSE(frame.emitter(7).frequency.has_value());
    frame.update(nullptr, 0);
    CHECK_EQ(frame.emitter(7).scale, 1.f);
    CHECK_EQ(frame.emitter(0x100000007ull).color[3], 1.f);
}

CM_TEST(model, legacy_geometry_names_packed_vertices_and_exact_schema) {
    using namespace castlemist::model;
    const auto doc = json::parse(R"({
        "fileTypes":{"MODL":{"GEOM":{"0":"Geometry"}}},
        "strucTabs":{"SKEL":[{"usedBy":["PHYS"],"versions":{"2":"SceneFileSkeletonV2"}}]},
        "types":{
            "Geometry":{"fields":[{"name":"meshes","kind":"ptr_array_ptr","element":{"struct":"Mesh"}}]},
            "Mesh":{"fields":[{"name":"boneNames","kind":"array_ptr","element":"char_ptr"},
                              {"name":"geometry","kind":"ptr","target":{"struct":"Buffer"}}]},
            "Buffer":{"fields":[{"name":"verts","kind":"struct","type":"Vertices"}]},
            "Vertices":{"fields":[{"name":"vertexCount","kind":"dword"},{"name":"mesh","kind":"struct","type":"Raw"}]},
            "Raw":{"fields":[{"name":"fvf","kind":"dword"},{"name":"vertices","kind":"array_ptr","element":"byte"}]}
        }
    })");
    CHECK(castlemist::schema::chunk_type(doc,"MODL","SKEL","2").empty());
    std::vector<uint8_t> data(116);
    auto put = [&](size_t offset, uint32_t value) { std::memcpy(&data[offset], &value, 4); };
    std::memcpy(data.data(), "PF", 2);
    data[2]=1; data[6]=12;
    std::memcpy(&data[8], "MODLGEOM", 8);
    put(16, uint32_t(data.size()-20)); data[22]=16;
    put(28,1); put(32,4); put(36,4); // mesh at 40
    put(40,2); put(44,8); put(48,24); // two names, buffer at 72
    std::memcpy(&data[60], "bone:Head", 9);
    put(52,8); // second name null
    put(72,1); put(76,0x14000010); put(80,14); put(84,8);
    put(92,0x40003c00); data[97]=0x42; // half3 (1,2,3)
    put(98,0x00ff8080); put(102,0x80402010);
    Extractor reader(data,doc);
    auto model = reader.extract();
    CHECK_EQ(model.meshes.size(), 1u);
    const auto& mesh = model.meshes.front();
    CHECK_EQ(mesh.boneBindings.size(), 2u);
    CHECK_EQ(mesh.boneBindings.front(), tokenizeBoneName("Head"));
    CHECK_EQ(mesh.boneBindings.back(), 0u);
    CHECK(reader.extractGeosetsRaw().at(0).boneBindings == mesh.boneBindings);
    const auto& v = mesh.vertices.at(0);
    CHECK(v.px == 1 && v.py == 2 && v.pz == 3 && v.nz == 1);
    CHECK_EQ(v.rgba, 0x80102040u);
    data[20]=2;
    CHECK(Extractor(data,doc).extract().meshes.empty());
}

CM_TEST(model, null_rigid_binding_requires_a_matching_enclosing_prop) {
    using namespace castlemist::model;
    std::vector<GeosetRaw> meshes(2);
    auto& child = meshes[0];
    auto& tray = meshes[1];
    tray.meshName = tokenizeBoneName("Tray");
    tray.boneBindings = {tray.meshName};
    tray.maxB[0] = 2;
    child.maxB[0] = 1;
    child.boneBindings = {0};
    for (const char* name : {"TraySnack", "TraySnck"}) {
        child.meshName = tokenizeBoneName(name);
        CHECK_EQ(bindingToken(child, 0, meshes), tray.meshName);
    }
    child.maxB[0] = 3;
    CHECK_EQ(bindingToken(child, 0, meshes), 0u);
    child.maxB[0] = 1;
    child.materialIndex = 1;
    CHECK_EQ(bindingToken(child, 0, meshes), 0u);
    child.materialIndex = 0;
    child.fvf = 0x10087;
    CHECK_EQ(bindingToken(child, 0, meshes), 0u);
    child.fvf = 0x10081;
    child.meshName = tokenizeBoneName("Other");
    CHECK_EQ(bindingToken(child, 0, meshes), 0u);
    child.meshName = tokenizeBoneName("TraySnack");
    child.boneBindings = {123};
    CHECK_EQ(bindingToken(child, 0, meshes), 123u);
}

// GW2 packs short lowercase names into a token32 base-23 (no j/q/z) with a
// 0x30000000 bias -- `Token::Decode`, sub_140E3B360. These three are read
// straight out of AMAT 19896's techniques[].quality, so they pin the decoder to
// real archive data rather than to a re-derivation of the same arithmetic.
CM_TEST(amat, decodes_real_quality_tokens_to_their_names) {
    CHECK(decodeToken23(805394902u) == "high");
    CHECK(decodeToken23(881522146u) == "medium");
    CHECK(decodeToken23(805317257u) == "low");
}

// The top tier is the one case where the decoded name is NOT the word. `a` is
// base-23 digit 0, and the decode loop runs while `v != 0`, so a trailing `a`
// contributes nothing to the token and cannot come back out: the ultra
// technique's token decodes to "ultr". This is a property of the engine's own
// Token::Decode, not of our port -- which is exactly why
// `BgfxShader_BuildPasses` switches on the first character alone. Pinning it
// here so nobody "fixes the typo" back to a full-word compare.
CM_TEST(amat, ultra_quality_token_decodes_without_its_trailing_a) {
    CHECK(decodeToken23(805510811u) == "ultr");
    CHECK(decodeToken23(805510811u) != "ultra");
}

// techniques[] are quality LEVELS, not passes. A viewer has no graphics-settings
// slider, so selection takes the best tier the AMAT offers -- which only works if
// the ranking is strictly ordered.
CM_TEST(amat, ranks_quality_tiers_in_order) {
    const int low = amatQualityRank(805317257u);
    const int medium = amatQualityRank(881522146u);
    const int high = amatQualityRank(805394902u);
    const int ultra = amatQualityRank(805510811u);

    CHECK(low < medium);
    CHECK(medium < high);
    CHECK(high < ultra);

    // The regression this pins: ranking by full-word compare left `ultra` at 0,
    // below `low`. The tier filter keeps only best-rank candidates, so every
    // 4-technique AMAT silently drew its `high` shader and the quality cap of 4
    // was unreachable -- 18 of 63 materials measured, 0 of them selecting 4.
    CHECK_EQ(ultra, 4);

    // An unrecognised token must stay usable but never outrank a real tier,
    // otherwise one odd AMAT would drag selection down to its worst shader.
    CHECK(amatQualityRank(0u) < low);
}

// A token the pass does not carry walks a hardcoded remap chain and then lands on
// the default. Every chain has to terminate: `extractAmat` bounds the walk, but a
// remap that returned its own input would still burn the whole budget.
CM_TEST(amat, effect_token_remap_chain_terminates_at_the_default) {
    CHECK_EQ(kAmatDefaultEffectToken, 183330ull);

    // An arbitrary token is not in the chain -> straight to the default.
    CHECK_EQ(amatRemapEffectToken(0x0B58860Full), kAmatDefaultEffectToken);

    // The three known chain entries each hop somewhere else first, and that hop
    // must itself resolve to the default rather than loop.
    for (uint64_t start : {0x1481311ECull, 0x1779028991ECull, 0x2C26C0B64F711ECull}) {
        const uint64_t next = amatRemapEffectToken(start);
        CHECK(next != start);
        CHECK(next != kAmatDefaultEffectToken);          // it really is a hop
        CHECK_EQ(amatRemapEffectToken(next), kAmatDefaultEffectToken);
    }

    // The default maps to itself, which is what stops the walk.
    CHECK_EQ(amatRemapEffectToken(kAmatDefaultEffectToken), kAmatDefaultEffectToken);
}

CM_TEST(model, terrain_resolves_nul_padded_chunk_names_at_both_pointer_widths) {
    using nlohmann::json;
    // Minimal schema matching the fields consumed by parseTerrain. The real
    // schema is still supplied by the executable dump, not a static override.
    const auto tpl = json::parse(R"({"fileTypes":{"mapc":{"trn":{"14":"Terrain"}}},
        "types":{"Terrain":{"fields":[{"name":"dims","kind":"dword2"},
        {"name":"heightMapArray","kind":"array_ptr","element":"float"}]}}})");
    for (size_t ptr : {4u, 8u}) {
        const size_t root = 28, samples = root + 12 + ptr;
        std::vector<uint8_t> b(samples + 16);
        auto put = [&](size_t at, uint64_t val, size_t n = 4) {
            for (size_t i = 0; i < n; ++i) b.at(at + i) = uint8_t(val >> (8*i));
        };
        std::memcpy(b.data(), "PF", 2);
        put(2, ptr == 8 ? 5 : 1, 2); put(6, 12, 2);
        std::memcpy(b.data() + 8, "mapctrn", 7); // trn followed by NUL
        put(16, b.size() - 20); put(20, 14, 2); put(22, 16, 2);
        put(root, 1); put(root + 4, 1); put(root + 8, 4);
        put(root + 12, samples - (root + 12), ptr);
        const float heights[] = {1.f, 2.f, 3.f, 4.f};
        std::memcpy(b.data() + samples, heights, sizeof(heights));
        const auto terrain = castlemist::model::Extractor(b, tpl).parseTerrain();
        CHECK(terrain.present);
        CHECK_EQ(terrain.dimX, 1u);
        CHECK_EQ(terrain.dimY, 1u);
        CHECK_EQ(terrain.heights.size(), 4u);
        CHECK_EQ(terrain.heights.back(), 4.f);
    }
}

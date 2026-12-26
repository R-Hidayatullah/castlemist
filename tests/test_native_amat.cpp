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

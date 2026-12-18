/// @file
/// @brief Self-checks for the ported client logic.
///
/// These assert against values taken from the binary and from real archive
/// content, not against the ports' own output. Run it before trusting a change
/// to gr_fvf.h / gr_token.h / amat_effect.cpp / bgfx_draw.cpp.
///
/// Build the gw2bgfx_selftest CMake target.

#include <cstdio>
#include <cstdlib>

#include "amat_effect.h"
#include "amat_load.h"
#include "bgfx_draw.h"
#include "castlemist/format/dds.h"
#include "gr_fvf.h"
#include "gr_token.h"

using namespace gw2bgfx;

static int g_fail = 0;

#define CHECK(expr, ...)                                                       \
    do {                                                                       \
        if (!(expr)) {                                                         \
            std::printf("FAIL %s:%d  " #expr "\n      ", __FILE__, __LINE__);   \
            std::printf(__VA_ARGS__);                                          \
            std::printf("\n");                                                 \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

// ---------------------------------------------------------------------------
// Token -- base 23, alphabet "abcdefghiklmnopvrstuwxy"
// ---------------------------------------------------------------------------
static void testToken() {
    // Engine-global shader params, decoded in the client and recorded in
    // docs/research/gw2-uniform-hash.md.
    CHECK(tokenDecode32(0x8D43A284) == "grblcol", "got '%s'", tokenDecode32(0x8D43A284).c_str());
    CHECK(tokenDecode32(0xC04DF0F8) == "grbldir", "got '%s'", tokenDecode32(0xC04DF0F8).c_str());
    CHECK(tokenDecode32(0x3482C79B) == "grblsm",  "got '%s'", tokenDecode32(0x3482C79B).c_str());
    CHECK(tokenDecode32(0x3D55A0CC) == "grblsmb", "got '%s'", tokenDecode32(0x3D55A0CC).c_str());
    CHECK(tokenDecode32(0x368C09EC) == "grsmbs",  "got '%s'", tokenDecode32(0x368C09EC).c_str());

    // A technique quality token: 805394902 -> "high".
    CHECK(tokenDecode32(805394902u) == "high", "got '%s'", tokenDecode32(805394902u).c_str());
    CHECK(amatQualityOf(805394902u) == kQualityHigh, "quality rank wrong");

    // MODL material constants from model 143917.
    CHECK(tokenDecode32(0xBEF8FD7F) == "gloover", "got '%s'", tokenDecode32(0xBEF8FD7F).c_str());
    CHECK(tokenDecode32(0x3F45CA1E) == "gloptrb", "got '%s'", tokenDecode32(0x3F45CA1E).c_str());
    CHECK(tokenDecode32(0x54731015) == "glofade", "got '%s'", tokenDecode32(0x54731015).c_str());
    CHECK(tokenDecode32(0x894BBFD5) == "addnscl", "got '%s'", tokenDecode32(0x894BBFD5).c_str());

    // Canonical spellings round-trip through the numeric token.
    const uint32_t kRoundTrip[] = {0x8D43A284, 0xC04DF0F8, 805394902u, 0xBEF8FD7F, 0x894BBFD5};
    for (uint32_t t : kRoundTrip)
        CHECK(tokenEncode32(tokenDecode32(t)) == t, "round trip failed for 0x%08X", t);

    const uint32_t layer = 0x30453DAC;
    CHECK(tokenEncode32("layera") == layer && tokenEncode32("layer") == layer,
          "trailing a must share the canonical token");
    std::vector<BgfxBlobUniform> uniforms{{"layera", 2, 1, 432, 1},
                                          {"ss0", 0x20, 1, 0, 1},
                                          {"layerb", 2, 1, 416, 1}};
    pairConstantTokens(uniforms, {layer, tokenEncode32("layerb")});
    CHECK(uniforms[0].constantToken == layer && uniforms[0].regIndex == 432 &&
          uniforms[1].constantToken == 0 && uniforms[2].constantToken == tokenEncode32("layerb"),
          "AMAT constant tokens must skip samplers");
    pairConstantTokens(uniforms, {tokenEncode32("other"), tokenEncode32("layerb")});
    CHECK(uniforms[0].constantToken == tokenEncode32("other"), "explicit metadata takes priority");
    pairConstantTokens(uniforms, {tokenEncode32("other")});
    CHECK(uniforms[0].constantToken == layer, "incomplete metadata must fall back to numeric names");
}

static void testDds() {
    using namespace castlemist::dds;
    std::vector<uint8_t> bytes(128 + 24 + 4);
    auto put = [&](size_t offset, uint32_t value) {
        for (size_t i = 0; i < 4; ++i) bytes[offset + i] = uint8_t(value >> (i * 8));
    };
    put(0, 0x20534444);
    put(4, 124);
    put(8, 0x8);
    put(12, 2);
    put(16, 2);
    put(20, 12); // two BGRA pixels and four bytes of row padding
    put(28, 2);
    put(76, 32);
    put(80, 0x41);
    put(88, 32);
    put(92, 0x00ff0000);
    put(96, 0x0000ff00);
    put(100, 0x000000ff);
    put(104, 0xff000000);
    put(128, 0x3fff0000); // red with explicit alpha
    put(132, 0x800000ff); // blue with explicit alpha
    put(140, 0xff00ff00); // green on the next row
    put(152, 0x120000ff); // blue in mip 1

    auto texture = parse_texture_2d(bytes);
    CHECK(has_signature(bytes) && texture && texture->mips.size() == 2, "two valid DDS mips");
    if (texture && texture->mips.size() == 2) {
        CHECK((rgba8_mip(bytes, *texture, 0) ==
               std::vector<uint8_t>{255, 0, 0, 63, 0, 0, 255, 128, 0, 255, 0, 255, 0, 0, 0, 0}),
              "BGRA swizzle, row padding and alpha");
        CHECK((rgba8_mip(bytes, *texture, 1) == std::vector<uint8_t>{0, 0, 255, 18}),
              "lower mip must start after the padded top-level rows");
    }
    put(80, 0x40); // Leave the mask and X bytes set. The alpha flag controls opacity.
    texture = parse_texture_2d(bytes);
    CHECK(texture && texture->force_opaque && rgba8_mip(bytes, *texture, 1)[3] == 255,
          "unused X bytes must sample as opaque");
    CHECK(!parse_texture_2d(std::span(bytes).first(bytes.size() - 1)), "reject truncated lower mip");
    put(20, 4);
    CHECK(!parse_texture_2d(bytes), "reject a pitch smaller than a row");

    put(8, 0x80000); // BC dwPitchOrLinearSize describes the top level's size.
    put(12, 4);
    put(16, 4);
    put(20, 8);
    put(80, 0x4);
    put(84, 0x31545844); // DXT1
    bytes.resize(128 + 16);
    texture = parse_texture_2d(bytes);
    CHECK(texture && texture->block_compressed && texture->mips.size() == 2 &&
          texture->mips[0].row_pitch == 8 && texture->mips[1].offset == 136 &&
          texture->mips[1].row_pitch == 8, "BC1 mips use block rows even below 4x4");
}

// ---------------------------------------------------------------------------
// GrFvf
// ---------------------------------------------------------------------------
static void testFvf() {
    // The client asserts DDI_STRIDE(fvf) == layout.getStride() at
    // BgfxBuffer.cpp:755. Check that on the fvfs real content actually uses --
    // 0x30081 and 0x70081 are jade-tech model 291977's (packed tangent frame
    // plus 2 and 3 half-precision UV channels).
    const uint32_t kRealFvfs[] = {
        0x00000101, // position + 1 float UV                        (simplest)
        0x00030081, // position + tangent frame + 2 half UVs        (291977)
        0x00070081, // position + tangent frame + 3 half UVs        (291977)
        0x00000187, // position + weights + group + tangent frame + 1 float UV
        0x0003008F, // the above skinned, with half UVs
    };
    for (uint32_t fvf : kRealFvfs) {
        bgfx::VertexLayout layout = grFvfBuildVertexLayout(fvf);
        CHECK(grFvfStrideMatches(fvf, layout),
              "fvf 0x%08X: DDI stride %u != layout stride %u",
              fvf, grFvfDdiStride(fvf), layout.getStride());
    }

    // Spot-check the two strides independently of each other.
    CHECK(grFvfDdiStride(0x00030081) == 32, "got %u", grFvfDdiStride(0x00030081));
    CHECK(grFvfDdiStride(0x00070081) == 36, "got %u", grFvfDdiStride(0x00070081));

    // Texcoord counts are highestSetBit-based, not popcount: the client relies
    // on the channels being contiguous from bit 8 / bit 16 upward.
    CHECK(grFvfTexCoordCountF32(0x00000000) == 0, "empty must be 0");
    CHECK(grFvfTexCoordCountF32(0x00000100) == 1, "got %u", grFvfTexCoordCountF32(0x00000100));
    CHECK(grFvfTexCoordCountF32(0x0000FF00) == 8, "got %u", grFvfTexCoordCountF32(0x0000FF00));
    CHECK(grFvfTexCoordCountF16(0x00030000) == 2, "got %u", grFvfTexCoordCountF16(0x00030000));
    CHECK(grFvfTexCoordCountF16(0x00FF0000) == 8, "got %u", grFvfTexCoordCountF16(0x00FF0000));

    // Element order is the byte order. Position must be first, and a packed
    // tangent frame must expand to three separate 4-byte attributes.
    bgfx::VertexLayout l = grFvfBuildVertexLayout(0x00030081);
    CHECK(l.getOffset(bgfx::Attrib::Position)  == 0,  "position not at 0");
    CHECK(l.getOffset(bgfx::Attrib::Normal)    == 12, "normal at %u", l.getOffset(bgfx::Attrib::Normal));
    CHECK(l.getOffset(bgfx::Attrib::Tangent)   == 16, "tangent at %u", l.getOffset(bgfx::Attrib::Tangent));
    CHECK(l.getOffset(bgfx::Attrib::Bitangent) == 20, "bitangent at %u", l.getOffset(bgfx::Attrib::Bitangent));
    CHECK(l.getOffset(bgfx::Attrib::TexCoord0) == 24, "uv0 at %u", l.getOffset(bgfx::Attrib::TexCoord0));
    CHECK(l.getOffset(bgfx::Attrib::TexCoord1) == 28, "uv1 at %u", l.getOffset(bgfx::Attrib::TexCoord1));
    CHECK(l.has(bgfx::Attrib::Color0) == false, "colour must be absent");
}

// ---------------------------------------------------------------------------
// Vertex shader variant, from the mesh draw loop
// ---------------------------------------------------------------------------
static void testVsVariant() {
    CHECK(vsVariantFromMeshFlags(0,     0, false) == kVsPlain,           "plain");
    CHECK(vsVariantFromMeshFlags(0,     0, true)  == kVsPlainInstanced,  "plain+instanced");
    CHECK(vsVariantFromMeshFlags(0x80,  0, false) == kVsFlag80,          "0x80");
    CHECK(vsVariantFromMeshFlags(0x80,  0, true)  == kVsFlag80Instanced, "0x80+instanced");
    // Weights|indices (0x2|0x4) wins over 0x80, because the client tests it
    // first -- and this is the branch that reaches the shader reading `grbones`.
    CHECK(vsVariantFromMeshFlags(0x86,  0, false) == kVsSkinned,         "skinned");
    // A real skinned geoset's FVF must land on the skinned feed, not on 0x80's:
    // fvf 0x00010087 is POSITION|WEIGHTS|GROUP|TANGENT_FRAME|texcoord, and every
    // rigged model in the archive looks like this.
    CHECK(vsVariantFromMeshFlags(0x00010087u, 0, false) == kVsSkinned,   "real skinned fvf");
    // ...unless the surface's own 0x2 vetoes it, which drops it to 0x80's feed.
    CHECK(vsVariantFromMeshFlags(0x86,  2, false) == kVsFlag80,          "veto -> 0x80");
}

// ---------------------------------------------------------------------------
// Draw state
// ---------------------------------------------------------------------------
static void testDrawState() {
    GrSurfaceState surf;

    // Write mask: plain colour effect writes RGBA.
    CHECK(grWriteMask(0x1, 0) == (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A), "plain mask");
    // 0x4000 = no alpha write -> RGB only. This is the flag that made a real
    // frame's blended draws all use mask 7, not the blending itself.
    CHECK(grWriteMask(0x4001, 0) == BGFX_STATE_WRITE_RGB, "no-alpha mask");
    // 0x4 = depth-only pass -> nothing at all.
    CHECK(grWriteMask(0x4, 0) == 0, "depth-only mask");
    // 0x8 = no RGB, alpha only.
    CHECK(grWriteMask(0x8, 0) == BGFX_STATE_WRITE_A, "alpha-only mask");
    // The surface's own flags reach the same result independently.
    CHECK(grWriteMask(0, 0x400) == BGFX_STATE_WRITE_RGB, "surface no-alpha");
    CHECK(grWriteMask(0, 0x800) == BGFX_STATE_WRITE_A,   "surface no-rgb");

    // Cull: shaderPassFlags bit 0 = CCW, bit 1 = CW. (Older notes read bit 0
    // as "opaque"; it is the cull mode, set in the pass builder.)
    CHECK(grCullState(0x1, 0) == BGFX_STATE_CULL_CCW, "cull ccw");
    CHECK(grCullState(0x2, 0) == BGFX_STATE_CULL_CW,  "cull cw");
    CHECK(grCullState(0x1, 0, /*mirrored=*/true) == BGFX_STATE_CULL_CW, "mirrored swap");
    // A shader-level flag overrides the effect's.
    CHECK(grCullState(0x1, kShaderCullCw) == BGFX_STATE_CULL_CW,   "shader cw wins");
    CHECK(grCullState(0x1, kShaderCullNone) == 0,                  "shader none wins");

    // Depth: pass 0 lays depth down with LEQUAL, later passes match with EQUAL.
    GrDrawState p0 = grComputeDepthState(0, 0x1, surf);
    CHECK((p0.state & BGFX_STATE_DEPTH_TEST_MASK) == BGFX_STATE_DEPTH_TEST_LEQUAL, "pass0 leq");
    CHECK((p0.state & BGFX_STATE_WRITE_Z) != 0, "pass0 writes z");
    GrDrawState p1 = grComputeDepthState(1, 0x1, surf);
    CHECK((p1.state & BGFX_STATE_DEPTH_TEST_MASK) == BGFX_STATE_DEPTH_TEST_EQUAL, "pass1 eq");

    // 0x40 = translucent: still tests, stops writing.
    GrDrawState tr = grComputeDepthState(0, 0x41, surf);
    CHECK((tr.state & BGFX_STATE_WRITE_Z) == 0, "translucent must not write z");
    // 0x20 = depth test off entirely.
    GrDrawState nz = grComputeDepthState(0, 0x21, surf);
    CHECK((nz.state & BGFX_STATE_DEPTH_TEST_MASK) == 0, "depth test must be off");

    // The decal-family material tokens pull toward the camera.
    surf.materialToken = 0x48A635447ull;
    CHECK(grComputeDepthState(0, 0x1, surf).depthBias == 65.0f, "decal bias");
    surf.materialToken = 0;
    CHECK(grComputeDepthState(0, 0x8001, surf).depthBias == -65.0f, "push bias");

    // Full composition: the effect's renderState must survive into the state
    // word, and the write mask must NOT be left at zero.
    AmatEffect eff;
    eff.shaderPassFlags = 0x4001;
    eff.renderState = 0x0000000006565000ull;  // the alpha-blend word seen in real AMATs
    GrSurfaceState s2;
    GrDrawState composed = grComposeDrawState(eff, 0, s2);
    CHECK((composed.state & eff.renderState) == eff.renderState, "renderState lost");
    CHECK((composed.state & BGFX_STATE_WRITE_RGB) != 0, "colour write mask was zeroed");
    CHECK((composed.state & BGFX_STATE_CULL_CCW) != 0, "cull from passFlags bit 0");

    // Two-sided suppresses the cull bits.
    s2.materialFlags = 0x4000;
    CHECK((grComposeDrawState(eff, 0, s2).state & BGFX_STATE_CULL_MASK) == 0, "two-sided");
}

// ---------------------------------------------------------------------------
// Effect selection
// ---------------------------------------------------------------------------
static void testEffectSelection() {
    AmatPackage pkg;
    pkg.shaders.resize(8);

    AmatTechnique tech;
    tech.quality = 805394902u;   // "high"
    tech.passes.resize(2);

    auto makeEffect = [](uint64_t token, uint32_t ps) {
        AmatEffect e;
        e.token = token;
        e.pixelShaderIndex = ps;
        e.vertexShaderVariants.push_back({kVsPlain, 1});
        e.vertexShaderVariants.push_back({kVsSkinned, 2});
        e.vertexShaderVariants.push_back({kVsFlag80, 3});
        return e;
    };

    const uint64_t kMatToken = 0x1234500001ull;
    tech.passes[0].effects.push_back(makeEffect(AmatTokenChain::kDefault, 3));
    tech.passes[0].effects.push_back(makeEffect(kMatToken, 4));
    tech.passes[1].effects.push_back(makeEffect(AmatTokenChain::kDefault, 5));
    pkg.techniques.push_back(tech);

    CHECK(amatSelectTechnique(pkg, kQualityHigh) == 0, "technique pick");

    // The material's own token wins over the default, even though the default
    // appears first in the effect list.
    AmatSelection s = amatSelectEffect(pkg, 0, 0, kMatToken, kVsPlain);
    CHECK(s.ok && s.pixelShaderIndex == 4, "material token should win");
    CHECK(s.matchedMaterialToken, "should report a real token match");

    // An unknown token falls back to the default -- on pass 0 only.
    AmatSelection d0 = amatSelectEffect(pkg, 0, 0, 0xDEADBEEFull, kVsPlain);
    CHECK(d0.ok && d0.pixelShaderIndex == 3, "pass 0 default fallback");
    CHECK(!d0.matchedMaterialToken, "default is not a token match");

    // On a later pass the client draws nothing instead. Substituting the
    // default here would render geometry the game never draws.
    AmatSelection d1 = amatSelectEffect(pkg, 0, 1, 0xDEADBEEFull, kVsPlain);
    CHECK(!d1.ok, "pass 1 must NOT fall back to the default");

    // The remap chain: kRemapFrom0 must find kRemapTo0.
    tech.passes[0].effects.push_back(makeEffect(AmatTokenChain::kRemapTo0, 6));
    pkg.techniques[0] = tech;
    AmatSelection r = amatSelectEffect(pkg, 0, 0, AmatTokenChain::kRemapFrom0, kVsPlain);
    CHECK(r.ok && r.pixelShaderIndex == 6, "remap chain");

    // The client's retry is on the raw ids: 4 degrades to 2, everything else to
    // 0 (BgfxShader_FindVsVariant, `v7 = 2; if (a1 != 4) v7 = 0;`).
    AmatSelection v = amatSelectEffect(pkg, 0, 0, kMatToken, kVsFlag80Instanced);
    CHECK(v.ok && v.variant == kVsFlag80, "4 must degrade to 2, got %u", v.variant);

    // And an absent SKINNED request degrades all the way to the plain feed, not
    // to 2 -- so an effect with no variant 1 simply draws unskinned, which is
    // what the client does too.
    AmatEffect noSkin;
    noSkin.token = kMatToken;
    noSkin.pixelShaderIndex = 7;
    noSkin.vertexShaderVariants.push_back({kVsPlain, 1});
    noSkin.vertexShaderVariants.push_back({kVsFlag80, 3});
    AmatTechnique t2 = tech;
    t2.passes[0].effects.clear();
    t2.passes[0].effects.push_back(noSkin);
    pkg.techniques[0] = t2;
    AmatSelection ns = amatSelectEffect(pkg, 0, 0, kMatToken, kVsSkinned);
    CHECK(ns.ok && ns.variant == kVsPlain, "absent skinned -> plain, got %u", ns.variant);
}

int main() {
    testToken();
    testDds();
    testFvf();
    testVsVariant();
    testDrawState();
    testEffectSelection();

    if (g_fail == 0) std::printf("gw2bgfx selftest: all checks passed\n");
    else             std::printf("gw2bgfx selftest: %d FAILED\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}

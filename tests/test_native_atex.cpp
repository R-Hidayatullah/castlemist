/// @brief ATEX header, block surface and mip-chain regression tests (no GPU).
#include "test_framework.h"
#include "castlemist/native/gw2_atex.hpp"
#include <vector>

namespace {
std::vector<uint8_t> rectangular_texture() {
    // 8x4 DXT1: red then green, endpoints plane then selectors plane.
    return {'A','T','E','X','D','X','T','1',8,0,4,0,
            24,0,0,0,0,0,0,0,
            0,0xF8,0,0xF8, 0xE0,7,0xE0,7, 0,0,0,0, 0,0,0,0};
}
template<class Fn> bool rejected(Fn&& fn) {
    try { fn(); } catch (const std::runtime_error&) { return true; }
    return false;
}
}

CM_TEST(atex, rectangular_axes_and_planes) {
    using namespace castlemist::atex;
    auto b = rectangular_texture(); auto t = parse(b.data(), b.size());
    CHECK(t.complete); CHECK_EQ(t.width, 8); CHECK_EQ(t.height, 4);
    CHECK_EQ(t.mips.size(), size_t(1));
    const std::vector<uint8_t> blocks{0,0xF8,0,0xF8,0,0,0,0,0xE0,7,0xE0,7,0,0,0,0};
    CHECK_EQ(t.mips[0].surface, blocks);
    auto im = decode(t);
    for (int y=0; y<4; ++y) for (int x=0; x<8; ++x) {
        const uint8_t* p = im.rgba.data() + (y*8+x)*4;
        CHECK_EQ(int(p[0]), x<4 ? 255 : 0); CHECK_EQ(int(p[1]), x<4 ? 0 : 255);
        CHECK_EQ(int(p[2]), 0); CHECK_EQ(int(p[3]), 255);
    }
}

CM_TEST(atex, masked_magic_preserves_metadata_and_pixels) {
    using namespace castlemist::atex;
    auto b = rectangular_texture(); const auto base = parse(b.data(), b.size());
    for (const uint8_t first : {'A','C','E','G'}) {
        b[0]=first; b[3]='P'; auto t=parse(b.data(), b.size());
        CHECK_EQ(std::string(t.magic,4), std::string(b.begin(),b.begin()+4));
        CHECK_EQ(t.container_flags, uint32_t(2 + ((first&2)*4) + ((first&4)?16:0)));
        CHECK_EQ(t.mips[0].surface, base.mips[0].surface);
        CHECK_EQ(decode(t).rgba, decode(base).rgba);
    }
    b[0]='B'; CHECK(rejected([&] { (void)parse(b.data(),b.size()); }));
}

CM_TEST(atex, surface_bounds_checked) {
    using namespace castlemist::atex;
    std::vector<uint8_t> b(8,0);
    CHECK_EQ(decode_surface(22,b.data(),b.size(),3,2).rgba.size(),size_t(24));
    CHECK(rejected([&] { (void)decode_surface(22,b.data(),7,4,4); }));
    CHECK(rejected([&] { (void)decode_surface(26,b.data(),8,4,4); }));
    CHECK(rejected([&] { (void)decode_surface(22,nullptr,8,4,4); }));
    CHECK(rejected([&] { (void)decode_surface(22,b.data(),8,-1,4); }));
    CHECK(rejected([&] { (void)decode_surface(0,b.data(),8,4,4); }));
}

CM_TEST(atex, partial_mip_chain_requires_explicit_recovery) {
    using namespace castlemist::atex;
    auto b=rectangular_texture(); b[10]=8; b[12]=40; b.resize(52,0);
    b.insert(b.end(),{16,0,0,0,0,0,0,0,0,0,0,0}); // truncated 4x4 mip
    CHECK(rejected([&] { (void)parse(b.data(),b.size()); }));
    auto t=parse(b.data(),b.size(),true);
    CHECK(!t.complete); CHECK(!t.error.empty()); CHECK_EQ(t.mips.size(),size_t(1));
    CHECK_EQ(decode(t).rgba.size(),size_t(8*8*4));
    b.resize(12); CHECK(rejected([&] { (void)parse(b.data(),b.size()); }));
    b[8]=0; CHECK(rejected([&] { (void)parse(b.data(),b.size()); }));
}

CM_TEST(atex, dictionary_plane_exact_block) {
    using namespace castlemist::atex;
    std::vector<uint8_t> b{'A','T','E','X','D','X','T','1',4,0,4,0,44,0,0,0,0,2,0,0};
    // Four 8-byte dictionary entries, then one reference to entry 2.
    std::vector<uint8_t> stream(36,0);
    for (size_t i=0;i<32;++i) stream[i]=uint8_t(i);
    stream[32]=0x20;
    for (size_t i=0;i<stream.size();i+=4)
        b.insert(b.end(),{stream[i+3],stream[i+2],stream[i+1],stream[i]});
    auto t=parse(b.data(),b.size()); CHECK(t.complete);
    CHECK_EQ(t.mips[0].flags,0x200u);
    CHECK_EQ(t.mips[0].surface,std::vector<uint8_t>(stream.begin()+16,stream.begin()+24));
}

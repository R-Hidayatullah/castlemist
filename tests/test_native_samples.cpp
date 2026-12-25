/// @brief Optional regression against local DAT dumps; no game assets in Git.
#include "test_framework.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/gw2_atex.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace {
std::vector<uint8_t> read_sample(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("missing sample: " + path.string());
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
struct Sample {
    int id;
    size_t size;
    uint32_t crc;
    std::vector<uint32_t> mip_crc;
    uint32_t rgba_crc = 0;
};
}

CM_TEST(native_samples, dat_and_texture_regressions) {
    using namespace castlemist;
    const char* dir = std::getenv("GW2_TEST_DECODER_SAMPLES");
    if (!dir || !*dir) SKIP("set GW2_TEST_DECODER_SAMPLES to the local entry dumps");
    const std::filesystem::path root(dir);
    // CRCs pin the previously observed Castlemist outputs, NOT client oracles.
    // Base ID 16 is also compared byte-for-byte with supplied plaintext.
    const Sample samples[] = {
        {16,540537,0x191e204a,{}},
        {311,2001348,0x8e4d5daa,{}},
        {2864,17552,0xcd2f1c13,{0x1f3a28a7,0xa1f89a5,0xf9bd6a11,0x4859a761,0xadf9f938,0x27775914},0x4532cc79},
        {2907,2744,0x33944281,{0x42253335},0xfb9dcc19},
        {19950,733700,0x22ce2eb7,{0x80be6ff6},0x45aaccda},
        {120117,157064,0xfc81bb29,{0x97e6149b,0x2df2cf5d,0x583e0120,0x85cd75b9,0x47217d60,0xf460fd98,0x6bfb1565,0x2c50f3f1},0x7e89ea50},
        {167074,38968,0x969489c5,{0xae59ebfa},0xd7fca69f},
        {281146,314264,0x7dcac9b5,{0x5d27ac9d,0xcfe8042c,0x6727cd32,0xd151d8f1,0xe089161c,0x005a9f2c,0x7f129c50,0xf3528c5a},0x8659e06e},
    };
    for (const auto& s : samples) {
        auto raw = read_sample(root / ("compbaseid" + std::to_string(s.id) + ".bin"));
        auto decoded = cmp::decompress_entry(raw);
        CHECK_EQ(decoded.size(), s.size);
        CHECK_EQ(cmp::crc32c(decoded.data(), decoded.size()), s.crc);
        auto stripped = cmp::strip_crc32(raw);
        CHECK_EQ(cmp::decompress_method0(std::span<const uint8_t>(stripped).subspan(8), s.size), decoded);
        if (s.id == 16) CHECK_EQ(decoded, read_sample(root / "decompbaseid16.txt"));
        if (s.mip_crc.empty()) continue;
        auto texture = atex::parse(decoded.data(), decoded.size());
        CHECK(texture.complete);
        CHECK_EQ(texture.mips.size(), s.mip_crc.size());
        for (size_t i = 0; i < s.mip_crc.size(); ++i) {
            const auto& b = texture.mips[i].surface;
            CHECK_EQ(cmp::crc32c(b.data(), b.size()), s.mip_crc[i]);
        }
        if (s.id == 167074) {
            CHECK_EQ(std::string(texture.magic,4), std::string("CTEX"));
            CHECK_EQ(texture.container_flags, 8u);
        }
        const auto rgba = atex::decode(texture).rgba;
        CHECK_EQ(cmp::crc32c(rgba.data(), rgba.size()), s.rgba_crc);
    }
}

#include "test_framework.h"
#include "detail/hero_art.h"

#include <set>

using namespace castlemist::ui::hero_art;

namespace {
Image solid(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    Image img;
    img.rgba.resize(side * side * 4);
    for (size_t i = 0; i < img.rgba.size(); i += 4) {
        img.rgba[i] = r;
        img.rgba[i + 1] = g;
        img.rgba[i + 2] = b;
        img.rgba[i + 3] = a;
    }
    return img;
}
} // namespace

CM_TEST(hero_art, recovered_ids_are_unique) {
    const std::set<uint32_t> ids(std::begin(candidates), std::end(candidates));
    CHECK_EQ(ids.size(), size_t(34));
    CHECK(ids.contains(156293));
    CHECK(ids.contains(3126780));
    CHECK(!ids.contains(0));
}

CM_TEST(hero_art, row_pitch_and_alpha_are_preserved) {
    const uint8_t pixels[] = {255, 0, 0, 128, 9, 9, 9, 9,
                              0, 0, 255, 0};
    auto data = normalize(pixels, 1, 2, 8);
    CHECK_EQ(data.size(), size_t(side * side * 4));
    CHECK_EQ(int(data[0]), 255);
    CHECK_EQ(int(data[3]), 128);
    CHECK_EQ(int(data[(side - 1) * side * 4 + 2]), 255);
    CHECK_EQ(int(data[(side - 1) * side * 4 + 3]), 0);
    CHECK(normalize(pixels, 1, 2, 3).empty());
    CHECK(normalize(pixels, 2, 2, 8).empty());
    CHECK(normalize(pixels, 0, 2, 8).empty());
    CHECK(normalize(pixels, 2049, 1, 8196).empty());
}

CM_TEST(hero_art, alpha_composites_over_current_background) {
    const uint8_t clear[] = {255, 0, 0, 0};
    const uint8_t half[] = {255, 0, 0, 128};
    const uint8_t opaque[] = {0, 255, 0, 255};
    CHECK_EQ(over(0x0000ffu, clear), 0x0000ffu);
    CHECK_EQ(over(0x0000ffu, half), 0x80007fu);
    CHECK_EQ(over(0x0000ffu, opaque), 0x00ff00u);
}

CM_TEST(hero_art, icon_uses_recovered_anchor_and_keeps_full_art) {
    auto art = solid(255, 0, 0, 255);
    auto icon = solid(0, 255, 0, 255);
    auto pixels = compose(art, icon, 0x0000ffu);
    auto at = [&](unsigned x, unsigned y) { return pixels[y * side + x]; };
    CHECK_EQ(at(0, 0), 0xff0000u);
    CHECK_EQ(at(36, 37), 0xff0000u);
    CHECK_EQ(at(37, 37), 0x00ff00u);
    CHECK_EQ(at(90, 90), 0x00ff00u);
    CHECK_EQ(at(91, 90), 0xff0000u);
    CHECK_EQ(at(127, 127), 0xff0000u);
    pixels = compose({}, icon, 0x0000ffu);
    CHECK_EQ(at(15, 16), 0x0000ffu);
    CHECK_EQ(at(16, 16), 0x00ff00u);
    CHECK_EQ(at(112, 111), 0x0000ffu);
}

CM_TEST(hero_art, missing_or_invalid_art_does_not_hide_equipment) {
    Image invalid;
    invalid.rgba = {255, 0, 0, 255};
    auto pixels = compose(invalid, solid(0, 255, 0, 255), 0x102030u);
    CHECK_EQ(pixels.front(), 0x102030u);
    CHECK_EQ(pixels[64 * side + 64], 0x00ff00u);
    pixels = compose(invalid, {}, 0x102030u);
    CHECK_EQ(pixels.front(), 0x102030u);
    CHECK_EQ(pixels.back(), 0x102030u);
}

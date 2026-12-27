#include "test_framework.h"
#include "castlemist/extract/homestead_preview.h"
#include <sstream>

using namespace castlemist::extract;

CM_TEST(homestead, preview_preserves_existing_scene_and_transforms) {
    std::istringstream in("CMHOMESTEAD1 1596 3718508 215852 3\n"
                         "15 100 11 1 2 -3 0.1 0.2 0.3 2 1\n"
                         "15 100 11 3 4 -5 0 0 0 1 0\n"
                         "20 101 12 4 5 6 0 0 0 1 0\n");
    auto p = read_homestead_preview(in);
    CHECK_EQ(p.mapBaseId, 215852u);
    MapScene s;
    s.models.resize(2);
    s.modelFileIds = {0,100}; // synthetic collision, then shared static model
    s.instances.emplace_back();
    s.instances[0].layer = 2;
    append_homestead_instances(s, p);
    CHECK_EQ(s.homesteadDeclared, 3u);
    CHECK_EQ(s.homesteadLoaded, 2u);
    CHECK_EQ(s.homesteadPayloads, 1u);
    CHECK_EQ(s.instances.size(), size_t(3));
    CHECK_EQ(s.instances[0].layer, 2);
    CHECK_EQ(s.instances[1].model, 1);
    CHECK_EQ(s.instances[1].layer, kHomesteadPreviewLayer);
    CHECK_EQ(s.instances[2].layer, kHomesteadPreviewLayer);
    CHECK_EQ(s.instances[1].pos[2], -3.0f);
    CHECK_EQ(s.instances[1].rot[1], 0.2f);
    CHECK_EQ(s.instances[1].scale, 2.0f);
}

CM_TEST(homestead, preview_rejects_invalid_input) {
    for (const char* text : {
        "CMHOMESTEAD1 1596 3718508 215852 1\n15 100 11 0 0 0 0 0 0 0 0",
        "CMHOMESTEAD1 1596 3718508 215852 1\n15 100 11 nan 0 0 0 0 0 1 0",
        "CMHOMESTEAD1 1596 3718508 215852 1\n15 100 11 0 0 0 0 0 0 1",
        "CMHOMESTEAD1 1596 3718508 215852 0\ntrailing",
        "CMHOMESTEAD1 1596 3718508 215852 10001\n"}) {
        std::istringstream in(text);
        bool rejected = false;
        try { (void)read_homestead_preview(in); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
}

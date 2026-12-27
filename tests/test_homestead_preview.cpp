#include "test_framework.h"
#include "castlemist/extract/homestead_preview.h"
#include <sstream>

using namespace castlemist::extract;

CM_TEST(homestead, xml_keeps_order_transform_defaults_and_payloads) {
    auto preview = parse_homestead_xml("\xef\xbb\xbf" R"(<?xml version="1.0" encoding="UTF-8"?>
        <Decorations mapName="Comosus Isle" version="1" type="0" mapId="1596">
          <!-- duplicate models are separate instances -->
          <prop id="904" name="Roof" pos="-1358.890625 -575.031250 -1835.500000"
                rot="0.098175 0.000000 4.663302" scl="1.654762"/>
          <prop id="904" pos=" 1  2  +3 " rot="0 0 0"><payload pt="1" v="1">A &amp; B</payload></prop>
        </Decorations>)");
    CHECK_EQ(preview.mapId, 1596u);
    CHECK_EQ(preview.placements.size(), 2u);
    const auto& first = preview.placements.front();
    CHECK_EQ(first.id, 904u);
    CHECK_EQ(first.instance.pos[0], -1358.890625f);
    CHECK_EQ(first.instance.rot[2], 4.663302f);
    CHECK_EQ(first.instance.scale, 1.654762f);
    CHECK_FALSE(first.payload);
    CHECK(preview.placements.back().payload);
    CHECK_EQ(preview.placements.back().instance.scale, 1.0f);
    CHECK_EQ(preview.placements.back().instance.pos[2], 3.0f);
}

CM_TEST(homestead, xml_rejects_invalid_layouts_before_resolution) {
    auto rejects = [](const std::string& xml) {
        try { (void)parse_homestead_xml(xml); }
        catch (const std::runtime_error&) { return true; }
        return false;
    };
    const std::string root = "<Decorations version='1' mapId='1596'>";
    const std::string end = "</Decorations>";
    CHECK(rejects(root));
    CHECK(rejects("<Decorations version='2' mapId='1596'/>"));
    CHECK(rejects("<Decorations version='1' mapId='1596' type='1'/>"));
    CHECK(rejects("<Decorations version='1' mapId='0'/>"));
    CHECK(rejects("<!DOCTYPE Decorations>" + root + end));
    CHECK(rejects(root + end + root + end));
    CHECK(rejects(root + "<item/>" + end));
    CHECK(rejects(root + end + '\0' + "trailing"));
    for (const char* attrs : {
            "id='0' pos='1 2 3' rot='0 0 0'", "id='4294967296' pos='1 2 3' rot='0 0 0'",
            "id='1' pos='1 2 3'", "id='1' pos='1 2 3 4' rot='0 0 0'",
            "id='1' pos='1 2 NaN' rot='0 0 0'", "id='1' pos='1 2 3' rot='0 0 1e99'",
            "id='1' pos='1 2 3' rot='0 0 0' scl='0'", "id='1' pos='1 2 3' rot='0 0 0' scl='1x'"})
        CHECK(rejects(root + "<prop " + attrs + "/>" + end));
    auto many = root;
    for (size_t i = 0; i <= maxHomesteadPlacements; ++i)
        many += "<prop id='1' pos='1 2 3' rot='0 0 0'/>";
    CHECK(rejects(many + end));
}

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

#include "test_framework.h"

#include "detail/equipment.h"
#include "detail/particles.h"
#include "castlemist/render/model_renderer.h"
#include "detail/composite.h"
#include "castlemist/format/struct_template.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace view = castlemist::gw2bgfxview;
using view::Slot;

CM_TEST(model_textures, particle_joint_and_flipbook_start_are_respected) {
    ModelPreview model;
    model.joints.resize(2);
    model.joints[1].pos[0] = 42;
    model.clouds.resize(1);
    model.clouds[0].boneJoint = 0;
    model.clouds[0].emitterIndices = {0, 1};
    model.emitters.resize(2);
    model.emitters[0].boneJoint = 1;
    model.emitters[0].flipbook = {true, 4, 4, 8, 8, 0};
    castlemist::render::ParticleSystem fx;
    fx.init(model);
    CHECK_EQ(fx.origins[0].x, 42.0f);
    CHECK_EQ(fx.origins[1].x, 0.0f);
    castlemist::render::FxParticle p{};
    p.age = 0.25f;
    auto sprite = fx.sprite(p);
    CHECK_EQ(sprite.u0, 0.5f);
    CHECK_EQ(sprite.v0, 0.5f);
    CHECK_EQ(sprite.u1, 0.75f);
    CHECK_EQ(sprite.v1, 0.75f);
}

CM_TEST(character, color_preview_preserves_alpha_and_source_detail) {
    using view::detail::recolor;
    std::vector<uint8_t> pixels{255, 80, 90, 0, 0, 100, 127, 103};
    auto original = pixels;
    recolor(pixels, CLR_INVALID);
    CHECK(pixels == original);
    recolor(pixels, RGB(0, 128, 255));
    CHECK_EQ(pixels[0], 0);
    CHECK_EQ(pixels[1], 128);
    CHECK_EQ(pixels[2], 255);
    CHECK_EQ(pixels[3], 0);
    CHECK_EQ(pixels[6], 127);
    CHECK_EQ(pixels[7], 103);
    recolor(original, RGB(0, 128, 255), true);
    CHECK(original[1] < pixels[1]);
    CHECK_EQ(original[7], 103);
}

CM_TEST(character, wardrobe_tokens_resolve_to_the_active_race) {
    using namespace view::detail;
    CHECK(readCatalog({}).races.empty());
    CHECK_EQ(componentName(0x100b5816c9ee), std::string("normalmap"));
    CHECK(componentSlot(12) == Slot::Legs);
    CHECK_EQ(regionIndex(12), 1);
    CHECK_EQ(regionIndex(255), -1);
    Catalog catalog;
    catalog.races.resize(2);
    catalog.races[0].files.push_back({5, 400, 401, 23, 24, 8, 2});
    catalog.races[1].files.push_back({5, 400, 401, 43, 44, 8, 2});
    int race = 1;
    auto overlap = catalog.find(401, race);
    CHECK(overlap && overlap->normal == 44);
    CHECK(catalog.find(999, race) == nullptr);
}

CM_TEST(character, sockets_prefer_action_points_and_respect_handedness) {
    std::vector<castlemist::granny::PoseBone> rig{
        {"bone:WristR"}, {"actionpoint:LeftHand"}, {"actionpoint:RightHand"},
        {"actionpoint:RGripHand"}, {"actionpoint:LGripHand"}
    };
    CHECK_EQ(view::detail::socket_bone(rig, Slot::MainHand, false), 2);
    CHECK_EQ(view::detail::socket_bone(rig, Slot::OffHand, false), 1);
    CHECK_EQ(view::detail::socket_bone(rig, Slot::OffHand, true), 4);
    CHECK_EQ(view::detail::socket_bone(rig, Slot::Back, false), -1);
    CHECK_FALSE(view::detail::socket_slot(Slot::Chest));
    rig.resize(1);
    CHECK_EQ(view::detail::socket_bone(rig, Slot::MainHand, false), 0);
    CHECK_EQ(view::detail::socket_bone(rig, Slot::MainHand, true), -1);
}

CM_TEST(character, grip_origin_follows_socket_even_in_bind_pose) {
    castlemist::granny::PoseXform hand{{0,-1,0, 1,0,0, 0,0,1}, {10,20,30}};
    const float inverseGrip[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, -2,-4,-1,1};
    float m[16];
    view::detail::socket_matrix(inverseGrip, hand, m);
    for (int j = 0; j < 3; ++j)
        CHECK_NEAR(2*m[j] + 4*m[4+j] + m[8+j] + m[12+j], hand.pos[j], 1e-6);
    CHECK_NEAR(m[1], 1.0, 1e-6);
    hand.pos[0] += 10;
    view::detail::socket_matrix(nullptr, hand, m);
    CHECK_NEAR(m[12], 20.0, 1e-6);
}

namespace {
struct HiddenWindow {
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 640, 640,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ~HiddenWindow() {
        view::shutdown();
        if (hwnd) DestroyWindow(hwnd);
    }
};

std::vector<uint32_t> frame(const char* name) {
    view::render();
    view::request_frame();
    view::render();
    const auto& pixels = view::captured_frame();
    CHECK_EQ(pixels.size(), 640u * 640u);
    if (const char* prefix = std::getenv("GW2_TEST_FRAME_PREFIX")) {
        std::ofstream out(std::string(prefix) + name + ".bgra", std::ios::binary);
        out.write(reinterpret_cast<const char*>(pixels.data()), pixels.size() * 4);
    }
    return pixels;
}

int different(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    int count = 0;
    for (size_t i = 0; i < a.size(); ++i)
        if ((a[i] ^ b[i]) & 0xffffffu) ++count;
    return count;
}
} // namespace

CM_TEST(model_textures, prop_surfaces) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    // Stable file IDs for the cylinder, display case, pine, stonework,
    // branches and dock. Both preview paths should keep only detail meshes.
    struct Prop { uint32_t file; int meshes; };
    for (auto [file, meshes] : {Prop{3769964, 3}, {1011217, 4}, {73947, 2},
                                {3637603, 3}, {2598334, 2}, {909434, 3}}) {
        auto base = get_by_base_id(dat, file);
        if (!base) SKIP("prop model not present");
        CHECK(view::set_model(dat, base - 1, error));
        auto entry = extract_entry(dat, base - 1);
        CHECK(entry.model);
        CHECK_EQ(int(entry.model->meshes.size()), meshes);
        CHECK_EQ(view::base_draw_count(), meshes);
        if (file == 3769964) view::set_rotation_trim(0, 90, 0);
        else view::set_rotation_trim(180, 0, 0);
        if (file == 909434) view::orbit(-0.52f, 1.08f);
        view::zoom(file == 909434 ? 0.64f : 0.75f);
        auto name = std::to_string(file);
        auto pixels = frame(name.c_str());
        if (file == 73947) {
            // Exclude the clear colour and the all-black vegetation failure.
            CHECK(std::count_if(pixels.begin(), pixels.end(), [&](uint32_t pixel) {
                return ((pixel ^ pixels.front()) & 0xffffff) && (pixel & 0x00ffff00);
            }) > 1000);
        }
        if (file == 1011217 || file == 3769964) {
            int pane = file == 1011217 ? 2 : 1;
            view::set_base_draw_visible(pane, false);
            auto open = frame((name + "Open").c_str());
            CHECK(different(pixels, open) > 500);
            view::set_base_draw_visible(pane, true);
            if (file == 1011217) {
                // Hiding the rack behind the closed glass must affect the image.
                view::set_base_draw_visible(1, false);
                CHECK(different(pixels, frame("emptyCase")) > 5000);
            } else {
                // The middle of the cylinder should transmit the dark background.
                CHECK(((pixels[320 * 640 + 320] >> 8) & 255) < 128);
            }
        }
    }
}

CM_TEST(model_textures, standalone_archive_frames) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    for (uint32_t file : {2192199, 1674733, 1674811, 1674850}) {
        auto base = get_by_base_id(dat, file);
        CHECK(base != 0);
        CHECK(view::set_model(dat, base - 1, error));
        if (file == 2192199) {
            view::set_rotation_trim(180, 0, 0);
            view::zoom(0.67f);
        }
        auto pixels = frame(std::to_string(file).c_str());
        if (file == 2192199) {
            CHECK(view::uses_shader_time());
            CHECK_FALSE(view::is_playing());
            Sleep(90);
            auto later = frame("idleFire");
            CHECK(different(pixels, later) > 25);
            castlemist::render::set_show_effects(false);
            auto off = frame("noEffects");
            for (int i = 0; i < view::animation_count(); ++i) {
                view::set_animation(i);
                auto variant = frame(("forge" + std::to_string(i)).c_str());
                std::printf("Furnace %s, %d pixels changed\n", view::animation_name(i), different(off, variant));
            }
            view::set_animation(-1);
            castlemist::render::set_show_effects(true);
            CHECK(different(pixels, off) > 100);
            view::orbit(0.25f, -0.12f);
            frame("forgeOrbit");
        }
        CHECK(different(pixels, std::vector<uint32_t>(pixels.size(), pixels.front())) > 5000);
    }

    // Supplies has a distance proxy before the three damage states. Exercise
    // the original GEOM slots across the two independently decoded mesh lists.
    if (auto base = get_by_base_id(dat, 74329)) {
        auto entry = extract_entry(dat, base - 1);
        CHECK(entry.model);
        CHECK(view::set_model(dat, base - 1, error));
        const auto normal = frame("supplies");
        castlemist::model::MeshOverrides choices;
        for (const auto& mesh : entry.model->meshes)
            if (entry.model->visibility.rest.shown(mesh.visBone)) choices.meshes[mesh.sourceIndex] = false;
        view::set_mesh_overrides(choices);
        const auto hidden = frame("suppliesHidden");
        CHECK(different(normal, hidden) > 500);
        CHECK_EQ(different(hidden, std::vector<uint32_t>(hidden.size(), hidden.front())), 0);
        for (const auto& mesh : entry.model->meshes)
            if (!entry.model->visibility.rest.shown(mesh.visBone)) choices.meshes[mesh.sourceIndex] = true;
        view::set_mesh_overrides(choices);
        CHECK(different(hidden, frame("suppliesRevealed")) > 500);
        view::set_mesh_overrides({});
        CHECK_EQ(different(normal, frame("suppliesReset")), 0);
    }
}

CM_TEST(character, archive_shaders_render_equipped_and_animated_frames) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    const auto base = get_by_base_id(dat, 16120);
    CHECK(base != 0);
    CHECK(view::set_model(dat, base - 1, error));
    CHECK(view::skinned_draw_count() > 0);
    CHECK(view::animation_count() > 1);
    float trim[3];
    view::rotation_trim(trim);
    CHECK_NEAR(trim[0], 180.0f, 1e-6);
    view::zoom(0.78f);
    auto body = frame("base");
    CHECK(different(body, std::vector<uint32_t>(body.size(), body.front())) > 5000);
    view::Equipment weapon{2596928, {}, {}};
    CHECK(view::equip(dat, Slot::MainHand, weapon, error));
    std::printf("%s\n", view::last_status().c_str());
    const auto armed = frame("held");
    CHECK(different(body, armed) > 200);
    CHECK_FALSE(view::equip(dat, Slot::MainHand, {2596928, "missing", {}}, error));
    CHECK(view::equipped(Slot::MainHand).fileId == weapon.fileId);
    CHECK(view::equip(dat, Slot::OffHand, weapon, error));
    CHECK(different(armed, frame("dual")) > 200);
    view::unequip(Slot::OffHand);
    view::set_animation(1);
    view::set_anim_time(0.43f);
    const auto animated = frame("pose");
    CHECK(different(armed, animated) > 1000);
    view::unequip(Slot::MainHand);
    CHECK(different(animated, frame("unarmed")) > 200);
    const int baseSkinned = view::skinned_draw_count();
    CHECK(view::equip(dat, Slot::Legs, {35659, {}, {}}, error));
    std::printf("%s\n", view::last_status().c_str());
    CHECK(view::skinned_draw_count() > baseSkinned);
    for (int i = 0; i < view::base_draw_count(); ++i) view::set_base_draw_visible(i, false);
    const auto skin = frame("skin");
    CHECK(different(skin, std::vector<uint32_t>(skin.size(), skin.front())) > 100);
    // Exercise the two blitId slots with known color and normal inputs.
    // These are test textures, not the character's generated wardrobe atlas.
    CHECK(view::equip(dat, Slot::Legs, {35659, {}, {}, 16116, 16118}, error));
    const auto textured = frame("textured");
    CHECK(different(skin, textured) > 100);
    view::set_animation(-1);
    CHECK(different(textured, frame("skinBind")) > 50);
    view::set_base_draw_visible(0, false);
    CHECK_FALSE(view::base_draw_visible(0));
    view::clear_model();
    CHECK_EQ(view::base_draw_count(), 0);
    CHECK(view::bone_names().empty());
    auto races = view::character_races(dat);
    CHECK_EQ(races.size(), 10u);
    for (int i = 0; i < int(races.size()); ++i) {
        const std::string name(races[i].begin(), races[i].end());
        CHECK(!view::wardrobe(i, Slot::Face).empty());
        CHECK(view::create_character(dat, i, error));
        std::printf("%s: %s\n", name.c_str(), view::last_status().c_str());
        CHECK(view::character_race() == i);
        CHECK(view::animation_count() > 1);
        CHECK(view::wardrobe_variant(35659) == view::equipped(Slot::Legs).fileId);
        CHECK(view::equipped(Slot::Legs).fileId != 0);
        CHECK(view::equipped(Slot::Chest).fileId != 0);
        auto complete = frame(name.c_str());
        CHECK(different(complete, std::vector<uint32_t>(complete.size(), complete.front())) > 5000);
        CHECK_EQ(view::skin_color(), CLR_INVALID);
        CHECK(view::can_color(Slot::Chest));
        if (name == "HumanFemale") {
            auto chest = view::equipped(Slot::Chest);
            chest.color = RGB(48, 132, 246);
            CHECK(view::equip(dat, Slot::Chest, chest, error));
            auto blue = frame("blue");
            CHECK(different(complete, blue) > 500);
            view::set_skin_color(RGB(136, 85, 65));
            auto toned = frame("tone");
            CHECK(different(blue, toned) > 300);
            view::set_skin_color(CLR_INVALID);
            CHECK_EQ(different(blue, frame("resetTone")), 0);
            chest.color = CLR_INVALID;
            CHECK(view::equip(dat, Slot::Chest, chest, error));
            CHECK_EQ(different(complete, frame("resetPiece")), 0);
            struct Variant { Slot slot; uint32_t file; };
            for (auto [slot, file] : {Variant{Slot::MainHand, 2694023}, Variant{Slot::MainHand, 2778902},
                                      Variant{Slot::MainHand, 2778903}, Variant{Slot::Shield, 1484967},
                                      Variant{Slot::Shield, 2332453}, Variant{Slot::Shield, 1302313}}) {
                CHECK(view::equip(dat, slot, {file, {}, {}}, error));
                CHECK(different(complete, frame(std::to_string(file).c_str())) > 100);
                if (std::getenv("GW2_TEST_FRAME_PREFIX")) {
                    const float yaw = slot == Slot::Shield ? 1.2f : -1.2f;
                    view::orbit(yaw, 0);
                    frame((std::to_string(file) + "Side").c_str());
                    view::orbit(-yaw, 0);
                }
                view::unequip(slot);
            }
        }
        CHECK(view::equip(dat, Slot::MainHand, weapon, error));
        CHECK(view::uses_shader_time());
        CHECK(different(complete, frame((name + "Held").c_str())) > 100);
        if (name == "HumanMale") {
            view::orbit(0.8f, -0.12f);
            CHECK(different(complete, frame("orbit")) > 5000);
        }
        if (name == "HumanFemale") {
            view::unequip(Slot::Head);
            CHECK(view::equip(dat, Slot::Hair, {35421, {}, {}}, error));
            for (auto slot : {Slot::Chest, Slot::Legs, Slot::Gloves, Slot::Shoulders, Slot::Boots, Slot::Hair}) {
                auto item = view::equipped(slot);
                item.color = slot == Slot::Hair ? RGB(248, 179, 64) : RGB(48, 132, 246);
                CHECK(view::equip(dat, slot, item, error));
            }
            view::set_skin_color(RGB(193, 135, 95));
            view::orbit(0.52f, -0.08f);
            frame("wardrobe");
            view::set_animation(1);
            view::set_anim_time(0.5f);
            frame("styled");
        }
    }
}

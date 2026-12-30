#include "test_framework.h"

#include "detail/equipment.h"
#include "detail/character_motion.h"
#include "detail/face_morph.h"
#include "detail/model_orientation.h"
#include "castlemist/db/index_db.h"
#include "castlemist/extract/explorer.h"
#include "detail/particles.h"
#include "castlemist/render/model_renderer.h"
#include "detail/composite.h"
#include "castlemist/format/struct_template.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace view = castlemist::gw2bgfxview;
using view::Slot;

CM_TEST(movement, direction_clips_and_airborne_input) {
    view::detail::MotionClips clips;
    clips.add("ugmRun    f  ", 4);
    clips.add("ugmrunf", 7);
    CHECK_EQ(clips.find("ugmrunf"),4);
    CHECK_EQ(clips.find("ugmrunb"),-1);
    view::detail::CharacterMotion p;
    p.yaw = p.heading = p.pi/2;
    p.emote = 12;
    p.seated = true;
    p.advance({1,0,true},.1f);
    CHECK_NEAR(p.speed,80.f,.001f);
    CHECK(p.x > 6 && p.x < 8);
    CHECK_NEAR(p.z,0.f,.001f);
    CHECK_FALSE(p.seated);
    CHECK_EQ(p.emote,-1);
    p.advance({1,1},.1f);
    p.advance({1,1,false,true},.1f);
    CHECK(p.airborne && p.vertical > 0);
    const float launchX = p.x;
    p.advance({0,0,false,true},.1f);
    CHECK(p.x > launchX && p.speed < 294);
    CHECK_EQ(std::string(p.locomotion()),"uamjumpf");
    for (int i=0; i<4; ++i) p.advance({0,0,false,true},.05f);
    CHECK_EQ(std::string(p.locomotion()),"uamfallf08");
    for (int i=0; i<12 && p.airborne; ++i) p.advance({0,0,false,true},.05f);
    CHECK_EQ(std::string(p.locomotion()),"uamland");
    for (int i=0; i<6; ++i) p.advance({0,0,false,true},.05f);
    CHECK_FALSE(p.airborne);
    CHECK_EQ(std::string(p.locomotion()),"ugmidle");
    CHECK_NEAR(p.y,view::detail::Meadow::height(p.x,p.z),.001f);
}

CM_TEST(movement, shore_dive_return_and_bounds) {
    view::detail::CharacterMotion p;
    p.mounted = true;
    for (int i=0; i<30; ++i) p.advance({1},.05f);
    CHECK(p.swimming && !p.mounted && !p.canPose());
    CHECK_NEAR(p.y,p.waterline(),.001f);
    CHECK_EQ(std::string(p.locomotion()),"uwmswims");
    for (int i=0; i<12; ++i) p.advance({0,0,false,false,true},.05f);
    CHECK(p.submerged());
    CHECK(p.swimPitch < -1);
    CHECK_EQ(std::string(p.locomotion()),"uwmswimf");
    CHECK(p.y >= view::detail::Meadow::height(p.x,p.z));
    for (int i=0; i<40; ++i) p.advance({0,0,false,true},.05f);
    CHECK_NEAR(p.y,p.waterline(),.001f);
    for (int i=0; i<650; ++i) p.advance({-1},.05f);
    CHECK_FALSE(p.swimming || p.moving || p.miniMoving);
    CHECK(p.z > -view::detail::Meadow::edge);
    CHECK_NEAR(p.y,view::detail::Meadow::height(p.x,p.z),.001f);
}

namespace {
using Rider = view::detail::CharacterMotion;
using Kind = view::MountKind;
void travel(Rider& p, view::MovementInput keys, int ticks) {
    for (int i=0; i<ticks; ++i) p.advance(keys,.05f);
}
}

CM_TEST(movement, skills_finish_and_glide_toggles_only_on_a_new_press) {
    Rider p;
    view::detail::MotionClips bank;
    bank.add("wgaSwing A",9);
    bank.add("uamgfallf",11);
    view::MovementInput keys;
    keys.skill = 1;
    p.advance(keys,.05f);
    CHECK_EQ(p.clips(bank).primary,9);
    CHECK(p.cue == view::MovementCue::Strike);
    Rider partial;
    keys.right = 1;
    keys.skill = 2;
    partial.advance(keys,.05f);
    CHECK_EQ(partial.clips(bank).primary,9);
    travel(p,{},16);
    CHECK_EQ(p.skill,0);
    keys = {1,0,false,true};
    travel(p,keys,4);
    CHECK(p.airborne && !p.gliding);
    p.advance({1},.05f);
    travel(p,keys,5);
    CHECK(p.gliding && p.vertical > -50);
    CHECK_EQ(p.clips(bank).primary,11);
    p.advance({-1,0,false,true},.05f);
    CHECK_EQ(std::string(p.locomotion()),"uamgfallb");
    keys.dodge = true;
    p.advance(keys,.05f);
    CHECK(p.burst > 0 && p.endurance < 70);
    p.advance({},.05f);
    p.advance({0,0,false,true},.05f);
    CHECK_FALSE(p.gliding);
    travel(p,{},20);
    CHECK_FALSE(p.airborne);
}

CM_TEST(movement, mount_gaits_turns_and_engage) {
    Rider p;
    view::detail::MotionClips bank;
    bank.add("ummturnl08",1);
    bank.add("ummwalkf",2);
    bank.add("ummrunf",3);
    bank.add("ummsprintf",4);
    bank.add("umaleap",5);
    CHECK(view::detail::mountKind(0,bank)==Kind::Raptor);
    CHECK(view::detail::mountKind(186,bank)==Kind::Skyscale);
    p.changeMount(true,Kind::Raptor);
    view::MovementInput keys;
    keys.turn = -1;
    p.advance(keys,.05f);
    CHECK(p.facing < 0);
    CHECK_EQ(p.mountClip(bank),1);
    travel(p,{1,0,true},3);
    CHECK_EQ(p.mountClip(bank),2);
    keys = {1};
    keys.combat = true;
    travel(p,keys,3);
    CHECK_EQ(p.mountClip(bank),3);
    travel(p,{1},3);
    CHECK_EQ(p.mountClip(bank),4);
    keys = {};
    keys.skill = 1;
    p.advance(keys,.05f);
    CHECK_EQ(p.mountClip(bank),5);
    travel(p,{},25);
    CHECK_FALSE(p.mounted || p.skill);
}

CM_TEST(movement, springer_release_scales_height_and_skyscale_holds_altitude) {
    Rider tap, charge;
    for (auto p : {&tap,&charge}) {
        p->changeMount(true,Kind::Springer);
        travel(*p,{0,0,false,true},p==&tap ? 1 : 22);
        CHECK(p->charging && !p->airborne);
        travel(*p,{},9);
        CHECK(p->airborne && !p->charging);
    }
    CHECK(charge.y > tap.y+200);
    Rider p;
    p.changeMount(true,Kind::Skyscale);
    travel(p,{0,0,false,true},25);
    CHECK(p.airborne && p.lift < 80);
    travel(p,{},15);
    const float altitude = p.y;
    travel(p,{},30);
    CHECK_NEAR(p.y,altitude,.1f);
    travel(p,{0,0,false,false,true},30);
    CHECK(!p.airborne && p.mounted);
    CHECK_NEAR(p.y,view::detail::Meadow::height(p.x,p.z),.001f);
}

CM_TEST(movement, skimmer_and_turtle_dive_rise_and_exit) {
    for (auto kind : {Kind::Skimmer,Kind::Turtle}) {
        Rider p;
        p.changeMount(true,kind);
        p.z = 1000;
        travel(p,{},4);
        CHECK(p.swimming && p.mounted);
        if (kind == Kind::Skimmer) CHECK_NEAR(p.y,0.f,.01f);
        else CHECK(p.submerged());
        travel(p,{0,0,false,false,true},48);
        CHECK(p.submerged() && p.mounted);
        CHECK_NEAR(p.y,view::detail::Meadow::height(p.x,p.z),.01f);
        travel(p,{0,0,false,true},45);
        CHECK_NEAR(p.y,0.f,.01f);
        travel(p,{-1},89);
        CHECK(p.mounted && !p.swimming);
    }
}

CM_TEST(movement, mount_bursts_charge_once_and_have_distinct_travel) {
    view::MovementInput keys{1};
    keys.dodge = true;
    for (auto kind : {Kind::Raptor,Kind::Jackal,Kind::Warclaw,Kind::Beetle}) {
        Rider p;
        p.changeMount(true,kind);
        travel(p,keys,3);
        CHECK(p.burst > 0 && p.endurance < 80);
        CHECK(p.airborne == (kind==Kind::Raptor || kind==Kind::Warclaw));
        if (kind == Kind::Jackal) CHECK(p.z > 275);
        travel(p,keys,6);
        CHECK(p.endurance > 39);
        if (kind == Kind::Warclaw) {
            p.advance({},.05f);
            p.advance(keys,.05f);
            CHECK(p.vertical > 250 && p.endurance < 50);
        }
        if (kind == Kind::Beetle) {
            p.advance({0,0,false,false,true},.05f);
            CHECK(p.drifting && p.momentum > 500);
        }
    }
}

CM_TEST(movement, griffon_trades_dive_speed_for_lift_and_turtle_has_limited_jets) {
    Rider p;
    p.changeMount(true,Kind::Griffon);
    p.y += 550;
    p.airborne = true;
    travel(p,{1,0,false,false,true},12);
    const float stored = p.momentum;
    CHECK(p.diving && p.vertical < -200 && stored > 300);
    travel(p,{1,0,false,true},8);
    CHECK(p.vertical > 0 && !p.diving && p.momentum < stored);
    Rider turtle;
    turtle.changeMount(true,Kind::Turtle);
    travel(turtle,{0,0,false,true},18);
    CHECK(turtle.hovering && turtle.lift < 90 && turtle.y > 190);
    travel(turtle,{},35);
    CHECK_FALSE(turtle.airborne);
}

CM_TEST(movement, forward_strafe_and_backpedal_use_eight_sectors) {
    for (int f=-1; f<=1; ++f) for (int r=-1; r<=1; ++r) {
        if (!f && !r) continue;
        view::detail::CharacterMotion p;
        view::MovementInput input{float(f),float(r)};
        for (int i=0; i<3; ++i) p.advance(input,.05f);
        const float expected = f > 0 ? 294 : f < 0 ? 105 : 180;
        CHECK_NEAR(p.speed,expected,.001f);
        CHECK_NEAR(p.facing,0.f,.001f);
        CHECK_EQ(p.forward,f);
        CHECK_EQ(p.strafe,r);
        if (f && r) {
            CHECK_NEAR(std::abs(p.x),std::abs(p.z),.001f);
            CHECK_EQ(std::string(p.locomotion()),f > 0 ? "ugmsprintf" : "ugmwalkb");
            if (f > 0) CHECK_EQ(std::string(p.sideClip()),r < 0 ? "ugmrunl" : "ugmrunr");
            else CHECK_EQ(std::string(p.sideClip()),r < 0 ? "ugmwalkl" : "ugmwalkr");
        }
        input.walk = true;
        p.advance(input,.1f);
        CHECK_NEAR(p.speed,80.f,.001f);
        CHECK(p.walking && !p.sprinting);
    }
}

CM_TEST(movement, thresholds_boost_and_combat_pace) {
    view::detail::CharacterMotion p;
    view::MovementInput input;
    input.forward = 1;
    p.advance(input,.02f);
    CHECK_EQ(std::string(p.locomotion()),"ugmwalkf");
    p.advance(input,.04f);
    CHECK_EQ(std::string(p.locomotion()),"ugmrunf");
    p.advance(input,.05f);
    CHECK_EQ(std::string(p.locomotion()),"ugmsprintf");
    input.combat = true;
    p.advance(input,.1f);
    CHECK_NEAR(p.speed,210.f,.001f);
    input.sprint = true;
    p.advance(input,.1f);
    CHECK_NEAR(p.speed,400.f,.001f);
    input.forward = -1;
    p.advance(input,.1f);
    p.advance(input,.1f);
    CHECK_EQ(std::string(p.locomotion()),"ugmwalkb");
    CHECK_NEAR(p.speed,105.f,.001f);
    input.forward = 0;
    input.right = -1;
    p.advance(input,.1f);
    CHECK_EQ(std::string(p.locomotion()),"ugmrunl");
    CHECK_NEAR(p.facing,0.f,.001f);
    input.walk = true;
    input.right = 1;
    p.advance(input,.1f);
    CHECK_EQ(std::string(p.locomotion()),"ugmwalkr");
}

CM_TEST(movement, look_steer_and_turn_in_place) {
    view::detail::CharacterMotion p;
    view::MovementInput input{1};
    input.freeLook = true;
    p.yaw = p.pi/2;
    p.advance(input,.1f);
    CHECK_NEAR(p.x,0.f,.001f);
    CHECK(p.z > 10);
    CHECK_NEAR(p.yaw,p.pi/2,.001f);
    input.freeLook = false;
    input.steer = true;
    for (int i=0; i<3; ++i) p.advance(input,.1f);
    CHECK(p.x > 50);
    CHECK_NEAR(p.facing,p.pi/2,.001f);
    p.advance({},.1f);
    input = {};
    input.turn = -1;
    p.advance(input,.1f);
    CHECK_EQ(std::string(p.locomotion()),"ugmturnl");
    CHECK_NEAR(p.facing,.4f*p.pi,.001f);
    CHECK_NEAR(p.yaw,p.facing,.001f);
}

CM_TEST(movement, roll_tracks_initial_direction_and_spends_endurance_once) {
    view::detail::CharacterMotion p;
    view::MovementInput input{-1,1};
    input.dodge = true;
    p.advance(input,.05f);
    CHECK_EQ(std::string(p.locomotion()),"wgmevadeb");
    CHECK_FALSE(p.canPose());
    input.forward = input.right = 0;
    for (int i=0; i<15; ++i) p.advance(input,.05f);
    CHECK_NEAR(std::hypot(p.x,p.z),300.f,.01f);
    CHECK_NEAR(p.x,-p.z,.01f);
    CHECK(p.canPose() && !p.moving);
    CHECK_NEAR(p.endurance,54.f,.002f);
    p.advance({},.05f);
    for (int i=0; i<16; ++i) p.advance(input,.05f);
    CHECK_NEAR(p.z,-300-300/std::sqrt(2.f),.01f);
    p.advance({},.05f);
    p.advance(input,.05f);
    CHECK(p.dodgeLeft == 0 && p.endurance < 10);
}

CM_TEST(movement, submerged_diagonals_prefer_authored_clips) {
    view::detail::CharacterMotion p;
    view::detail::MotionClips names;
    names.add("uwmswim   b",1);
    names.add("uwmswim   r",2);
    p.z = 1000;
    p.advance({-1,1,false,false,true},.1f);
    CHECK(p.submerged());
    CHECK_EQ(p.clips(names).primary,1);
    CHECK_EQ(p.clips(names).side,2);
    names.add("uwmswim   c",3);
    CHECK_EQ(p.clips(names).primary,3);
    CHECK_EQ(p.clips(names).side,-1);
}

CM_TEST(movement, side_jump_and_roll_use_available_banks) {
    view::detail::CharacterMotion p;
    view::detail::MotionClips names;
    names.add("wgmevade  r",1);
    names.add("uamjump   l",2);
    names.add("uamfall   l08",3);
    names.add("uamland   s",4);
    p.advance({0,-1,false,true},.05f);
    CHECK_EQ(p.clips(names).primary,2);
    for (int i=0; i<7; ++i) p.advance({},.05f);
    CHECK_EQ(p.clips(names).primary,3);
    for (int i=0; i<6; ++i) p.advance({},.05f);
    CHECK_EQ(p.clips(names).primary,4);
    view::MovementInput roll{0,1};
    roll.dodge = true;
    p.advance(roll,.05f);
    CHECK_EQ(p.clips(names).primary,1);
}

CM_TEST(model_orientation, rig_overrides_prop_extents) {
    using castlemist::render::negative_z_up;
    CHECK(negative_z_up(-72.f, 2.f));
    CHECK(!negative_z_up(-72.f, 2.f, 10.f));
    CHECK(negative_z_up(-2.f, 72.f, -10.f));
    CHECK(!negative_z_up(-2.f, 72.f));
    CHECK(!negative_z_up(-10.f, 10.f));
}

CM_TEST(face, mesh_weights_are_additive_reversible_and_use_separate_normal_indices) {
    view::detail::MorphMesh mesh;
    mesh.stride = 24;
    mesh.normalOffset = 12;
    mesh.floatNormal = true;
    mesh.source.resize(48);
    mesh.targets = {{7, {{1, {2, 0, 0}}}, {{0, {0, 4, 0}}}},
                    {8, {{1, {1, 0, 0}}, {2, {99, 0, 0}}}, {}}};
    auto bytes = mesh.evaluate({{7, .5f}, {8, -.25f}});
    float data[12];
    std::memcpy(data, bytes.data(), sizeof(data));
    CHECK_EQ(data[0], 0.f);
    CHECK_EQ(data[4], 2.f);
    CHECK_EQ(data[6], .75f);
    CHECK_EQ(data[10], 0.f);
    CHECK(mesh.evaluate({}) == std::vector<uint8_t>(48));
    CHECK(mesh.evaluate({{7, .5f}, {8, -.25f}}) == bytes);
}

CM_TEST(face, region_uses_signed_limits) {
    castlemist::extract::composite::FaceBone bone{1, 2, -.5f, 1.f, {.5f,0,0}, {0,.25f,0}};
    castlemist::granny::LocalFactors factors;
    view::detail::adjustBone(factors, bone, -1.f);
    CHECK_EQ(factors.scale[0], .75f);
    CHECK_EQ(factors.translation[1], .875f);
    CHECK_EQ(factors.scale[1], 1.f);
}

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
    CHECK_EQ(fx.attachments[0].pos[0], 42.0f);
    CHECK_EQ(fx.attachments[1].pos[0], 0.0f);
    castlemist::render::FxParticle p{};
    p.age = 0.25f;
    auto sprite = fx.sprite(p);
    CHECK_EQ(sprite.u0, 0.5f);
    CHECK_EQ(sprite.v0, 0.5f);
    CHECK_EQ(sprite.u1, 0.75f);
    CHECK_EQ(sprite.v1, 0.75f);
    CHECK_EQ(sprite.nextU, 0.75f);
    CHECK_EQ(sprite.nextV, 0.5f);
    p.age = 0.9375f;
    sprite = fx.sprite(p);
    CHECK_EQ(sprite.blend, 0.5f);
    CHECK_EQ(sprite.nextU, sprite.u0);
    CHECK_EQ(sprite.nextV, sprite.v0);
}

CM_TEST(model_textures, animation_controls_emission_and_live_plane_values) {
    ModelPreview model;
    model.clouds.resize(1);
    model.clouds.front().emitterIndices = {0};
    auto& e = model.emitters.emplace_back();
    e.hasPlane = true;
    e.visBone = 0x10000000dull;
    e.spawnPeriod = 1;
    e.colorBegin[0][3] = e.colorEnd[0][3] = 1;
    e.scaleInitial[0][0] = 4;
    castlemist::render::ParticleSystem fx;
    fx.init(model);
    fx.gameShaders = true;
    castlemist::granny::Anim clip;
    using Binding = castlemist::granny::VectorBinding;
    for (auto [type,value] : {std::pair{6u, 20.f}, {4u, .25f}, {9u, 3.f}, {0u, 2.f}})
        clip.vectors.push_back({{Binding::Kind::Cloud, e.visBone, type, UINT32_MAX, UINT32_MAX, {value}}, {}});
    fx.frame.update(&clip, 0);
    fx.advance(.06f, 10, {}, 0);
    CHECK_EQ(fx.particles.size(), 1u);
    const auto& p = fx.particles.front();
    CHECK_EQ(p.life, 2.f);
    CHECK_EQ(fx.sprite(p).sx, 6.f);
    CHECK_EQ(fx.sprite(p).rgba[3], .25f);
    clip.vectors.front().binding.initial[0] = 0;
    fx.frame.update(&clip, .06f);
    fx.advance(.1f, 10, {}, 0);
    CHECK_EQ(fx.particles.size(), 1u);
    fx.frame.update(nullptr, 0);
    CHECK_EQ(fx.sprite(p).sx, 2.f);
    CHECK_EQ(fx.sprite(p).rgba[3], 1.f);
}

CM_TEST(model_textures, particles_follow_the_emitter_basis_and_animate_both_extents) {
    ModelPreview model;
    model.clouds.resize(1);
    model.clouds[0].emitterIndices = {0};
    model.emitters.resize(1);
    auto& emitter = model.emitters.front();
    emitter.boneJoint = 0;
    emitter.spawnShape = 2;
    emitter.spawnRadius[0] = 4;
    emitter.spawnPeriod = 0.01f;
    emitter.velocity[0][0] = -1;
    emitter.velocity[3][0] = 5;
    emitter.scaleInitial[0][0] = 20;
    emitter.scaleInitial[1][0] = 7;
    emitter.scaleChange[0][0] = -15;
    emitter.scaleChange[1][0] = 5;
    castlemist::render::ParticleSystem fx;
    fx.init(model);
    castlemist::granny::PoseXform joint{{0,0,1, 3.9f,0,0, 0,1,0}, {10,20,30}};
    fx.setPose({&joint, 1});
    fx.advance(0.2f, 30, {}, 0);
    CHECK(fx.particles.size() > 10);
    bool stretched = false;
    for (const auto& p : fx.particles) {
        CHECK_NEAR(p.pos.x, 10, 1e-5);
        CHECK_NEAR(p.pos.z, 30, 1e-5);
        CHECK_NEAR(p.vel.y, -5, 1e-5);
        stretched |= std::abs(p.pos.y - 20) > 6;
        auto sprite = fx.sprite(p);
        CHECK_NEAR(2 * sprite.sx, 20 - 15*p.age, 1e-5);
        CHECK_NEAR(2 * sprite.sy, 7 + 5*p.age, 1e-5);
    }
    CHECK(stretched);
}

CM_TEST(model_textures, uniform_splash_scale_applies_to_size_and_growth) {
    ModelPreview model;
    model.clouds.resize(1);
    model.clouds[0].emitterIndices = {0};
    auto& e = model.emitters.emplace_back();
    e.boneJoint = 0;
    e.visBone = 42;
    e.spawnShape = 1;
    e.spawnPeriod = .01f;
    e.scaleInitial[0][0] = 50;
    e.scaleInitial[1][0] = 15;
    e.scaleChange[0][0] = -30;
    e.scaleChange[1][0] = 10;
    castlemist::render::ParticleSystem fx;
    fx.init(model);
    castlemist::granny::PoseXform joint{{0,.2f,0, -.2f,0,0, 0,0,.2f}, {}};
    fx.setPose({&joint, 1});
    castlemist::model::Visibility vis;
    vis.tracks[42] = {0, .13f, .67f};
    fx.advance(.1f, 150, vis, .1f);
    CHECK(fx.particles.empty());
    fx.advance(.1f, 150, vis, .2f);
    CHECK(!fx.particles.empty());
    for (const auto& p : fx.particles) {
        const auto s = fx.sprite(p);
        CHECK_NEAR(2*s.sx, 10 - 6*p.age, 1e-5);
        CHECK_NEAR(2*s.sy, 3 + 2*p.age, 1e-5);
    }
    fx.advance(.1f, 150, vis, .7f);
    CHECK(fx.particles.empty());
}

CM_TEST(model_textures, local_bubbles_rise_in_scaled_joint_space) {
    ModelPreview model;
    model.clouds.resize(1);
    model.clouds[0].emitterIndices = {0};
    model.clouds[0].velocity[2] = -40;
    model.emitters.resize(1);
    auto& e = model.emitters.front();
    e.boneJoint = 0;
    e.spawnRadius[1] = 23;
    e.spawnShape = 4;
    e.emitterFlags = 0xd00;
    e.spawnPeriod = 0.01f;
    castlemist::render::ParticleSystem fx;
    fx.init(model);
    castlemist::granny::PoseXform joint{{0.1f,0,0, 0,0,0.1f, 0,-0.1f,0}, {3,8,-4}};
    fx.setPose({&joint, 1});
    fx.advance(0.1f, 30, {}, 0);
    CHECK(!fx.particles.empty());
    for (const auto& p : fx.particles) {
        CHECK_NEAR(p.vel.y, -4, 1e-5);
        CHECK_NEAR(p.vel.z, 0, 1e-5);
        CHECK(std::abs(p.pos.x - 3) < 2.31f);
        CHECK(std::abs(p.pos.y - 8) < 2.71f);
        CHECK(std::abs(p.pos.z + 4) < 2.31f);
    }
}

CM_TEST(model_textures, surface_emission_does_not_add_the_joint_position_twice) {
    ModelPreview model;
    model.clouds.resize(1);
    model.clouds[0].emitterIndices = {0};
    model.joints.resize(1);
    model.joints[0].pos[2] = 100;
    model.emitters.resize(1);
    auto& e = model.emitters.front();
    e.boneJoint = 0;
    e.spawnShape = 4;
    e.spawnPeriod = 0.01f;
    castlemist::render::ParticleSystem fx;
    fx.init(model);
    fx.triangles.push_back({{0,0,5}, {1,0,5}, {0,1,5}, 0.5f});
    fx.area = 0.5f;
    fx.advance(0.05f, 1, {}, 0);
    CHECK(!fx.particles.empty());
    for (const auto& p : fx.particles) CHECK_EQ(p.pos.z, 5.0f);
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

CM_TEST(character, skin_infusions_affect_only_exposed_rgb_and_use_original_atlas) {
    using namespace view;
    CHECK(find_skin_infusion(81761) == find_skin_infusion(86347));
    CHECK(!find_skin_infusion(89005)); // armor-only Polysaturating
    std::vector<uint8_t> base(1024 * 4, 200);
    base[3] = 27;
    std::vector<detail::Region> regions{{0,0,16,1}};
    for (const auto& effect : skinInfusions) {
        for (auto id : effect.items) CHECK(find_skin_infusion(id) == &effect);
        auto atlas = base;
        detail::applySkin(atlas, regions, CLR_INVALID, &effect);
        CHECK(atlas != base);
        CHECK_EQ(atlas[3], 27u);
        CHECK(std::equal(base.begin() + 64, base.end(), atlas.begin() + 64));
    }
    auto restored = base;
    detail::applySkin(restored, regions, CLR_INVALID, nullptr);
    CHECK(restored == base);
    detail::applySkin(restored, regions, RGB(180,99,74), nullptr);
    CHECK_EQ(restored[0], (200 * 180 + 127) / 255);
}

CM_TEST(character, wardrobe_tokens_resolve_to_the_active_race) {
    using namespace view::detail;
    CHECK(readCatalog({}).races.empty());
    CHECK_EQ(componentName(0x100b5816c9ee), std::string("normalmap"));
    CHECK(componentSlot(12) == Slot::Legs);
    CHECK(componentSlot(7) == Slot::Ears);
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
    rig.push_back({"actionpoint:CHolsterBack"});
    CHECK_EQ(view::detail::socket_bone(rig, Slot::Back, true), -1);
    rig.push_back({"bone:COGCape"});
    CHECK_EQ(view::detail::socket_bone(rig, Slot::Back, true), 5);
    rig.push_back({"actionpoint:CStowBack"});
    CHECK_EQ(view::detail::socket_bone(rig, Slot::Back, true), 7);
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

struct FreezePlayback {
    float speed = castlemist::render::animation_speed();
    FreezePlayback() { castlemist::render::set_animation_speed(0); }
    ~FreezePlayback() { castlemist::render::set_animation_speed(speed); }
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

CM_TEST(movement, archive_catalog_resolves_preview_models_without_an_index) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path) SKIP("set GW2_TEST_BGFX_DAT for archive catalog test");
    const std::atomic<bool> cancel = false;
    auto data = castlemist::extract::load_explorer_catalog(path,cancel);
    CHECK_EQ(data.catalog.missing_packs,0u);
    auto has = [&](uint32_t type,uint32_t id,uint32_t file) {
        for (const auto& e : data.catalog.items) if (e.type==type && e.id==id)
            return std::find(e.models.begin(),e.models.end(),file)!=e.models.end() &&
                   data.names.contains(e.name_text_id);
        return false;
    };
    CHECK(has(302,1,1749836));
    CHECK(has(48,4,25418));
    CHECK(has(410,2,959091)); // grouped preview
    CHECK(has(410,12,2027729));
}

CM_TEST(movement, archive_scene_keeps_equipment_and_restores_portrait) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    auto races = view::character_races(dat);
    auto human = std::find(races.begin(), races.end(), L"HumanFemale");
    CHECK(human != races.end());
    CHECK(view::create_character(dat, int(human-races.begin()), error));
    FreezePlayback pause;
    const auto chest = view::equipped(Slot::Chest).fileId;
    CHECK(view::equip(dat,Slot::Hair,{35421,{},{}},error));
    CHECK(view::equip(dat,Slot::Back,{2229225,{},{}},error));
    view::set_skin_color(RGB(149,82,61));
    view::set_animation(1);
    view::set_anim_time(.2f);
    CHECK(view::set_character_mode(view::CharacterMode::Plain));
    auto portrait = frame("motion-portrait");
    if (!view::begin_movement(dat,error)) std::printf("%s\n",error.c_str());
    CHECK(view::movement_active());
    CHECK(view::character_mode()==view::CharacterMode::Game);
    CHECK(view::movement_status().gameTerrain);
    CHECK_FALSE(view::set_character_mode(view::CharacterMode::Wireframe));
    auto idle = frame("motion-idle");
    CHECK(different(portrait,idle) > 100000);
    // Hold the pose and all shader clocks still. Only the simulated hair
    // and cape should move as the cloth solver advances.
    for (int j=0; j<5; ++j) {
        view::move_character({},.05f);
        view::set_anim_time(0);
        view::render();
    }
    CHECK(different(idle,frame("motion-cloth")) > 10);
    using C = view::Companion;
    auto add = [&](C type, uint32_t file) {
        if (!view::set_companion(dat,type,file,error)) std::printf("%s\n",error.c_str());
        CHECK_EQ(view::companion_file(type),file);
    };
    // Look above the contact shadow. A shadow by itself would pass a
    // whole-frame difference check even when the mini's material is hidden.
    auto visibleMini = [&](const char* name) {
        auto pixels = frame(name);
        int changed = 0;
        for (int y=360; y<435; ++y) for (int x=410; x<530; ++x) {
            int i = y*640+x;
            if ((pixels[i]^idle[i]) & 0xffffffu) ++changed;
        }
        CHECK(changed>100);
    };
    add(C::Mini,2418392);
    visibleMini("motion-cat");
    add(C::Mini,26096);
    visibleMini("motion-mini");
    add(C::Prop,959091);
    auto prop = frame("motion-instrument");
    add(C::Prop,0);
    CHECK(different(prop,frame("motion-no-instrument"))>100);
    add(C::Chair,2027729);
    add(C::Chair,70005);
    view::orbit(2.5f,0);
    auto chair = frame("motion-chair");
    view::detail::MotionClips clips;
    for (int i=0; i<view::animation_count(); ++i) clips.add(view::animation_name(i),i);
    CHECK(clips.find("ugelaugh") >= 0 && clips.find("ugesit08") >= 0);
    CHECK(view::movement_emote(clips.find("ugelaugh")));
    view::move_character({},.1f);
    CHECK_EQ(view::current_animation(),clips.find("chairlaugh"));
    CHECK(different(chair,frame("motion-laugh"))>500);
    view::move_character({1},.05f);
    CHECK_EQ(view::companion_file(C::Chair),0u);
    CHECK_EQ(view::current_animation(),clips.find("ugmrunf"));
    CHECK(view::movement_emote(clips.find("ugesit08")));
    frame("motion-sit");
    view::reset_movement();
    for (int i=0; i<5; ++i) view::move_character({1},.05f);
    CHECK_EQ(view::current_animation(),clips.find("ugmsprintf"));
    frame("motion-sprint");
    const float before = view::anim_time();
    const float duration = view::animation_duration(view::current_animation());
    for (int i=0; i<3; ++i) view::move_character({1,1},.05f);
    CHECK_EQ(view::current_animation(),clips.find("ugmsprintf"));
    CHECK_EQ(view::movement_status().sideClip,clips.find("ugmrunr"));
    const float advanced = std::fmod(view::anim_time()-before+duration,duration);
    CHECK(advanced > .11f && advanced < .17f);
    frame("motion-diagonal");
    for (int i=0; i<5; ++i) view::move_character({-1,-1},.05f);
    CHECK_EQ(view::current_animation(),clips.find("ugmwalkb"));
    CHECK_EQ(view::movement_status().sideClip,clips.find("ugmwalkl"));
    frame("motion-back-left");
    view::MovementInput roll{0,-1};
    roll.dodge = true;
    view::move_character(roll,.1f);
    CHECK_EQ(view::current_animation(),clips.find("ugmevadel"));
    CHECK_EQ(view::movement_status().sideClip,-1);
    CHECK_EQ(view::movement_status().endurance,50);
    for (int i=0; i<3; ++i) view::move_character({},.1f);
    frame("motion-dodge");
    view::reset_movement();
    add(C::Mount,1749836);
    CHECK(view::movement_status().mount==Kind::Raptor);
    CHECK_FALSE(view::set_companion(dat,C::Mount,26096,error));
    CHECK_EQ(view::companion_file(C::Mount),1749836u);
    view::move_character({1},.08f);
    CHECK_EQ(view::current_animation(),clips.find("ummrunf"));
    view::orbit(1.4f,0);
    frame("motion-ride");
    for (int i=0; i<4; ++i) view::move_character({1},.05f);
    CHECK_EQ(view::current_animation(),clips.find("ummsprintf"));
    for (int i=0; i<4; ++i) view::move_character({1,0,true},.05f);
    CHECK_EQ(view::current_animation(),clips.find("ummwalkf"));
    view::MovementInput turn;
    turn.turn = 1;
    view::move_character(turn,.1f);
    CHECK_EQ(view::current_animation(),clips.find("ummturnr"));
    add(C::Mount,1750673);
    CHECK(view::movement_status().mount==Kind::Springer);
    frame("motion-springer");
    for (int i=0; i<8; ++i) view::move_character({0,0,false,true},.1f);
    CHECK(view::movement_status().charge > 70);
    frame("motion-charge");
    view::move_character({},.05f);
    CHECK(view::movement_status().airborne);
    view::reset_movement();
    for (auto [file,kind] : {std::pair{1818803u,Kind::Griffon},{1768278u,Kind::Jackal},
             {1996517u,Kind::Beetle},{2109104u,Kind::Warclaw},{2563852u,Kind::Turtle},
             {2135476u,Kind::Skyscale}}) {
        add(C::Mount,file);
        CHECK(view::movement_status().mount==kind);
    }
    for (int i=0; i<9; ++i) view::move_character({0,0,false,true},.1f);
    for (int i=0; i<7; ++i) view::move_character({},.1f);
    CHECK(view::movement_status().airborne);
    CHECK_EQ(view::current_animation(),clips.find("ummhover"));
    frame("motion-hover");
    view::reset_movement();
    add(C::Mount,1750290);
    CHECK(view::movement_status().mount==Kind::Skimmer);
    view::move_character({1},.08f);
    CHECK_EQ(view::current_animation(),clips.find("ummrunf"));
    view::reset_movement();
    for (int i=0; i<42; ++i) view::move_character({1},.05f);
    for (int i=0; i<30; ++i) view::move_character({0,0,false,false,true},.05f);
    CHECK_EQ(view::companion_file(C::Mount),1750290u);
    CHECK(view::movement_status().depth > 200);
    frame("motion-skimmer-dive");
    add(C::Mount,0);
    CHECK(view::movement_status().depth > 200);
    view::reset_movement();
    view::MovementInput strike;
    strike.skill = 1;
    view::move_character(strike,.1f);
    CHECK_EQ(view::current_animation(),clips.find("wgaswinga"));
    frame("motion-strike");
    CHECK_FALSE(view::movement_skill(clips.find("uwmidle")));
    CHECK_FALSE(view::movement_skill(clips.find("wwaspin")));
    CHECK(view::movement_skill(clips.find("wgcquick")));
    CHECK_EQ(view::current_animation(),clips.find("wgcquick"));
    for (int i=0; i<17; ++i) view::move_character({},.1f);
    CHECK_EQ(view::current_animation(),clips.find("ugmidle"));
    view::reset_movement();
    view::move_character({1,0,false,true},.1f);
    view::move_character({1},.1f);
    view::move_character({1,0,false,true},.1f);
    CHECK(view::movement_status().gliding);
    frame("motion-glide");
    view::reset_movement();
    add(C::Mount,1749836);
    for (int i=0; i<30; ++i) view::move_character({1},.05f);
    CHECK_EQ(view::companion_file(C::Mount),0u);
    CHECK_EQ(view::current_animation(),clips.find("uwmswims"));
    CHECK_FALSE(view::movement_emote(clips.find("ugelaugh")));
    auto surface = frame("motion-swim");
    for (int i=0; i<24; ++i) view::move_character({1,0,false,false,true},.05f);
    CHECK_EQ(view::current_animation(),clips.find("uwmswimf"));
    CHECK(different(surface,frame("motion-dive"))>1000);
    CHECK(view::movement_skill(clips.find("wwaspin")));
    CHECK_EQ(view::current_animation(),clips.find("wwaspin"));
    view::end_movement();
    CHECK_FALSE(view::movement_active());
    CHECK(view::character_mode()==view::CharacterMode::Plain);
    CHECK_EQ(view::equipped(Slot::Chest).fileId,chest);
    CHECK_EQ(view::current_animation(),1);
    CHECK_NEAR(view::anim_time(),.2f,.001f);
    CHECK_EQ(different(portrait,frame("motion-restored")),0);
}

CM_TEST(character, face_edits_restore_the_original_frame) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    const auto races = view::character_races(dat);
    auto human = std::find(races.begin(), races.end(), L"HumanFemale");
    CHECK(human != races.end());
    CHECK(view::create_character(dat, int(human - races.begin()), error));
    view::Equipment face{};
    face.fileId = 35396;
    CHECK(view::equip(dat, Slot::Face, face, error));
    view::set_playing(false);
    view::frame_face(true);
    const auto before = frame("face-original");
    auto controls = view::face_controls();
    CHECK(!controls.empty());
    for (bool bone : {false, true}) {
        for (const auto& c : controls)
            if (c.bone == bone) view::set_face_control(c.token, bone, .5f);
        CHECK(different(before, frame(bone ? "face-bone" : "face-mesh")) > 100);
        view::reset_face();
        CHECK_EQ(different(before, frame("face-reset")), 0);
    }
    view::frame_face(false);
    CHECK(view::set_model(dat, 6366 - 1, error));
    CHECK(view::face_controls().empty());
    auto overlay = frame("standalone-overlay");
    CHECK(different(overlay, std::vector<uint32_t>(overlay.size(), overlay.front())) > 100);
}

CM_TEST(character, skin_infusion_render_and_restore) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    const auto races = view::character_races(dat);
    int human = int(std::find(races.begin(), races.end(), L"HumanFemale") - races.begin());
    CHECK(view::create_character(dat, human, error));
    view::unequip(Slot::Head);
    view::set_playing(false);
    view::set_skin_color(RGB(233,181,148));
    for (auto mode : {view::CharacterMode::Full, view::CharacterMode::Game}) {
        CHECK(view::set_character_mode(mode));
        std::string prefix = mode == view::CharacterMode::Full ? "full-" : "game-";
        const auto before = frame((prefix + "tone").c_str());
        view::set_skin_infusion(81761);
        const auto stars = frame((prefix + "celestial").c_str());
        CHECK(different(before, stars) > 100);
        view::set_skin_infusion(86310);
        CHECK(different(stars, frame((prefix + "orange").c_str())) > 100);
        view::set_skin_infusion(0);
        CHECK_EQ(different(before, frame((prefix + "restored").c_str())), 0);
    }
}

CM_TEST(model_textures, archive_model_versions_and_material_animation) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    // MODL 65 through 70, including a model with the older ANIM 24.
    for (uint32_t base : {136292u, 37628u, 744312u, 81614u, 40926u, 317708u}) {
        if (base > dat.mft_data_list.size()) SKIP("model fixtures absent");
        std::printf("Rendering base %u\n", base);
        CHECK(view::set_model(dat, base - 1, error));
        CHECK(view::base_draw_count() > 0);
        view::zoom(.72f);
        view::set_playing(false);
        if (base == 317708) {
            for (int i = 0; i < view::animation_count(); ++i)
                if (std::string_view(view::animation_name(i)).starts_with("DrawingA")) view::set_animation(i);
            CHECK(view::current_animation() >= 0);
            view::set_anim_time(.99f * view::animation_duration(view::current_animation()));
        }
        auto pixels = frame(("version-" + std::to_string(base)).c_str());
        CHECK(different(pixels, std::vector<uint32_t>(pixels.size(), pixels.front())) > 100);
        if (base == 317708) {
            view::set_anim_time(0);
            CHECK(different(pixels, frame("drawingStart")) > 100);
        }
    }
}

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
                                {3637603, 3}, {2598334, 2}, {909434, 3},
                                {1634390, 6}, {1790598, 2}, {712103, 1}, {92670, 1}, {729753, 2}}) {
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
        if (file == 712103 || file == 729753) {
            CHECK(view::force_two_sided());
            view::orbit(2.6f, .62f);
            const auto both = frame((name + "Back").c_str());
            view::set_force_two_sided(false);
            CHECK(different(both, frame((name + "Culled").c_str())) > 500);
        }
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

CM_TEST(model_textures, scrolling_fire_glass_and_scaled_fountain) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    struct RestoreEffects {
        bool saved = castlemist::render::show_effects();
        ~RestoreEffects() { castlemist::render::set_show_effects(saved); }
    } effects;
    for (uint32_t file : {91494, 527448, 1377640}) {
        const auto base = get_by_base_id(dat, file);
        if (!base) SKIP("prop not present");
        CHECK(view::set_model(dat, base - 1, error));
        CHECK(view::uses_shader_time());
        const auto name = std::to_string(file);
        castlemist::render::set_show_effects(file == 1377640);
        if (file == 1377640) {
            FreezePlayback pause;
            auto pixels = frame(name.c_str());
            int white = 0;
            for (auto pixel : pixels)
                if ((pixel & 0xffffff) == 0xffffff) ++white;
            CHECK(white < int(pixels.size()/100));
            castlemist::render::set_show_effects(false);
            CHECK(different(pixels, frame("fountainOff")) > 100);
        } else if (file == 91494) {
            // The cage itself scrolls even with particle clouds switched off.
            auto pixels = frame(name.c_str());
            Sleep(90);
            CHECK(different(pixels, frame("cageLater")) > 500);
        } else {
            FreezePlayback pause;
            auto pixels = frame(name.c_str());
            view::set_base_draw_visible(2, false);
            CHECK(different(pixels, frame("glassOff")) > 100);
        }
    }
}

CM_TEST(model_textures, mount_and_character_dyes) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    const char* index = std::getenv("GW2_TEST_API_INDEX");
    if (!path || !index || !view::available()) SKIP("set GW2_TEST_BGFX_DAT and GW2_TEST_API_INDEX");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    struct CloseIndex { ~CloseIndex() { castlemist::db::close(); } } close_index;
    // Compare dye changes at the same UV offsets, without moving wisps.
    FreezePlayback pause;
    struct RestoreEffects {
        bool on = castlemist::render::show_effects();
        ~RestoreEffects() { castlemist::render::set_show_effects(on); }
    } effects;
    castlemist::render::set_show_effects(false);
    for (auto file : {1862505u, 1947496u, 2393135u}) {
        const auto base = get_by_base_id(dat, file);
        CHECK(base && view::set_model(dat, base - 1, error));
        CHECK(view::has_mount_dyes());
        const auto name = std::to_string(file);
        view::orbit(1.25f, 0);
        auto raw = frame((name + "-raw").c_str());
        CHECK(castlemist::db::open(std::filesystem::path(index).wstring(), error));
        auto slots = castlemist::db::default_dyes(base, L"");
        CHECK(slots[0] && slots[1] && slots[2] && slots[3]);
        CHECK(view::set_model(dat, base - 1, error));
        view::orbit(1.25f, 0);
        auto dyed = frame((name + "-default").c_str());
        CHECK(different(raw, dyed) > 1000);
        auto colors = view::mount_colors();
        CHECK(colors == castlemist::extract::original_colors);
        colors.fill(RGB(40, 120, 240));
        view::set_mount_colors(colors);
        CHECK(different(dyed, frame((name + "-blue").c_str())) > 1000);
        view::set_mount_colors(castlemist::extract::original_colors);
        CHECK(different(dyed, frame((name + "-reset").c_str())) == 0);
        castlemist::db::close();
    }
    const auto races = view::character_races(dat);
    int human = int(std::find(races.begin(), races.end(), L"HumanFemale") - races.begin());
    CHECK(view::create_character(dat, human, error));
    CHECK(!view::has_mount_dyes());
    auto raw = frame("starter-raw");
    CHECK(castlemist::db::open(std::filesystem::path(index).wstring(), error));
    CHECK(view::create_character(dat, human, error));
    auto dyed = frame("starter-default");
    CHECK(different(raw, dyed) > 1000);
    auto chest = view::equipped(Slot::Chest);
    CHECK(view::dye_mask(Slot::Chest) & 1);
    chest.dyes[0] = RGB(40, 120, 240);
    CHECK(view::equip(dat, Slot::Chest, chest, error));
    CHECK(different(dyed, frame("starter-blue")) > 100);
    chest.dyes = castlemist::extract::original_colors;
    CHECK(view::equip(dat, Slot::Chest, chest, error));
    CHECK_EQ(different(dyed, frame("starter-reset")), 0);
}

CM_TEST(model_textures, standalone_armor_defaults) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    const char* index = std::getenv("GW2_TEST_API_INDEX");
    if (!path || !index || !view::available()) SKIP("set GW2_TEST_BGFX_DAT and GW2_TEST_API_INDEX");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    auto base = get_by_base_id(dat, 2723277);
    CHECK(base && view::set_model(dat, base - 1, error));
    auto raw = frame("armor-base");
    CHECK(castlemist::db::open(std::filesystem::path(index).wstring(), error));
    struct CloseIndex { ~CloseIndex() { castlemist::db::close(); } } close_index;
    CHECK(view::set_model(dat, base - 1, error));
    auto dyed = frame("armor-default");
    CHECK(different(raw, dyed) > 1000);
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

CM_TEST(character, head_parts_and_back_attachments) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    const auto races = view::character_races(dat);
    for (auto name : {L"HumanFemale", L"CharrMale"}) {
        const auto race = std::find(races.begin(), races.end(), name);
        CHECK(race != races.end());
        CHECK(view::create_character(dat, int(race - races.begin()), error));
        const bool human = *race == L"HumanFemale";
        view::unequip(Slot::Head);
        view::orbit(1.35f, 0);
        const auto ears = view::equipped(Slot::Ears);
        CHECK_EQ(ears.fileId, human ? 35385u : 33974u);
        const auto withEars = frame(human ? "humanEars" : "charrHorns");
        view::unequip(Slot::Ears);
        CHECK(different(withEars, frame("noEars")) > 5);
        CHECK(view::equip(dat, Slot::Ears, ears, error));
        CHECK(view::equip(dat, Slot::Hair, {human ? 35421u : 560128u, {}, {}}, error));
        CHECK(view::last_status().starts_with(human ? "4 draws, 0 skipped" : "3 draws, 0 skipped"));
        auto hair = frame(human ? "alice" : "bedhead");
        CHECK(different(withEars, hair) > 100);
        if (!human) continue;
        CHECK(view::equip(dat, Slot::Back, {2229225, {}, {}}, error));
        CHECK(different(hair, frame("emblazonedCape")) > 300);
        CHECK(view::equip(dat, Slot::Back, {3278161, {}, {}}, error));
        CHECK(view::last_status().find("CHolsterBack -> actionpoint:CHolsterBack") != std::string::npos);
        const auto cape = frame("abyssCape");
        CHECK(different(hair, cape) > 500);
        using Mode = view::CharacterMode;
        auto previous = cape;
        for (auto mode : {Mode::Full, Mode::Plain, Mode::Wireframe, Mode::Shader, Mode::Game}) {
            if (!view::set_character_mode(mode)) std::printf("%s\n", view::last_status().c_str());
            CHECK(view::character_mode() == mode);
            CHECK_EQ(view::equipped(Slot::Back).fileId, 3278161u);
            auto picture = frame(("capeMode" + std::to_string(int(mode))).c_str());
            CHECK(different(previous, picture) > 500);
            CHECK(different(picture, std::vector<uint32_t>(picture.size(), picture.front())) > 1500);
            previous = std::move(picture);
        }
        CHECK(view::equip(dat, Slot::Back, {2292671, {}, {}}, error));
        CHECK(view::last_status().find("CStowBack -> actionpoint:CHolsterBack") != std::string::npos);
        CHECK(different(hair, frame("ironPack")) > 500);
        view::set_animation(1);
        view::set_anim_time(.5f);
        const auto posed = frame("posedPack");
        CHECK(view::set_character_mode(Mode::Plain));
        CHECK(view::current_animation() == 1);
        CHECK_NEAR(view::anim_time(), .5f, 1e-5);
        CHECK(different(posed, frame("posedPlain")) > 500);
        CHECK(view::set_character_mode(Mode::Game));
        CHECK_EQ(different(posed, frame("posedRestored")), 0);
        view::set_animation(-1);
        // This style has no GEOM meshes at all.
        CHECK(view::equip(dat, Slot::Hair, {35416, {}, {}}, error));
        view::unequip(Slot::Back);
        CHECK(different(withEars, frame("ada")) > 100);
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
        CHECK(!view::wardrobe(i, Slot::Ears).empty());
        CHECK(view::create_character(dat, i, error));
        std::printf("%s: %s\n", name.c_str(), view::last_status().c_str());
        CHECK(view::character_race() == i);
        CHECK(view::animation_count() > 1);
        CHECK(view::wardrobe_variant(35659) == view::equipped(Slot::Legs).fileId);
        CHECK(view::equipped(Slot::Legs).fileId != 0);
        CHECK(view::equipped(Slot::Chest).fileId != 0);
        CHECK(view::equipped(Slot::Ears).fileId != 0);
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

CM_TEST(model_textures, weapon_effects_lighting_and_trays) {
    const char* path = std::getenv("GW2_TEST_BGFX_DAT");
    if (!path || !view::available()) SKIP("set GW2_TEST_BGFX_DAT for D3D11 archive test");
    Gw2Dat dat;
    load_dat_file(dat, path);
    std::string error;
    if (auto tpl = std::getenv("GW2_TEST_TEMPLATE"))
        CHECK(castlemist::tpl::load_from_file(tpl, error));
    HiddenWindow window;
    CHECK(window.hwnd && view::initialize(window.hwnd));
    for (uint32_t file : {2212721, 1601555, 17797, 17582, 17576}) {
        auto base = get_by_base_id(dat, file);
        if (!base) SKIP("model not present");
        CHECK(view::set_model(dat, base - 1, error));
        const std::string name = std::to_string(file);
        view::zoom(0.72f);
        auto select = [](std::string_view prefix) {
            for (int i = 0; i < view::animation_count(); ++i) {
                if (!std::string_view(view::animation_name(i)).starts_with(prefix)) continue;
                view::set_animation(i);
                return true;
            }
            return false;
        };
        auto pixels = frame(name.c_str());
        if (file == 2212721) {
            CHECK(view::uses_shader_time());
            Sleep(90);
            auto later = frame("flameLater");
            castlemist::render::set_show_effects(false);
            auto off = frame("flameOff");
            castlemist::render::set_show_effects(true);
            CHECK(different(pixels, later) > 500);
            // Check the fire outside the blade, excluding animated fissures.
            int fire = 0;
            for (size_t i = 0; i < pixels.size(); ++i)
                if (off[i] == off.front() && ((pixels[i] >> 16) & 255) > 100) ++fire;
            CHECK(fire > 100);
            frame("flameResumed");
            CHECK(select("StowedA"));
            auto stowed = frame("flameStowed");
            for (size_t i = 0; i < pixels.size(); ++i)
                if (off[i] == off.front()) CHECK_EQ(stowed[i], off.front());
        } else if (file == 1601555) {
            // Rest hides the combat splash. It used to span the viewport.
            for (int x = 0; x < 640; ++x) {
                CHECK_EQ(pixels[x], pixels.front());
                CHECK_EQ(pixels[639 * 640 + x], pixels.front());
            }
            CHECK(select("stoweda02"));
            view::set_anim_time(0.8f);
            CHECK(different(pixels, frame("shooshadooPeek")) > 1000);
            CHECK(select("DrawnA"));
            auto drawn = frame("shooshadooDrawn");
            CHECK(different(pixels, drawn) > 1000);
            for (int x = 0; x < 640; ++x) {
                CHECK_EQ(drawn[x], pixels.front());
                CHECK_EQ(drawn[639 * 640 + x], pixels.front());
            }
        } else if (file == 17797) {
            CHECK(std::count_if(pixels.begin(), pixels.end(), [](uint32_t pixel) {
                return (pixel & 0xffffffu) == 0xffffffu;
            }) < 1000);
            const float previous = castlemist::render::light_intensity();
            castlemist::render::set_light_intensity(0.5f);
            auto dim = frame("dimmer");
            castlemist::render::set_light_intensity(previous);
            CHECK(different(pixels, dim) > 5000);
        } else {
            auto entry = extract_entry(dat, base - 1);
            CHECK(entry.model && entry.model->meshes.size() >= 2);
            for (int i : {0, 1}) {
                const auto& mesh = entry.model->meshes[i];
                CHECK(mesh.hasSkin && !mesh.vertices.empty());
                CHECK_EQ(entry.model->joints.at(mesh.vertices.front().bidx[0]).name, std::string("Tray"));
            }
            // Isolate both rigid draws. Their projected centres must travel
            // together, including in the external animation bank.
            for (const char* clip : {"ugmidle", "ugmfidget"}) {
                CHECK(select(clip));
                for (float time : {1.2f, 4.5f}) {
                    view::set_anim_time(time);
                    if (time == 1.2f) frame((name + clip).c_str());
                    auto centre = [&](int draw) {
                        for (int i = 0; i < view::base_draw_count(); ++i)
                            view::set_base_draw_visible(i, i == draw);
                        auto isolated = frame(draw ? "tray" : "snacks");
                        int x = 0, y = 0, n = 0;
                        for (int i = 0; i < int(isolated.size()); ++i)
                            if (isolated[i] != isolated[0]) { x += i % 640; y += i / 640; ++n; }
                        CHECK(n > 5);
                        return std::pair{x / n, y / n};
                    };
                    auto food = centre(0), tray = centre(1);
                    CHECK(std::abs(food.first - tray.first) < 15);
                    CHECK(std::abs(food.second - tray.second) < 15);
                    for (int i = 0; i < view::base_draw_count(); ++i) view::set_base_draw_visible(i, true);
                }
            }
            if (std::getenv("GW2_TEST_FRAME_PREFIX")) {
                CHECK(select(file == 17582 ? "ugmidle" : "ugmfidget"));
                view::set_anim_time(1.2f);
                view::orbit(0.1f, 0.85f);
                view::zoom(0.65f);
                frame((name + "trayAbove").c_str());
            }
        }
    }
}

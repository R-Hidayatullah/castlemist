/// @file
/// @brief Tests for the Win32 shell's non-visual invariants.
///
/// Most of the ui layer needs a real window, so it is exercised by the headless
/// `GW2_*` hooks (see docs/testing.md) rather than from here. What *can* be
/// checked without a window is the part that has silently broken before: the
/// control-id table. Ids are assigned by hand across several ranges, and a
/// duplicate does not fail to compile -- it makes two controls answer to the
/// same WM_COMMAND, so one of them quietly stops working.

#include "test_framework.h"
#include "detail/model_renderer_window.h"

#include "detail/app_state.h"
#include "detail/character_lookup.h"
#include "detail/emotes.h"
#include "detail/explorer.h"
#include "detail/character_import.h"
#include "detail/wardrobe.h"
#include "castlemist/native/gw2model.hpp"

#include <map>
#include <string>
#include <vector>

using namespace castlemist::ui;

CM_TEST(explorer, lists_keep_distinct_ids_model_variants_and_entries_without_models) {
    using namespace castlemist;
    db::ApiCatalog api;
    api.names[db::ApiCatalog::key(302,3)] = L"Springer";
    api.icons[db::ApiCatalog::key(302,3)] = 123;
    api.names[db::ApiCatalog::key(48,3)] = L"Mini White Rabbit";
    core::ExplorerCatalog catalog;
    catalog.items = {
        {302,3,0,0,3,{1750673}}, {302,13,11,0,3,{1750673}},
        {48,3,0,0,0,{23000}}, {48,33,0,0,0,{}},
        {410,3,12,0,4,{50000,50001}}, {410,4,13,0,0,{90000}}
    };
    auto lists = explorerLists(catalog,api,{{11,L"Golden"},{12,L"Elixir"},{13,L"Throne"}});
    int skins=0, variants=0;
    for (const auto& row : lists[0]) if (row.file==1750673) {
        CHECK_EQ(row.defaultSkin,3u);
        CHECK(row.matches(L"rInGe"));
        CHECK((row.priority(L"springer",0)==2)==row.matches(L"#3"));
        ++skins;
    }
    CHECK_EQ(skins,2);
    ExplorerChoice publicSkin{L"Springer  #3",1750673,3,false,true};
    ExplorerChoice variant{L"Springer  #8",1750658,8};
    CHECK(publicSkin.priority(L"springer",0)>variant.priority(L"springer",0));
    for (const auto& row : lists[2]) {
        if (row.matches(L"tonic")) {
            CHECK(row.prop && row.matches(L"lixi") && row.matches(L"5000"));
            ++variants;
        }
        if (row.file==90000) CHECK(!row.prop && row.matches(L"chair"));
    }
    CHECK_EQ(variants,2);
    CHECK(std::any_of(lists[1].begin(),lists[1].end(),[](const auto& r){
        return r.matches(L"white rabbit") && r.matches(L"#3") && r.file==23000;
    }));
    CHECK(std::any_of(lists[1].begin(),lists[1].end(),[](const auto& r){
        return !r.file && r.matches(L"#33") && !r.matches(L"#3");
    }));
}

CM_TEST(character_import, active_tab_skin_dye_holes_and_weapon_set) {
    using namespace castlemist;
    using gw2bgfxview::Slot;
    const auto ch = readCharacter(nlohmann::json::parse(R"({
        "race":"Charr","gender":"Female","active_equipment_tab":2,
        "equipment_tabs":[{"tab":1,"equipment":[]},{"tab":2,"equipment":[
            {"id":10,"slot":"Coat","skin":22,"dyes":[null,123,456,null]},
            {"id":20,"slot":"WeaponA2"},{"id":99,"slot":"WeaponB1"},
            {"id":30,"slot":"HelmAquatic"},{"id":88,"slot":"Ring1"}]}]
    })"));
    CHECK(ch.rig == L"CharrFemale");
    CHECK_EQ(ch.pieces.size(), 2u);
    CHECK(!ch.secondSet);
    CHECK((ch.pieces[0].dyes == db::DyeIds{0,123,456,0}));
    db::ApiCatalog api;
    api.item_skins = {{10, 11}, {20, 33}};
    const std::vector<WardrobeChoice> rows{
        {Slot::Chest,100,11,0,66,11,L"Default"}, {Slot::Chest,200,22,0,66,22,L"Transmuted"},
        {Slot::Shield,300,33,0,66,33,L"Shield"}};
    CHECK_EQ(matchPiece(ch.pieces[0], api, rows).at(0)->file, 200u);
    CHECK_EQ(matchPiece(ch.pieces[1], api, rows).at(0)->file, 300u);
    auto unknown = ch.pieces[0];
    unknown.skin = 999;
    CHECK(matchPiece(unknown, api, rows).empty());
}

CM_TEST(character_import, single_character_ignores_armory_and_uses_set_b_when_alone) {
    const auto ch = readCharacter(nlohmann::json::parse(R"({
        "race":"Human","gender":"Male","equipment":[
           {"id":66,"slot":"WeaponA1","location":"Armory","infusions":[81761]},
           {"id":77,"slot":"WeaponB1","location":"EquippedFromLegendaryArmory","infusions":[86310]}]})"));
    CHECK(ch.secondSet);
    CHECK_EQ(ch.infusion, 86310u);
    CHECK_EQ(ch.pieces.size(), 1u);
    CHECK_EQ(ch.pieces[0].item, 77u);
}

CM_TEST(character_import, skin_infusion_follows_active_land_tab_and_includes_trinkets) {
    const auto ch = readCharacter(nlohmann::json::parse(R"({
        "race":"Human","gender":"Female","equipment_tabs":[
          {"is_active":false,"equipment":[{"slot":"Ring1","infusions":[81761]}]},
          {"is_active":true,"equipment":[
            {"slot":"WeaponB1","id":100,"infusions":[81761]},
            {"slot":"HelmAquatic","id":101,"infusions":[81761]},
            {"slot":"WeaponA1","id":102,"infusions":[37137]},
            {"slot":"Ring2","id":103,"infusions":[null,89005,85833]},
            {"slot":"Coat","id":104,"infusions":[94481]}]}]})"));
    CHECK_EQ(ch.infusion, 85833u);
    CHECK_EQ(ch.pieces.size(), 2u);
    CHECK_FALSE(ch.secondSet);
    const auto plain = readCharacter(nlohmann::json::parse(R"({
        "race":"Asura","gender":"Male","equipment":[{"slot":"Accessory1","infusions":[37137,89005]}]})"));
    CHECK_EQ(plain.infusion, 0u);
}

CM_TEST(emotes, match_decoded_names_and_prefer_loop) {
    using castlemist::model::tokenizeBoneName;
    const auto result = emoteClips({tokenizeBoneName("ugedance"), tokenizeBoneName("ugewave"),
                                    tokenizeBoneName("clap")}, 5, [](int i) {
        constexpr const char* names[] = {"ugedance04", "UGEwave   ", "ugedance08", "ugedance12", "ugmidle"};
        return names[i];
    });
    CHECK_EQ(result.size(), 2u);
    CHECK_EQ(result.at("dance"), 2);
    CHECK_EQ(result.at("wave"), 1);
}

CM_TEST(wardrobe, names_icons_and_item_aliases_follow_the_active_rig) {
    using namespace castlemist;
    using gw2bgfxview::Slot;
    Gw2Dat dat;
    dat.mft_file_id_data_list = {{34231, 10}, {35655, 11}, {35656, 12}};
    extract::composite::Catalog catalog;
    catalog.races.resize(2);
    catalog.races[0].files.push_back({5, 35655, 0, 0, 0, 9, 2});
    catalog.races[1].files.push_back({5, 34231, 0, 0, 0, 9, 2});
    catalog.races[1].files.push_back({6, 35656, 0, 0, 0, 5, 2});
    db::ApiCatalog api;
    api.names[db::ApiCatalog::key(66, 2)] = L"Chainmail Chestpiece";
    api.icons[db::ApiCatalog::key(66, 2)] = 61098;
    api.names[db::ApiCatalog::key(35, 4)] = L"Recruit's Coat";
    api.names[db::ApiCatalog::key(66, 8)] = L"Shield";
    api.equipment = {{66,2,2,35655,11,"Armor/Coat"}, {35,4,2,35655,11,"Armor/Coat"},
                     {66,8,8,67890,13,"Weapon/Shield"}};
    auto rows = buildWardrobe(dat, api, catalog, 1);
    CHECK_EQ(rows.size(), size_t{4});
    for (const auto& row : rows) {
        if (row.slot == Slot::Face) {
            CHECK(row.matches(L"35656") && !row.icon);
        } else if (row.slot == Slot::Chest) {
            CHECK(row.matches(L"mAiL Ch") || row.matches(L"recruit"));
            CHECK(!row.matches(L"shield"));
            CHECK(row.file == 34231 && row.skin == 2 && row.icon == 61098);
        } else CHECK(row.slot == Slot::Shield && row.file == 67890);
    }
}

CM_TEST(model_parts, groups_materials_and_keeps_untagged_meshes_independent_without_clips) {
    ModelPreview model;
    const auto gate = castlemist::model::tokenizeBoneName("gateNorth");
    auto mesh = [&](uint32_t index, uint64_t bone, uint32_t material) {
        auto& m = model.meshes.emplace_back();
        m.sourceIndex = index;
        m.visBone = bone;
        m.materialIndex = material;
        m.vertices.resize(3);
        m.indices = {0, 1, 2};
    };
    mesh(1, gate, 0);
    mesh(2, 0, 1);
    mesh(5, gate, 2);
    mesh(7, 0, 1);
    model.meshes.emplace_back(); // empty geometry
    CHECK(model_variants(model).empty());
    auto parts = model_parts(model);
    CHECK_EQ(parts.size(), 3u);
    CHECK((parts[0].meshes == std::vector<uint32_t>{1, 5}));
    CHECK(parts[1].meshes == std::vector<uint32_t>{2});
    CHECK(parts[2].meshes == std::vector<uint32_t>{7});
    CHECK(parts[1].label != parts[2].label);
    model.joints.emplace_back().name = "rig:bone:gateNorth";
    parts = model_parts(model);
    CHECK_EQ(parts.front().label, std::wstring(L"gateNorth"));
}

CM_TEST(model_parts, overrides_only_selected_meshes_and_preserves_animation) {
    castlemist::model::Visibility vis;
    vis.tracks[17] = {0, 0.5f};
    castlemist::model::MeshOverrides choices;
    choices.meshes = {{3, true}, {8, false}};
    CHECK(choices.shown(3, 17, vis));
    CHECK_FALSE(choices.shown(8, 0, vis));
    CHECK_FALSE(choices.shown(9, 17, vis));
    CHECK(choices.shown(9, 17, vis, 0.75f));
    choices.meshes.clear();
    CHECK_FALSE(choices.shown(3, 17, vis));
    CHECK(choices.shown(8, 0, vis));
}

CM_TEST(model_variants, groups_meshes_by_visible_parts_and_maps_clips_back_to_the_same_row) {
    ModelPreview model;
    for (auto name : {"bone:oldOven", "bone:newOven", "oldPots", "newPots", "upgradePots"}) {
        model.joints.emplace_back().name = name;
        model.meshes.emplace_back().visBone = castlemist::model::tokenizeBoneName(name);
    }
    model.meshes.push_back(model.meshes.front()); // multiple materials on one oven
    model.meshes.emplace_back(); // untagged geometry is shared
    auto hide = [&](std::initializer_list<int> parts) {
        castlemist::model::Visibility vis;
        for (int i : parts) vis.tracks[model.meshes[i].visBone] = {0};
        return vis;
    };
    auto& bank = model.visibility;
    bank.rest = hide({1, 3, 4});
    bank.clips = {bank.rest, bank.rest, hide({0, 1, 2, 3, 4}), hide({1, 2, 3}), hide({0, 3, 4}), hide({0, 2, 4})};
    model.animClips.resize(bank.clips.size());
    model.animClipBank.resize(bank.clips.size());
    const auto rows = model_variants(model);
    CHECK_EQ(rows.size(), 4u);
    CHECK_EQ(rows[0].label, std::wstring(L"Variant - oldOven + oldPots"));
    CHECK((rows[0].clips == std::vector<int>{-1, 0, 1}));
    CHECK_EQ(rows[2].label, std::wstring(L"Variant - newOven + oldPots"));
    CHECK_EQ(rows[3].label, std::wstring(L"Variant - newOven + newPots"));
    for (int row = 1; row < 4; ++row)
        CHECK(rows[row].clips == std::vector<int>{row + 2});
    for (const auto& row : rows) {
        const auto& state = bank.select(row.clips.front());
        auto shown = [&](int i) { return state.shown(model.meshes[i].visBone); };
        CHECK(shown(0) != shown(1));
        CHECK_EQ(shown(2) + shown(3) + shown(4), 1);
    }
}

CM_TEST(model_variants, uses_matching_clip_names_then_numbers_when_joints_are_unnamed) {
    ModelPreview model;
    model.meshes.emplace_back().visBone = 1;
    model.meshes.emplace_back().visBone = 2;
    model.visibility.rest.tracks[2] = {0};
    model.visibility.clips = {model.visibility.rest, model.visibility.rest, {}};
    model.visibility.clips[2].tracks[1] = {0};
    model.animClips.resize(3);
    model.animClips[0].name = "  ";
    auto rows = model_variants(model);
    CHECK_EQ(rows.size(), 2u);
    CHECK_EQ(rows[0].label, std::wstring(L"Variant 1"));
    CHECK_EQ(rows[1].label, std::wstring(L"Variant 2"));

    model.animClips[1].name = "openGate_B";
    model.animClips[2].name = "closedGate_A";
    rows = model_variants(model);
    CHECK_EQ(rows.size(), 2u);
    CHECK_EQ(rows[0].label, std::wstring(L"Variant - openGate_B"));
    CHECK_EQ(rows[1].label, std::wstring(L"Variant - closedGate_A"));
}

CM_TEST(model_variants, ignores_imports_animated_visibility_and_effect_only_changes) {
    ModelPreview model;
    model.meshes.emplace_back().visBone = 1;
    model.meshes.emplace_back().visBone = 2;
    model.visibility.rest.tracks[2] = {0};
    model.visibility.clips.resize(3);
    model.visibility.clips[0].tracks[1] = {0};
    model.visibility.clips[1].tracks[2] = {0, 1};
    model.visibility.clips[2] = model.visibility.rest;
    model.visibility.clips[2].tracks[3] = {0};
    model.animClips.resize(3);
    model.animClipBank = {123, 0, 0};
    CHECK(model_variants(model).empty());
    // A single delayed toggle is also an animation (e.g. the brazier's Off clip).
    model.visibility.clips[1].tracks[2] = {2.96667f};
    CHECK(model_variants(model).empty());
}

CM_TEST(character, lookup_accepts_skin_links_and_strict_numeric_ids) {
    for (const auto& [text, id] : std::vector<std::pair<std::wstring, uint32_t>>{
            {L"[&CmgqAAA=]", 10856}, {L"[&CqErAAA=]", 11169}, {L"[&ChcbAAA=]", 6935},
            {L"[&CoslAAA=]", 9611}, {L"  [&CogZAAA=]\u00a0", 6536}, {L"CmgqAAA", 10856}}) {
        auto input = characterLookup(text);
        CHECK(input.skinLink);
        CHECK_EQ(input.id, id);
    }
    CHECK_EQ(characterLookup(L" 2596928 ").id, 2596928u);
    CHECK_FALSE(characterLookup(L"10856").skinLink);
    for (auto invalid : {L"0", L"4294967296", L"12abc", L"-1", L"[&CmgqAAA=", L"[&CmgqAA==]",
                         L"[&CmgqAAE=]", L"[&BmgqAAA=]", L"[&CmgqAAA=][&CoslAAA=]"})
        CHECK_EQ(characterLookup(invalid).id, 0u);
}

namespace {

struct Id {
    const char* name;
    UINT_PTR value;
};

/// Every control and command id the window uses.
const Id kIds[] = {
    {"ID_FILE_OPEN", ID_FILE_OPEN},
    {"ID_FILE_HOMESTEAD", ID_FILE_HOMESTEAD},
    {"ID_FILE_EXPORT_COMPRESSED", ID_FILE_EXPORT_COMPRESSED},
    {"ID_FILE_EXPORT_DECOMPRESSED", ID_FILE_EXPORT_DECOMPRESSED},
    {"ID_FILE_EXIT", ID_FILE_EXIT},
    {"ID_FILE_LOAD_TEMPLATE", ID_FILE_LOAD_TEMPLATE},
    {"ID_FILE_LOAD_KEYS", ID_FILE_LOAD_KEYS},
    {"ID_FILE_OPEN_INDEX", ID_FILE_OPEN_INDEX},
    {"ID_TOOLS_DECODE_LINK", ID_TOOLS_DECODE_LINK},
    {"ID_TOOLS_CHARACTER", ID_TOOLS_CHARACTER},
    {"ID_TOOLS_MODEL_RENDERER", ID_TOOLS_MODEL_RENDERER},
    {"ID_TOOLS_DECODE_TOKEN", ID_TOOLS_DECODE_TOKEN},
    {"ID_VIEW_THEME_DARK", ID_VIEW_THEME_DARK},
    {"ID_VIEW_THEME_LIGHT", ID_VIEW_THEME_LIGHT},
    {"ID_VIEW_THEME_CUSTOM", ID_VIEW_THEME_CUSTOM},
    {"ID_VIEW_THEME_ACCENT", ID_VIEW_THEME_ACCENT},
    {"ID_TEXT_WRAP", ID_TEXT_WRAP},
    {"ID_TEXT_SMALLER", ID_TEXT_SMALLER},
    {"ID_TEXT_LARGER", ID_TEXT_LARGER},
    {"ID_TEXT_OPTIONS", ID_TEXT_OPTIONS},
    {"ID_TEXT_FONT", ID_TEXT_FONT},
    {"ID_TEXT_NORMAL", ID_TEXT_NORMAL},
    {"ID_TEXT_RESET", ID_TEXT_RESET},
    {"ID_TEXT_LEFT", ID_TEXT_LEFT},
    {"ID_TEXT_CENTER", ID_TEXT_CENTER},
    {"ID_TEXT_RIGHT", ID_TEXT_RIGHT},
    {"ID_TEXT_AUTO", ID_TEXT_AUTO},
    {"ID_TEXT_LIGHT", ID_TEXT_LIGHT},
    {"ID_TEXT_DARK", ID_TEXT_DARK},
    {"ID_TEXT_TABS2", ID_TEXT_TABS2},
    {"ID_TEXT_TABS4", ID_TEXT_TABS4},
    {"ID_TEXT_TABS8", ID_TEXT_TABS8},
    {"ID_UI_FONT", ID_UI_FONT},
    {"ID_UI_RESET", ID_UI_RESET},
    {"ID_UI_AUTOLOAD", ID_UI_AUTOLOAD},
    {"ID_DECODER_FAST", ID_DECODER_FAST},
    {"ID_DECODER_STREAM", ID_DECODER_STREAM},
    {"ID_DECODER_REFERENCE", ID_DECODER_REFERENCE},
    {"ID_DECODER_COMPARE", ID_DECODER_COMPARE},
    {"ID_DECODER_VERIFY_CRC", ID_DECODER_VERIFY_CRC},

    {"ID_LISTVIEW", ID_LISTVIEW},
    {"ID_HEX_BEFORE", ID_HEX_BEFORE},
    {"ID_HEX_AFTER", ID_HEX_AFTER},
    {"ID_INFO_PANEL", ID_INFO_PANEL},
    {"ID_TAB", ID_TAB},
    {"ID_SPLIT_LIST_MIDDLE", ID_SPLIT_LIST_MIDDLE},
    {"ID_SPLIT_MIDDLE_INFO", ID_SPLIT_MIDDLE_INFO},
    {"ID_SPLIT_CONTENT", ID_SPLIT_CONTENT},
    {"ID_SPLIT_CONTENT_H", ID_SPLIT_CONTENT_H},
    {"ID_SEARCH_EDIT", ID_SEARCH_EDIT},
    {"ID_SEARCH_FILEID_CHECK", ID_SEARCH_FILEID_CHECK},
    {"ID_SEARCH_BUTTON", ID_SEARCH_BUTTON},
    {"ID_CLEAR_BUTTON", ID_CLEAR_BUTTON},
    {"ID_FILTER_TYPE", ID_FILTER_TYPE},
    {"ID_FILTER_CONTAINER", ID_FILTER_CONTAINER},

    {"ID_ZOOM_IN", ID_ZOOM_IN},
    {"ID_ZOOM_OUT", ID_ZOOM_OUT},
    {"ID_ROTATE", ID_ROTATE},
    {"ID_FIT", ID_FIT},
    {"ID_MODE_FULL", ID_MODE_FULL},
    {"ID_MODE_PLAIN", ID_MODE_PLAIN},
    {"ID_MODE_WIRE", ID_MODE_WIRE},
    {"ID_MODEL_RESET", ID_MODEL_RESET},
    {"ID_MODE_SKEL", ID_MODE_SKEL},
    {"ID_MODE_SHADER", ID_MODE_SHADER},
    {"ID_MODE_GW2BGFX", ID_MODE_GW2BGFX},
    {"ID_CHARACTER", ID_CHARACTER},
    {"ID_MODEL_VARIANT", ID_MODEL_VARIANT},
    {"ID_MODEL_PARTS", ID_MODEL_PARTS},
    {"ID_PART_LIST", ID_PART_LIST},
    {"ID_RESET_PARTS", ID_RESET_PARTS},
    {"ID_ANIM_COMBO", ID_ANIM_COMBO},
    {"ID_ANIM_PLAY", ID_ANIM_PLAY},
    {"ID_ANIM_SOUND", ID_ANIM_SOUND},
    {"ID_MODEL_SPEED", ID_MODEL_SPEED},
    {"ID_MODEL_SOUND", ID_MODEL_SOUND},
    {"ID_MODEL_VOLUME", ID_MODEL_VOLUME},
    {"ID_LAYER_PROP", ID_LAYER_PROP},
    {"ID_LAYER_ZONE", ID_LAYER_ZONE},
    {"ID_LAYER_COLL", ID_LAYER_COLL},
    {"ID_TEX_FULLRES", ID_TEX_FULLRES},

    {"ID_AUDIO_PLAY", ID_AUDIO_PLAY},
    {"ID_AUDIO_STOP", ID_AUDIO_STOP},
    {"ID_AUDIO_COMBO", ID_AUDIO_COMBO},
    {"ID_AUDIO_SEEK", ID_AUDIO_SEEK},

    {"ID_CONTENT_LIST", ID_CONTENT_LIST},
    {"ID_CONTENT_CHILD", ID_CONTENT_CHILD},
    {"ID_CONTENT_ASSET_LIST", ID_CONTENT_ASSET_LIST},

    {"ID_LIGHT_PREPASS", ID_LIGHT_PREPASS},
    {"ID_ALPHA_TOGGLE", ID_ALPHA_TOGGLE},
    {"ID_IMAGE_BACKGROUND", ID_IMAGE_BACKGROUND},
    {"ID_PIMG_LAYER", ID_PIMG_LAYER},
    {"ID_SUBMESH_COMBO", ID_SUBMESH_COMBO},
    {"ID_LOD_COMBO", ID_LOD_COMBO},
    {"ID_TEX_REDUCED", ID_TEX_REDUCED},
    {"ID_EFFECTS_TOGGLE", ID_EFFECTS_TOGGLE},
    {"ID_LIGHT_SLIDER", ID_LIGHT_SLIDER},
    {"ID_LIGHT_ANGLE", ID_LIGHT_ANGLE},
    {"ID_LIGHT_FOLLOW", ID_LIGHT_FOLLOW},

    {"ID_GIZMO_MOVE", ID_GIZMO_MOVE},
    {"ID_GIZMO_ROTATE", ID_GIZMO_ROTATE},
    {"ID_GIZMO_SCALE", ID_GIZMO_SCALE},
    {"ID_GIZMO_GRID", ID_GIZMO_GRID},
    {"ID_GIZMO_RESET", ID_GIZMO_RESET},
    {"ID_MAP_PREVIEW", ID_MAP_PREVIEW},
    {"ID_CLOTH_TOGGLE", ID_CLOTH_TOGGLE},
    {"ID_STRS_LIST", ID_STRS_LIST},

    {"ID_VIDEO_PLAY", ID_VIDEO_PLAY},
    {"ID_VIDEO_STOP", ID_VIDEO_STOP},
    {"ID_VIDEO_LOOP", ID_VIDEO_LOOP},
    {"ID_VIDEO_MUTE", ID_VIDEO_MUTE},
    {"ID_VIDEO_SEEK", ID_VIDEO_SEEK},
    {"ID_VIDEO_VOLUME", ID_VIDEO_VOLUME},
    {"ID_VIDEO_TRACK", ID_VIDEO_TRACK},
    {"ID_VIDEO_SUBS", ID_VIDEO_SUBS},
    {"ID_VIDEO_CLIP", ID_VIDEO_CLIP},

    {"ID_CL_INPUT", ID_CL_INPUT},
    {"ID_CL_DECODE", ID_CL_DECODE},
    {"ID_CL_OUTPUT", ID_CL_OUTPUT},
    {"ID_CL_SEARCH_BASE", ID_CL_SEARCH_BASE},
    {"ID_CL_SEARCH_FILE", ID_CL_SEARCH_FILE},
    {"ID_CL_CLOSE", ID_CL_CLOSE},
    {"ID_CL_RESOLVE", ID_CL_RESOLVE},
    {"ID_CL_OPEN_ICON", ID_CL_OPEN_ICON},
    {"ID_CL_OPEN_MODEL", ID_CL_OPEN_MODEL},

    {"ID_STATUS_LABEL", ID_STATUS_LABEL},
    {"ID_PROGRESS", ID_PROGRESS},
};

} // namespace

CM_TEST(control_ids, are_unique) {
    std::map<UINT_PTR, std::string> seen;
    for (const Id& id : kIds) {
        auto it = seen.find(id.value);
        if (it != seen.end()) {
            ::castlemist::test::fail(__FILE__, __LINE__,
                            std::string("id ") + std::to_string(id.value) + " is used by both " +
                                it->second + " and " + id.name);
        }
        seen[id.value] = id.name;
    }
    CHECK_EQ(seen.size(), sizeof(kIds) / sizeof(kIds[0]));
}

// Menu commands and child-control ids share one WM_COMMAND stream, so the two
// ranges must not overlap.
CM_TEST(control_ids, menu_and_control_ranges_do_not_overlap) {
    for (const Id& id : kIds) {
        bool is_menu = std::string(id.name).rfind("ID_FILE_", 0) == 0 ||
                       std::string(id.name).rfind("ID_TOOLS_", 0) == 0 ||
                       std::string(id.name).rfind("ID_DECODER_", 0) == 0 ||
                       std::string(id.name).rfind("ID_VIEW_THEME_", 0) == 0;
        if (is_menu) {
            CHECK(id.value >= 1000 && id.value < 2000);
        } else {
            CHECK(id.value >= 2000);
        }
    }
}

CM_TEST(timers, have_distinct_ids) {
    for (auto other : {TIMER_FLY, TIMER_ANIM, TIMER_AUDIO, TIMER_VIDEO})
        CHECK_NE(TIMER_STARTUP, other);
    CHECK_NE(TIMER_ANIM, TIMER_AUDIO);
    CHECK_NE(TIMER_ANIM, TIMER_VIDEO);
    CHECK_NE(TIMER_AUDIO, TIMER_VIDEO);
}

// The two WM_APP messages carry different payload contracts; sharing a value
// would hand a ContentMap pointer to the extract-result handler.
CM_TEST(app_messages, are_distinct_and_above_wm_app) {
    CHECK(WM_APP_EXTRACT_DONE >= WM_APP);
    CHECK(WM_APP_CMAP_DONE >= WM_APP);
    CHECK_NE(WM_APP_EXTRACT_DONE, WM_APP_CMAP_DONE);
}

CM_TEST(layout_metrics, are_positive_and_self_consistent) {
    CHECK(kSplitterThickness > 0);
    CHECK(kMinPaneSize > kSplitterThickness);
    CHECK(kSearchBarHeight > 0);
    CHECK(kTabHeight > 0);
    CHECK(kToolbarHeight > 0);
    CHECK(kStatusBarHeight > 0);
    CHECK(kAudioSeekMax > 0);
    CHECK(kVideoSeekMax > 0);
}

CM_TEST(theme, brushes_are_cached_per_colour) {
    HBRUSH a = theme_brush(kColBg);
    HBRUSH b = theme_brush(kColBg);
    HBRUSH c = theme_brush(kColPanel);
    CHECK(a != nullptr);
    CHECK(a == b);   // the cache must not leak a new brush per repaint
    CHECK(a != c);
}

CM_TEST(content_types, unknown_types_get_a_readable_placeholder) {
    CHECK_EQ(content_type_label(35), std::wstring(L"Item"));
    CHECK(content_type_label(9999).find(L"9999") != std::wstring::npos);
}

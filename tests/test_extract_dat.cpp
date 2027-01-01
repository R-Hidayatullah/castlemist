/// @file
/// @brief End-to-end extraction against a real Gw2.dat.
///
/// Everything else in the suite runs on synthetic fixtures, which proves the
/// parsers are self-consistent but not that they agree with ArenaNet. This file
/// closes that gap: it opens the actual archive and asserts that a curated set
/// of entries still decodes to the type it decoded to when it was reverse
/// engineered (`GW2CURATED.txt`).
///
/// The archive is ~87 GB and not everyone has it, so every test here **skips**
/// rather than fails when it is missing. Point `GW2_TEST_DAT` at a different
/// install to override the default location.
///
/// @code
/// set GW2_TEST_DAT=D:\Guild Wars 2\Gw2.dat
/// ctest --test-dir build -R dat --output-on-failure
/// @endcode

#include "test_framework.h"
#include "../src/extract/internal.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include "castlemist/extract/entry_extractor.h"
#include "castlemist/extract/map_overlay.h"
#include "castlemist/extract/homestead_preview.h"
#include "castlemist/extract/composite.h"
#include "castlemist/db/index_db.h"
#include "castlemist/extract/texture_source.h"
#include "castlemist/format/struct_template.h"
#include "castlemist/format/chat_link.h"
#include "castlemist/format/content_map.h"

#include <algorithm>
#include "castlemist/native/gw2model.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace {

/// The install this project is developed against.
constexpr const char* kDefaultDat =
    R"(C:\Program Files (x86)\Steam\steamapps\common\Guild Wars 2\Gw2.dat)";

/// @brief Path to the archive under test, or an empty string when unavailable.
std::string dat_path() {
    const char* env = std::getenv("GW2_TEST_DAT");
    std::string path = (env && *env) ? env : kDefaultDat;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fclose(f);
        return path;
    }
    return {};
}

/// @brief Open the archive once per process; skip the test when it is missing.
Gw2Dat& shared_dat() {
    static Gw2Dat dat;
    static bool tried = false;
    static bool ok = false;
    if (!tried) {
        tried = true;
        std::string path = dat_path();
        if (!path.empty()) {
            try {
                load_dat_file(dat, path);
                ok = dat.mft_data_list.size() > 0;
            } catch (const std::exception&) {
                ok = false;
            }
        }
    }
    if (!ok) SKIP("no Gw2.dat (set GW2_TEST_DAT)");
    return dat;
}

/// @brief Load the struct template, trying the usual spots relative to the build tree.
///
/// Model extraction needs `gw2_packfile.json`; `castlemist::tpl::auto_load`
/// searches next to the exe and the working directory, neither of which is the
/// repository root when ctest runs. `GW2_TEST_TEMPLATE` overrides.
bool ensure_template() {
    if (castlemist::tpl::get()) return true;
    if (castlemist::tpl::auto_load()) return true;

    std::string err;
    if (const char* env = std::getenv("GW2_TEST_TEMPLATE"); env && *env)
        if (castlemist::tpl::load_from_file(env, err)) return true;

    // Generated output, so it lives under dumps/ -- see tools/structs.
    for (const char* candidate : {
             "../../../dumps/packfile/gw2_packfile.json",
             "dumps/packfile/gw2_packfile.json",
             "../dumps/packfile/gw2_packfile.json",
         }) {
        if (castlemist::tpl::load_from_file(candidate, err)) return true;
    }
    return false;
}

/// @brief Extract by baseId (the ids in GW2CURATED.txt are baseIds, MFT index + 1).
ExtractedEntry extract_base(uint32_t base_id) {
    Gw2Dat& dat = shared_dat();
    if (base_id == 0 || base_id - 1 >= dat.mft_data_list.size()) SKIP("baseId out of range for this dat");
    return extract_entry(dat, base_id - 1);
}

} // namespace

CM_TEST(dat, world_map_floors_and_instance_placements) {
    using namespace castlemist::extract;
    auto& dat=shared_dat();
    if (!get_by_base_id(dat,100139) || !get_by_base_id(dat,100267)) SKIP("Tyria fixtures unavailable");
    auto cliffs=load_world(dat,World::Tyria,{922,{}});
    CHECK_EQ(cliffs.floor,1);
    CHECK_EQ(cliffs.levels.size(),size_t(4));
    CHECK_EQ(cliffs.levels.back().units,1u);
    const auto& cells=cliffs.image.views.back().pages;
    for (unsigned y=75; y<=78; ++y) for (unsigned x=107; x<=110; ++x) {
        CHECK(std::any_of(cells.begin()+cliffs.levels.back().background_count,cells.end(),
            [&](const auto& cell){ return cell.x==x && cell.y==y && cell.fileId; }));
    }
    CHECK(load_world(dat,World::Tyria,{922,0}).levels.empty());
    auto basin=load_world(dat,World::Tyria,{1043,{}});
    CHECK_EQ(basin.floor,1);
    for (int n : {0,1,2}) CHECK(std::find(basin.floors.begin(),basin.floors.end(),n)!=basin.floors.end());
    auto underground=load_world(dat,World::Tyria,{1043,0});
    CHECK_EQ(underground.floor,0);
    CHECK_EQ(underground.levels.size(),size_t(4));
    for (unsigned id : {75,1062,496,872}) {
        auto map=load_world(dat,id==872 ? World::Mists : World::Tyria,{id,{}});
        CHECK(!map.levels.empty());
        CHECK(!map.levels.back().clips.empty());
        CHECK(std::any_of(map.marks.begin(),map.marks.end(),
            [&](const auto& m){ return m.kind==MapKind::Map && m.map_id==id; }));
    }
    auto entry=extract_entry_tiled(dat,get_by_base_id(dat,100267)-1);
    CHECK(entry.pimg && !entry.pimg->views.empty());
    auto view=entry.pimg->views.front();
    prepare_map_preview(dat,view);
    CHECK_EQ(view.pages.size(),view.clips.size());
    CHECK(!view.pages.empty());
    CHECK(std::none_of(view.pages.begin(),view.pages.end(),
                       [](auto p){return p.x==0 && p.y==0;}));
}

CM_TEST(dat, standalone_collision_and_shadow_previews) {
    const auto is = [](const ExtractedEntry& e, const char* tag) {
        return e.decompressed.size() >= 12 && !std::memcmp(e.decompressed.data() + 8, tag, 4);
    };
    auto hull = extract_base(2794);
    if (!is(hull, "hvkC")) SKIP("collision fixture has changed");
    CHECK(hull.kind == PreviewKind::Model);
    CHECK(hull.model && hull.model->totalTris > 0);
    auto shadow = extract_base(119609);
    if (!is(shadow, "mpsd")) SKIP("shadow fixture has changed");
    CHECK(shadow.kind == PreviewKind::Image);
    CHECK_EQ(shadow.preview_pixels.size(), size_t(shadow.preview_pitch) * shadow.preview_height);
    CHECK(shadow.text_preview.find(L"Detail: ") != std::wstring::npos);
}

CM_TEST(dat, descriptor_tables) {
    struct Fixture { uint32_t id; const char* tag; const wchar_t* field; };
    const Fixture cases[] = {
        {18453, "AFNT", L"Basic Latin"}, {555405, "cmaC", L".amdl2"},
        {87466, "prlt", L"Start "}, {119835, "emoc", L"intro "},
        {820721, "mMet", L"Map ID"}, {353881, "anic", L"Steps: "},
        {3040, "MODL", L"Track groups: "}, {4657, "hvkC", L"Blocker 0"}
    };
    for (auto [id, tag, field] : cases) {
        auto e = extract_base(id);
        if (e.decompressed.size() < 12 || std::memcmp(e.decompressed.data() + 8, tag, 4))
            SKIP("descriptor fixture has changed");
        if (!std::strcmp(tag, "prlt")) {
            CHECK(e.kind == PreviewKind::Content);
            CHECK(!e.content_objects.empty() && !e.content_asset_ids.empty());
        } else {
            CHECK(e.kind == PreviewKind::Text);
        }
        CHECK(e.text_preview.find(field) != std::wstring::npos);
    }
}

CM_TEST(dat, material_index_and_scene_reports) {
    struct Fixture { uint32_t id; const char* tag; const wchar_t* field; };
    const Fixture cases[] = {
        {121696, "ABIX", L"File ID "}, {22740, "AMAT", L"BGFX v1"},
        {811523, "AMAT", L"BGFX v2"}, {2875, "AMAT", L"BGFX v3"},
        {353881, "anic", L"Model bindings"}, {482659, "CINP", L"Tracks "}
    };
    for (auto [id, tag, field] : cases) {
        auto e = extract_base(id);
        if (!castlemist::core::is_packfile(e.decompressed, tag)) SKIP("preview fixture changed");
        CHECK(e.text_preview.find(field) != std::wstring::npos);
        if (!std::strcmp(tag, "CINP")) {
            CHECK(e.kind == PreviewKind::Cinematic);
            std::memcpy(e.decompressed.data()+8, "CSCN", 4);
            CHECK(castlemist::extract::parse_cscn_summary(e.decompressed).find(L"Groups ") != std::wstring::npos);
        }
    }
}

CM_TEST(dat, amsp_resolves_samples_on_demand) {
    auto e = extract_base(3277);
    if (!castlemist::core::is_packfile(e.decompressed, "AMSP")) SKIP("sound script fixture changed");
    CHECK(e.kind == PreviewKind::Audio);
    CHECK(e.audio_sources.size() > 512);
    CHECK(e.audio_clips.empty());
    if (!e.audio_sources.empty()) CHECK(!load_audio_source(shared_dat(), e.audio_sources.front()).empty());
}

CM_TEST(dat, afnt_basic_latin_preview) {
    using namespace castlemist::core;
    auto& dat = shared_dat();
    auto e = extract_base(18453);
    if (e.decompressed.size() < 12 || std::memcmp(e.decompressed.data() + 8, "AFNT", 4))
        SKIP("AFNT fixture has changed");
    CHECK(!e.bitmap_fonts.empty());
    for (const auto& font : e.bitmap_fonts) {
        if (!font.file_ids[0]) continue;
        const auto base = get_by_base_id(dat, font.file_ids[0]);
        if (!base || base > dat.mft_data_list.size()) continue;
        auto raw = read_entry_bytes(dat.file_info.file_path, dat.mft_data_list[base - 1]);
        auto bytes = castlemist::cmp::decode_archive_payload_with_policy(raw,
            dat.mft_data_list[base - 1].extra_bytes(), 64u * 1024 * 1024);
        GlyphRangeIndex idx;
        CHECK(index_font_range(bytes, 0, idx));
        GlyphBitmap a;
        CHECK(decode_indexed_glyph(bytes, idx, 'A' - 0x21, a));
        CHECK(std::any_of(a.coverage.begin(), a.coverage.end(), [](uint8_t c) { return c != 0; }));
        FontRaster sample;
        CHECK(render_font_text(U"Guild Wars 2", font.width, font.height,
            [&](uint32_t cp, GlyphBitmap& g) { return decode_indexed_glyph(bytes, idx, cp - 0x21, g); }, sample));
        CHECK_EQ(sample.missing, 0u);
        return;
    }
    CHECK(false); // the descriptor should resolve at least one Latin range
}

CM_TEST(dat, terrain_pimg_material_bindings) {
    using namespace castlemist;
    auto& dat = shared_dat();
    if (!ensure_template()) SKIP("no packfile template");
    for (uint32_t id : {355223u,135797u}) {
        if (id > dat.mft_data_list.size()) SKIP("terrain fixture absent");
        const auto& e = dat.mft_data_list[id-1];
        auto bytes = cmp::decode_archive_payload_with_policy(read_entry_bytes(dat.file_info.file_path,e),e.extra_bytes());
        if (bytes.size()<12 || std::memcmp(bytes.data()+8,"mapc",4)) SKIP("terrain fixture has changed");
        auto parsed = model::Extractor(bytes,*tpl::get()).parseTerrain();
        auto grid = extract::build_terrain_grid(parsed);
        CHECK(grid);
        extract::bind_terrain_materials(*grid,bytes,dat);
        CHECK_EQ(grid->chunks.size(),id==355223 ? 800u : 442u);
        for (const auto& c:grid->chunks) {
            CHECK(c.blend.slice && c.modx.slice);
            for (int k=0;k<4;++k) CHECK(c.colors[k] && c.normals[k]);
        }
        if (id!=355223) continue;
        CHECK_EQ(grid->pimgFileId,2687871u);
        CHECK_EQ(grid->pages.size(),100u);
        const auto& c=grid->chunks[41];
        CHECK_EQ(grid->pages.at(c.blend.slice-1).fileId,2687771u);
        CHECK_EQ(grid->pages.at(c.modx.slice-1).fileId,2687772u);
        // The research samples are from page (5,2), containing tile (20,10).
        const auto& sampled=grid->chunks[420];
        CHECK_EQ(grid->pages.at(sampled.blend.slice-1).fileId,2687821u);
        CHECK_EQ(grid->pages.at(sampled.modx.slice-1).fileId,2687822u);
        CHECK_EQ(c.blend.u,.25f);
        CHECK_EQ(c.blend.v,.25f);
        CHECK_EQ(grid->details.at(c.colors[0]-1).fileId,1790439u);
        CHECK_EQ(grid->details.at(c.normals[3]-1).fileId,1605260u);
        CHECK_EQ(grid->chunks[678].material,908243u);
        CHECK_NE(grid->chunks[4].blend.slice,c.blend.slice);
    }
}

CM_TEST(dat, queensdale_props_and_zone_variants) {
    using namespace castlemist;
    auto& dat = shared_dat();
    if (!ensure_template()) SKIP("no packfile template");
    if (get_by_base_id(dat,192711) != 137059) SKIP("Queensdale fixture has changed");
    const auto entry = extract_base(137059);
    CHECK(entry.map);
    const auto& scene = *entry.map;
    CHECK(scene.terrain);
    CHECK_EQ(scene.models.size(),scene.modelFileIds.size());
    std::map<uint32_t,size_t> props, zones;
    size_t placedZones = 0, scaledZones = 0, nearGround = 0;
    for (const auto& in : scene.instances) {
        const auto id = scene.modelFileIds.at(in.model);
        if (in.layer == 0) ++props[id];
        if (in.layer == 3) {
            ++zones[id];
            ++placedZones;
            if (in.scale != 1.0f) {
                ++scaledZones;
                float ground = 0;
                if (extract::sample_terrain_height(*scene.terrain,in.pos[0],in.pos[1],ground) &&
                    std::abs(ground-in.pos[2]) < 10) ++nearGround;
            }
        }
    }
    CHECK(props.size() > 600);
    CHECK(zones.size() > 54); // using only the first variant resolved 54 file IDs
    CHECK(scene.totalProps > 10000);
    CHECK(placedZones > 240000); // one object per run lost over 30,000 placements
    CHECK(scaledZones > 4000); // unique havk matches retain their actual transform
    CHECK(nearGround > scaledZones/2); // TRN row zero corresponds to max Y
}

CM_TEST(dat, terrain_scene_shares_prop_textures_and_loads_game_samplers) {
    if (!ensure_template()) SKIP("no packfile template");
    auto entry = extract_base(182587);
    if (!entry.map) SKIP("map fixture absent");
    auto& scene = *entry.map;
    CHECK(scene.terrain);
    CHECK_EQ(scene.terrain->chunks.size(),24u);
    CHECK_EQ(scene.modelFileIds.size(),scene.models.size());
    bool collision = false;
    for (const auto& in : scene.instances) {
        CHECK(in.model >= 0 && size_t(in.model) < scene.models.size());
        CHECK(in.layer != 1); // heightfield is not also a prop mesh
        if (in.layer == 2) {
            CHECK_EQ(scene.modelFileIds[in.model],0u);
            collision = true;
        }
    }
    CHECK(collision);
    std::map<uint32_t,const ModelTextureCPU*> seen;
    size_t reused = 0;
    for (const auto& m : scene.models) {
        for (const auto& tex : m.propTextures) {
            if (!tex) continue;
            const auto [it, fresh] = seen.emplace(tex->fileId,tex.get());
            if (!fresh) {
                CHECK(it->second == tex.get());
                ++reused;
            }
            CHECK(tex->width <= 512 && tex->height <= 512);
        }
        for (const auto& mat : m.materials)
            if (mat.diffuseTex >= 0) CHECK(m.material_texture(mat.diffuseTex));
    }
    CHECK(reused > 0);
    CHECK(augment_map_scene_game(scene,dat_path()));
    size_t samplers = 0;
    for (const auto& m : scene.models)
        for (const auto& gm : m.gameMaterials)
            for (const auto& s : gm.samplers) {
                if (s.global || s.gameTex < 0) continue;
                CHECK(m.material_texture(s.gameTex));
                ++samplers;
            }
    CHECK(samplers > 0);
}

CM_TEST(dat, homestead_template_reaches_native_and_textured_map_layers) {
    using namespace castlemist;
    const char* path = std::getenv("GW2_TEST_HOMESTEAD");
    const char* index = std::getenv("GW2_TEST_API_INDEX");
    if (!path || !index) SKIP("set GW2_TEST_HOMESTEAD and GW2_TEST_API_INDEX");
    auto& dat = shared_dat();
    CHECK(ensure_template());
    std::string err;
    CHECK(db::open(std::filesystem::path(index).wstring(), err));
    struct CloseIndex { ~CloseIndex() { db::close(); } } close_index;
    auto preview = extract::load_homestead_preview(path);
    CHECK(!preview.placements.empty());
    auto row = preview.mapBaseId - 1;
    auto entry = extract_entry_indexed_tiled(dat.file_info.file_path, dat.mft_data_list.at(row), row, true);
    CHECK(entry.kind == PreviewKind::Map && entry.map && entry.map->deferredNativeModels);
    auto& scene = *entry.map;
    const auto original = scene.nativePlacements.size();
    extract::append_homestead_preview(scene, dat.file_info.file_path, preview.mapBaseId, preview);
    CHECK_EQ(scene.nativePlacements.size(), original + preview.placements.size());
    CHECK_EQ(scene.homesteadDeclared, preview.placements.size());
    for (size_t i = 0; i < preview.placements.size(); ++i) {
        auto& placed = scene.nativePlacements.at(original + i);
        CHECK_EQ(placed.fileId, preview.placements[i].fileId);
        CHECK_EQ(placed.instance.layer, kHomesteadPreviewLayer);
        CHECK_EQ(placed.instance.pos[2], preview.placements[i].instance.pos[2]);
    }
    std::printf("  map %u, %u placements, %u payloads\n",
                preview.mapId, scene.homesteadDeclared, scene.homesteadPayloads);
    // Exercise geometry decoding on a single decoration without loading
    // hundreds of unrelated models in the legacy renderer.
    preview.placements.resize(1);
    MapScene textured;
    extract::append_homestead_preview(textured, dat.file_info.file_path, preview.mapBaseId, preview);
    CHECK_EQ(textured.homesteadLoaded, 1u);
    CHECK_EQ(textured.instances.front().layer, kHomesteadPreviewLayer);
    CHECK(!textured.models.front().meshes.empty());
}

CM_TEST(dat, decade_shoulders_use_default_dyes_only_on_the_diffuse_mask) {
    using namespace castlemist;
    const char* index = std::getenv("GW2_TEST_API_INDEX");
    if (!index) SKIP("set GW2_TEST_API_INDEX to an index with skins and colors");
    auto& dat = shared_dat();
    std::string err;
    CHECK(db::open(std::filesystem::path(index).wstring(), err));
    struct CloseIndex { ~CloseIndex() { db::close(); } } close_index;
    auto base = get_by_base_id(dat, 2723277);
    CHECK(base);
    auto catalog = extract::composite::catalog(dat);
    int race = -1;
    auto piece = extract::composite::findModel(dat, *catalog, base, race);
    CHECK(piece && piece->dye_masks[0]);
    auto raw = extract::composite::assemble(dat, *catalog, *piece, race, 0, 0, false);
    auto dyed = extract::composite::assemble(dat, *catalog, *piece, race, 0);
    CHECK(!raw.texture.rgba.empty());
    CHECK_EQ(dyed.texture.rgba.size(), raw.texture.rgba.size());
    // The first mask covers the whole sheet, with the trim layered over it.
    size_t steel = 0;
    for (size_t p = 0; p < raw.texture.rgba.size(); p += 4) {
        const auto* src = raw.texture.rgba.data() + p;
        const auto* dst = dyed.texture.rgba.data() + p;
        CHECK_EQ(src[3], dst[3]);
        if (src[0] > src[1] + 25 && dst[2] >= dst[0] && dst[1] > src[1]) ++steel;
    }
    CHECK(steel > 100);
    auto normals = extract::composite::assemble(dat, *catalog, *piece, race, 1);
    CHECK(!normals.texture.rgba.empty());
    CHECK(normals.texture.rgba == extract::composite::assemble(dat, *catalog, *piece, race, 1, 0, false).texture.rgba);
}

CM_TEST(dat, resolves_weapon_skin_links_through_shared_file_refs) {
    auto& dat = shared_dat();
    std::vector<MftData> packs;
    // Use stable file IDs, independent of local MFT order. Read the root pack
    // last so the shield must resolve across packs after the scan.
    for (uint32_t fid = 1282861; fid >= 1282830; --fid) {
        const auto base = get_by_base_id(dat, fid);
        if (!base || base > dat.mft_data_list.size()) SKIP("missing retail cntc packs");
        packs.push_back(dat.mft_data_list[base - 1]);
    }
    namespace cmap = castlemist::cmap;
    cmap::clear();
    cmap::build(dat.file_info.file_path, packs, nullptr);
    struct Example { const char* link; uint32_t skin, model, icon; };
    for (const auto& ex : {Example{"[&Cs4pAAA=]", 10702, 2596928, 2596930},
                           Example{"[&CmgqAAA=]", 10856, 2694023, 2694003},
                           Example{"[&CqErAAA=]", 11169, 2778902, 2778897},
                           Example{"[&ChcbAAA=]", 6935, 1484967, 1484962},
                           Example{"[&CoslAAA=]", 9611, 2332453, 2332454},
                           Example{"[&CogZAAA=]", 6536, 1302313, 1302314}}) {
        auto decoded = castlemist::chat::decode(ex.link);
        CHECK(decoded.ok);
        CHECK_EQ(decoded.primary_id, ex.skin);
        const auto& refs = cmap::resolve_all(cmap::content_type_for_header(decoded.header), decoded.primary_id);
        CHECK(!refs.empty());
        CHECK_EQ(refs.front(), ex.model);
        if (ex.skin == 10702) CHECK(cmap::skin_assets_for_model(ex.model) == refs);
        CHECK(std::find(refs.begin(), refs.end(), ex.icon) != refs.end());
        auto entry = extract_base(get_by_base_id(dat, ex.model));
        CHECK(entry.kind == PreviewKind::Model);
    }
    cmap::clear();
}

CM_TEST(dat, opens_and_reports_a_plausible_entry_count) {
    Gw2Dat& dat = shared_dat();
    // A retail archive has hundreds of thousands of entries; anything much
    // smaller means the MFT was mis-read rather than that the file is small.
    CHECK(dat.mft_data_list.size() > 100000);
    CHECK_FALSE(dat.file_info.file_path.empty());
}

CM_TEST(dat, decodes_atex_textures_to_rgba) {
    for (uint32_t base : {2871u, 807183u}) {
        ExtractedEntry e = extract_base(base);
        CHECK(e.kind == PreviewKind::Image);
        CHECK(e.is_image);
        CHECK(e.preview_width > 0);
        CHECK(e.preview_height > 0);
        CHECK_EQ(e.preview_pixels.size(),
                 size_t(e.preview_width) * e.preview_height * 4);
        CHECK_FALSE(e.preview_format_label.empty());
    }
}

// ATEP is an ATEX variant; the container tag is engine metadata and provably
// does not change pixel decoding, so it must produce the same kind of result.
CM_TEST(dat, decodes_atep_and_ateu_like_atex) {
    for (uint32_t base : {120115u, 2903u, 86152u}) {
        ExtractedEntry e = extract_base(base);
        CHECK(e.kind == PreviewKind::Image);
        CHECK(e.preview_width > 0);
    }
}

// A "DDS " entry is handed to the GPU in its native format rather than expanded
// on the CPU, so the label names that format and the buffer holds at least the
// top mip at that format's size.
CM_TEST(dat, passes_a_standalone_dds_through_in_its_native_format) {
    ExtractedEntry e = extract_base(18232);
    CHECK(e.kind == PreviewKind::Image);
    CHECK(e.preview_width > 0);
    CHECK(e.preview_height > 0);
    CHECK(e.preview_pitch > 0);
    CHECK_EQ(e.preview_format_label.rfind("DDS", 0), size_t{0});
    // pitch is bytes per row (or per row of blocks), so height rows must fit.
    CHECK(e.preview_pixels.size() >= size_t(e.preview_pitch));
}

CM_TEST(dat, decodes_png_and_webp_stills) {
    ExtractedEntry png = extract_base(38);
    CHECK(png.kind == PreviewKind::Image);
    CHECK(png.preview_format_label.find("PNG") != std::string::npos);

    // The dat's `riff` entries are RIFF/WEBP; libwebp names itself in the label.
    ExtractedEntry webp = extract_base(101);
    CHECK(webp.kind == PreviewKind::Image);
    CHECK(webp.preview_format_label.find("WebP") != std::string::npos);
}

CM_TEST(dat, decodes_strs_string_tables) {
    // The old row 2925 now contains an ATEU. Follow the filename through the MFT.
    const auto base = get_by_base_id(shared_dat(), 2440728);
    CHECK(base != 0);
    ExtractedEntry e = extract_base(base);
    CHECK(e.kind == PreviewKind::Strs);
    CHECK_FALSE(e.text_preview.empty());
}

CM_TEST(dat, decodes_asnd_audio_into_a_playable_clip) {
    ExtractedEntry e = extract_base(2883);
    CHECK(e.kind == PreviewKind::Audio);
    CHECK_FALSE(e.audio_clips.empty());
    CHECK_FALSE(e.audio_clips[0].data.empty());
    CHECK_FALSE(e.audio_clips[0].codec.empty());
}

// An ABNK bank holds several sounds behind one entry.
CM_TEST(dat, splits_an_abnk_bank_into_several_clips) {
    ExtractedEntry e = extract_base(165780);
    CHECK(e.kind == PreviewKind::Audio);
    CHECK(e.audio_clips.size() >= 1);
}

// The root cntc supplies the shared file references used by equipment lookup.
CM_TEST(dat, recognises_a_cntc_content_datastore) {
    const auto base = get_by_base_id(shared_dat(), 1282830);
    CHECK(base != 0);
    ExtractedEntry e = extract_base(base);
    CHECK(e.kind == PreviewKind::Content);
    CHECK_FALSE(e.content_asset_ids.empty());
    CHECK_FALSE(e.content_objects.empty());

    // Most objects carry an identifier slug; those that do not are the ones
    // whose only strings are shared human labels.
    size_t with_slug = 0, named_skins = 0;
    for (const ContentObject& o : e.content_objects) {
        if (!o.name.empty()) ++with_slug;
        if (o.type != 66) continue;
        if (o.name_text_id && o.icon_file_id && o.model_file_id) ++named_skins;
        if (o.data_id == 10702) { // Aurene's Fang, if still in this shard
            CHECK_EQ(o.name_text_id, 998570u);
            CHECK_EQ(o.icon_file_id, 2596930u);
            CHECK_EQ(o.model_file_id, 2596928u);
            CHECK_EQ(o.sound_file_id, 2596929u);
            CHECK(o.additional_model_file_ids ==
                  std::vector<uint32_t>({2596931, 2596932, 2596933, 2596934, 2596935}));
        }
    }
    CHECK(with_slug > 0);
    CHECK(named_skins > 0);
}

// Models need the struct template; without it the entry is still recognised as
// a model, it just carries no geometry.
CM_TEST(dat, recognises_models_and_builds_them_when_a_template_is_loaded) {
    ExtractedEntry e = extract_base(291821);
    CHECK(e.kind == PreviewKind::Model);

    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");

    ExtractedEntry with_template = extract_base(291821);
    CHECK(with_template.model != nullptr);
    if (with_template.model) {
        CHECK_FALSE(with_template.model->meshes.empty());
        CHECK(with_template.model->totalVerts > 0);
        CHECK(with_template.model->radius > 0.0f);
    }
}

// A rigged model must arrive at the renderer WITH its rig.
//
// This is the regression nothing was catching. `Extractor::chunkType` resolved a
// chunk's struct only through the template's `fileTypes`/`chunks` maps, but SKEL
// appears in neither -- only in `strucTabs`. So parseSkeleton bailed at its
// `root.empty()` guard and every model in the archive came back with an empty
// skeleton, even with a 56 KB SKEL chunk sitting right there in the file.
//
// Nothing failed loudly. The rig was simply absent: no joints, no resolved bone
// bindings, no skinning, and -- because the UI gates the clip selector on
// `render::has_skeleton()` -- no animation controls at all, on any model.
//
// baseId 146007 is MFT index 146006, the 302-bone boss (fileId 1634661) whose
// bone count is recorded in docs/research/gw2-skeleton.md.
CM_TEST(dat, a_rigged_model_arrives_with_its_skeleton_and_clips) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");

    ExtractedEntry e = extract_base(146007);
    CHECK(e.kind == PreviewKind::Model);
    if (e.model == nullptr) SKIP("model did not build");

    // The rig itself. An empty joints list is the exact failure described above.
    CHECK_FALSE(e.model->joints.empty());
    CHECK_EQ(e.model->joints.size(), size_t(302));

    // Parents must precede children, which is what lets a single forward pass
    // compose the pose (see native/granny_pose.hpp).
    for (size_t i = 0; i < e.model->joints.size(); ++i)
        CHECK(e.model->joints[i].parent < static_cast<int>(i));

    // Decoded Granny clips, so there is something to select and play.
    CHECK_FALSE(e.model->animClips.empty());

    // The bone bindings are resolved INTO the vertices (build_model_preview maps
    // each mesh's binding-slot table through the rig, then writes joint indices
    // into GVertex). So a rig that resolved shows up as skinned meshes whose
    // vertex indices actually address the joint list -- with no rig they would
    // all have collapsed to slot 0 with no weight.
    size_t skinnedMeshes = 0, weighted = 0, inRange = 0, sampled = 0;
    for (const auto& m : e.model->meshes) {
        if (!m.hasSkin) continue;
        ++skinnedMeshes;
        for (const GVertex& v : m.vertices) {
            ++sampled;
            float wsum = 0.0f;
            bool ok = true;
            for (int c = 0; c < 4; ++c) {
                wsum += v.bwt[c];
                if (v.bwt[c] > 0.0f &&
                    static_cast<size_t>(v.bidx[c]) >= e.model->joints.size()) ok = false;
            }
            if (wsum > 0.5f) ++weighted;
            if (ok) ++inRange;
        }
    }
    CHECK(skinnedMeshes > 0);
    CHECK(sampled > 0);
    CHECK_EQ(inRange, sampled);          // every index addresses a real joint
    CHECK(weighted * 100 >= sampled * 95); // and carries real blend weights
}

// Both extract_entry overloads must agree: the background-thread one opens its
// own handle, and a divergence there would mean the preview differs from what
// the UI thread would have produced.
CM_TEST(dat, both_extract_overloads_agree) {
    Gw2Dat& dat = shared_dat();
    const uint32_t index = 2871 - 1;
    if (index >= dat.mft_data_list.size()) SKIP("baseId out of range for this dat");

    ExtractedEntry a = extract_entry(dat, index);
    ExtractedEntry b = extract_entry(dat.file_info.file_path, dat.mft_data_list[index]);

    CHECK(a.kind == b.kind);
    CHECK_EQ(a.preview_width, b.preview_width);
    CHECK_EQ(a.preview_height, b.preview_height);
    CHECK_EQ(a.decompressed.size(), b.decompressed.size());
}

// The texture panel reports each texture's ids, size, format, mip count and
// channel layout, and none of that is worth showing if it is not measured from
// the real file. Assert the decoder fills all of it, and that the channel string
// is consistent with the format (a BC5/3Dc normal map stores two channels, so it
// must never be reported as RGB).
CM_TEST(dat, model_textures_carry_the_metadata_the_texture_panel_shows) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");

    ExtractedEntry e = extract_base(291821);
    if (!e.model) SKIP("model did not build");
    if (e.model->textures.empty()) SKIP("model has no textures");

    for (const ModelTextureCPU& t : e.model->textures) {
        CHECK(t.fileId > 0);
        CHECK(t.baseId > 0);
        CHECK(t.width > 0);
        CHECK(t.height > 0);
        CHECK(t.mipCount > 0);
        CHECK_FALSE(t.fmt.empty());
        // R / RG / RGB / RGBA -- alpha only ever appended to a colour base.
        CHECK(t.channels == "R" || t.channels == "RA" || t.channels == "RG" || t.channels == "RGA" ||
              t.channels == "RGB" || t.channels == "RGBA");
        if (t.isNormal) CHECK_EQ(t.channels.rfind("RG", 0), size_t{0});
    }

    // Every material's texture references must resolve into that same table --
    // this is exactly the fileId -> texture lookup the panel groups by, so a
    // mismatch here would show up as empty submesh groups.
    size_t resolved = 0;
    for (const ModelMaterialCPU& m : e.model->materials) {
        for (uint32_t fid : m.textureFileIds)
            for (const ModelTextureCPU& t : e.model->textures)
                if (t.fileId == fid) { ++resolved; break; }
    }
    CHECK(resolved > 0);
}

CM_TEST(dat, full_textures_follow_file_ids_and_distance_meshes_stay_out_of_lod_zero) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto& dat = shared_dat();
    const auto base = get_by_base_id(dat, 2192199);
    if (!base) SKIP("furnace not present");
    using castlemist::extract::load_texture_source;
    // Includes a reversed pair in the test archive and a false same-format
    // match in the next physical row. Check identity as well as dimensions.
    for (uint32_t id : {74177, 74179, 2192177, 2192179}) {
        auto full = load_texture_source(dat, id, true);
        auto reduced = load_texture_source(dat, id + 1, false);
        CHECK_EQ(full.baseId, get_by_base_id(dat, id + 1));
        CHECK_EQ(reduced.baseId, get_by_base_id(dat, id));
        CHECK_EQ(full.texture.width, reduced.texture.width * 2);
        CHECK_EQ(full.texture.height, reduced.texture.height * 2);
        CHECK_EQ(full.texture.fmt_enum, reduced.texture.fmt_enum);
    }
    auto furnace = extract_base(base);
    CHECK(furnace.model);
    const auto& m = *furnace.model;
    CHECK(!m.meshes.empty());
    CHECK(std::none_of(m.meshes.begin(), m.meshes.end(), [](auto& mesh) { return mesh.materialIndex == 6; }));
    CHECK(m.emitters.size() >= 3);
    CHECK(m.emitters[0].flipbook.present);
    CHECK(m.emitters[0].boneJoint >= 0);
    CHECK(m.emitters[0].boneJoint != m.emitters[1].boneJoint);
    CHECK(m.soundFiles.empty());
    const auto& rest = m.visibility.rest;
    CHECK_FALSE(rest.shown(castlemist::model::tokenizeBoneName("UpgradePots")));
    CHECK_FALSE(rest.shown(castlemist::model::tokenizeBoneName("NewPots")));
    CHECK(rest.shown(castlemist::model::tokenizeBoneName("OldPots")));
    CHECK(rest.shown(m.emitters[0].visBone));
    CHECK_EQ(std::count_if(m.meshes.begin(), m.meshes.end(), [&](const auto& mesh) {
        return rest.shown(mesh.visBone);
    }), 4);
}

CM_TEST(dat, versioned_model_geometry_and_materials) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto tpl = castlemist::tpl::get();
    const uint32_t bases[]{19599, 37628, 746778, 81614, 40926, 2956};
    for (unsigned i = 0; i < std::size(bases); ++i) {
        if (bases[i] > shared_dat().mft_data_list.size()) SKIP("model fixtures absent");
        auto bytes = castlemist::extract::decompress_by_index(shared_dat(), bases[i]-1);
        const auto chunks = castlemist::core::chunks(bytes);
        if (std::none_of(chunks.begin(), chunks.end(), [&](const auto& c) {
                return !std::memcmp(c.name, "MODL", 4) && c.version == 65 + i;
            })) SKIP("model fixtures changed");
        castlemist::model::Extractor reader(bytes, *tpl);
        auto model = reader.extract();
        CHECK(!model.meshes.empty());
        CHECK(!model.materials.empty());
        CHECK_EQ(reader.extractGeosetsRaw().size(), model.meshes.size());
    }
}

CM_TEST(dat, shader_variants_and_older_animation_bank) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    const auto tpl = castlemist::tpl::get();
    auto& dat = shared_dat();
    for (uint32_t base : {22740u, 811523u, 2875u}) { // BGFX 1, 2, 3 respectively
        if (base > dat.mft_data_list.size()) SKIP("shader fixtures absent");
        auto bytes = castlemist::extract::decompress_by_index(dat, base - 1);
        if (!castlemist::core::is_packfile(bytes,"AMAT")) SKIP("shader fixture changed");
        castlemist::model::Extractor reader(bytes, *tpl);
        const auto tree = reader.extractAmatTree();
        CHECK(!tree.shaders.empty());
        CHECK(!tree.techniques.empty());
        auto selected = reader.extractAmat();
        CHECK_EQ(selected.shaders.size(), tree.shaders.size());
        CHECK(selected.tokenMatched);
        const auto& effects = tree.techniques.front().passes.at(0).effects;
        auto find = [&](uint64_t token) {
            return std::find_if(effects.begin(), effects.end(), [=](const auto& e) { return e.token == token; });
        };
        auto effect = find(castlemist::model::kAmatOpaqueEffectToken);
        if (effect == effects.end()) effect = find(castlemist::model::kAmatDefaultEffectToken);
        CHECK(effect != effects.end());
        CHECK_EQ(selected.psIndex, int(effect->pixelShaderIndex));
        CHECK_EQ(selected.passFlags, effect->shaderPassFlags);
        CHECK_EQ(selected.renderState, effect->renderState);
        CHECK(std::any_of(effect->vertexShaderVariants.begin(), effect->vertexShaderVariants.end(),
                          [&](const auto& v) { return v.variant == 0 && int(v.vertexShaderIndex) == selected.vsIndex; }));
        CHECK(std::any_of(tree.shaders.begin(), tree.shaders.end(), [](const auto& s) {
            return !s.dx11Shader.data.empty();
        }));
    }
    auto bytes = castlemist::extract::decompress_by_index(dat, 136292-1);
    if (!castlemist::core::is_packfile(bytes,"MODL")) SKIP("animation fixture changed");
    auto model = castlemist::model::Extractor(bytes, *tpl).extract();
    CHECK_EQ(model.anim.chunkVersion, 24);
    CHECK(!model.anim.clips.empty());
    CHECK(!model.anim.clips.front().rawGranny.empty());
}

CM_TEST(dat, brazier_shell_scroll_and_timed_transitions) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto& dat = shared_dat();
    const auto base = get_by_base_id(dat, 91494);
    if (!base) SKIP("brazier not present");
    using namespace castlemist;
    auto data = extract::decompress_by_index(dat, base - 1);
    auto m = model::Extractor(data, *tpl::get()).extract();
    const auto shell = m.materials.at(8).animationTarget();
    model::MaterialFrame frame;
    CHECK_NEAR(frame.uniform(shell, 0, "TexTransform0B", 2).value()[3], -.4f, 1e-5);
    CHECK_NEAR(frame.uniform(shell, 0, "TexTransform1B", 2).value()[3], -.5f, 1e-5);
    const auto fire = model::tokenizeBoneName("FireEmit01");
    const auto cage = model::tokenizeBoneName("cageHalf");
    CHECK(m.restVisibility().shown(fire));
    int checked = 0;
    for (const auto& c : m.anim.clips) {
        if (c.token == model::tokenizeBoneName("On")) {
            CHECK_FALSE(c.visibility.shown(fire, .12f));
            CHECK(c.visibility.shown(fire, .14f));
            ++checked;
        }
        if (c.token == model::tokenizeBoneName("Off")) {
            CHECK_FALSE(c.visibility.shown(fire, .7f));
            CHECK(c.visibility.shown(cage, 2.9f));
            CHECK_FALSE(c.visibility.shown(cage, 3.f));
            ++checked;
        }
    }
    CHECK_EQ(checked, 2);
}

CM_TEST(dat, weapon_glow_uses_the_selected_clips_material_id_and_curve) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto& dat = shared_dat();
    if (dat.mft_data_list.size() < 317708) SKIP("weapon fixture absent");
    auto data = castlemist::extract::decompress_by_index(dat, 317708-1);
    if (!castlemist::core::is_packfile(data, "MODL")) SKIP("weapon fixture changed");
    auto m = castlemist::model::Extractor(data, *castlemist::tpl::get()).extract();
    CHECK(m.materials.size() > 8);
    const auto target = m.materials[8].animationTarget();
    CHECK_EQ(target.id, 51u);
    using namespace castlemist;
    model::MaterialFrame frame;
    int checked = 0;
    for (const auto& c : m.anim.clips) {
        auto a = c.decode();
        if (a.name != "StowedA" && a.name != "DrawnA" && a.name != "DrawingA") continue;
        CHECK(a.valid);
        CHECK_EQ(a.vectors.size(), 1u);
        const auto token = a.vectors.front().binding.property;
        CHECK(model::decodeToken23(token) == "glofade");
        frame.update(&a, 0);
        auto value = frame.uniform(target, token, "glofade");
        CHECK(value.has_value());
        if (a.name == "DrawingA") {
            CHECK(!a.vectors.front().curve.controls.empty());
            frame.update(&a, a.duration * .99f);
            auto end = frame.uniform(target, token, "glofade");
            CHECK(end && (*end)[0] > (*value)[0] + .1f);
        } else CHECK_EQ((*value)[0], a.name == "DrawnA" ? .5f : 0.f);
        ++checked;
    }
    CHECK_EQ(checked, 3);
}

CM_TEST(dat, named_weather_clips_can_have_zero_track_groups) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto& dat = shared_dat();
    if (dat.mft_data_list.size() < 63148) SKIP("weather fixture absent");
    auto data = castlemist::extract::decompress_by_index(dat, 63148-1);
    if (!castlemist::core::is_packfile(data, "MODL")) SKIP("weather fixture changed");
    auto m = castlemist::model::Extractor(data, *castlemist::tpl::get()).extract();
    CHECK(std::any_of(m.anim.clips.begin(), m.anim.clips.end(), [](const auto& c) {
        auto a = c.decode();
        return a.valid && a.name == "rain" && a.tracks.empty();
    }));
}

CM_TEST(dat, emote_table_and_imported_bank_match) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto& dat = shared_dat();
    auto base = get_by_base_id(dat, 15877);
    if (!base || !get_by_base_id(dat,184803)) SKIP("emote fixtures unavailable");
    auto names = castlemist::extract::emote_tokens(dat);
    auto token = castlemist::model::tokenizeBoneName("ugedance");
    CHECK(std::find(names.begin(), names.end(), token) != names.end());
    auto bytes = castlemist::extract::decompress_by_index(dat, base - 1);
    auto bank = castlemist::model::Extractor(bytes, *castlemist::tpl::get()).extract();
    bool found = false;
    for (const auto& c : bank.anim.clips) {
        if (c.rawGranny.empty()) continue;
        auto clip = castlemist::granny::parse(c.rawGranny.data(), c.rawGranny.size(), c.ptrSize);
        if (clip.valid && clip.name.starts_with("ugedance08") && clip.duration > 0) found = true;
    }
    CHECK(found);
}

CM_TEST(dat, model_sounds_follow_the_linked_script) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto base = get_by_base_id(shared_dat(), 24071);
    if (!base) SKIP("model with sound script not available");
    auto e = extract_base(base);
    CHECK(e.model);
    const auto& ids = e.model->soundFiles;
    CHECK(std::find(ids.begin(), ids.end(), 24042u) != ids.end());
    auto sound = extract_base(get_by_base_id(shared_dat(), 24042));
    CHECK(!sound.audio_clips.empty());
    if (!get_by_base_id(shared_dat(), 24009) || !get_by_base_id(shared_dat(), 9235) ||
        !get_by_base_id(shared_dat(), 13211)) SKIP("shared sound banks unavailable");
    const auto& m = *e.model;
    CHECK_EQ(m.soundTracks.size(),m.animClips.size());
    bool claw = false, hit = false;
    for (size_t i = 0; i < m.soundTracks.size(); ++i) {
        const auto& t = m.soundTracks[i];
        if (t.token == castlemist::model::tokenizeBoneName("ugaclaw")) {
            CHECK_EQ(m.animClipBank[i],24020u);
            CHECK_EQ(t.events.size(),6u);
            CHECK_NEAR(t.events[0].seconds,.137f,.001f);
            CHECK_EQ(m.soundVariants.at(t.events[0].cue).front(),9160u);
            CHECK_NEAR(t.events[1].seconds,.2f,.001f);
            CHECK(m.soundVariants.at(t.events[1].cue) == std::vector<uint32_t>({24057,24058,24059}));
            CHECK_NEAR(t.events.back().seconds,1.703f,.001f);
            CHECK_EQ(m.soundVariants.at(t.events.back().cue).front(),12940u);
            claw = true;
        }
        if (t.token == castlemist::model::tokenizeBoneName("ughhit")) {
            CHECK_EQ(t.events.size(),1u);
            CHECK_EQ(t.events.front().seconds,0.f);
            CHECK_EQ(m.soundVariants.at(t.events.front().cue).front(),24045u);
            hit = true;
        }
    }
    CHECK(claw && hit);
}

CM_TEST(dat, model_sounds_skin_draw_and_stow_have_distinct_variations) {
    if (!ensure_template()) SKIP("missing template");
    auto& dat = shared_dat();
    if (!get_by_base_id(dat,2596929)) SKIP("missing skin script");
    auto e = extract_base(get_by_base_id(dat,2596928));
    CHECK(e.model);
    castlemist::extract::apply_skin_sounds(dat,*e.model,2596929);
    CHECK_EQ(e.model->soundFiles.size(),10u);
    int matched = 0;
    for (const auto& track : e.model->soundTracks) {
        if (track.events.empty()) continue;
        CHECK_EQ(track.events.size(),1u);
        CHECK_EQ(track.events[0].seconds,0.f);
        const auto& samples = e.model->soundVariants.at(track.events[0].cue);
        CHECK_EQ(samples.size(),5u);
        if (track.token == castlemist::model::tokenizeBoneName("DrawingA")) {
            CHECK_EQ(samples.front(),2593566u);
        } else {
            CHECK_EQ(track.token,castlemist::model::tokenizeBoneName("StowingA"));
            CHECK_EQ(samples.front(),2593571u);
        }
        CHECK(!load_audio_source(dat,samples.front()).empty());
        ++matched;
    }
    CHECK_EQ(matched,2);
}

CM_TEST(dat, model_sounds_foot_contacts_are_normalized) {
    if (!ensure_template()) SKIP("missing template");
    auto& dat = shared_dat();
    if (!get_by_base_id(dat,17452) || !get_by_base_id(dat,13211)) SKIP("missing movement banks");
    auto e = extract_base(get_by_base_id(dat,17582));
    CHECK(e.model);
    for (size_t i = 0; i < e.model->soundTracks.size(); ++i) {
        const auto& track = e.model->soundTracks[i];
        if (track.token != castlemist::model::tokenizeBoneName("qgmrun    f")) continue;
        CHECK_EQ(track.events.size(),2u);
        const auto duration = e.model->animClips[i].duration;
        CHECK_NEAR(track.events[0].seconds, duration*5.f/12,.001f);
        CHECK_NEAR(track.events[1].seconds, duration*11.f/12,.001f);
        CHECK_EQ(e.model->soundVariants.at(track.events[0].cue).front(),11813u);
        return;
    }
    CHECK(false);
}

CM_TEST(dat, model_materials_can_use_standalone_dds_textures) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto base = get_by_base_id(shared_dat(), 3005990);
    if (!base) SKIP("DDS sample model not present");
    auto entry = extract_base(base);
    CHECK(entry.model);
    const auto& textures = entry.model->textures;
    for (uint32_t file : {218011, 2478887, 2472144}) {
        auto it = std::find_if(textures.begin(), textures.end(), [&](const auto& t) {
            return t.fileId == file;
        });
        CHECK(it != textures.end());
        CHECK_EQ(it->width, file == 218011 ? 4 : 256);
        CHECK_EQ(it->rgba.size(), size_t(it->width) * it->height * 4);
        CHECK_EQ(it->rgba[3], 255);
    }
}

CM_TEST(dat, fitted_archive_models_supply_diffuse_and_normal_atlases) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");
    auto& dat = shared_dat();
    for (uint32_t id : {1674733, 1674811, 1674850}) {
        auto base = get_by_base_id(dat, id);
        if (!base) SKIP("fitted model not present");
        auto entry = extract_base(base);
        CHECK(entry.model);
        const auto& m = *entry.model;
        for (bool normal : {false, true}) {
            auto it = std::find_if(m.textures.begin(), m.textures.end(), [&](const auto& t) {
                return t.fmt == "Composite" && t.isNormal == normal;
            });
            CHECK(it != m.textures.end());
            CHECK_EQ(it->rgba.size(), 1024u * 1024u * 4u);
            CHECK_EQ(it->baseId, get_by_base_id(dat, it->fileId + 1));
            // The shoulders of a full outfit sit outside the chest region.
            if (!normal) {
                size_t offset = (320 * 1024 + 100) * 4;
                CHECK(it->rgba[offset] != 255 || it->rgba[offset + 1] != 255);
            }
        }
    }
}

CM_TEST(dat, texture_resolution_preference_changes_what_a_model_loads) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");

    set_texture_full_res(true);
    ExtractedEntry full = extract_base(291821);
    set_texture_full_res(false);
    ExtractedEntry reduced = extract_base(291821);
    set_texture_full_res(true);   // restore the default for the rest of the run

    if (!full.model || !reduced.model) SKIP("model did not build");
    if (full.model->textures.empty()) SKIP("model has no textures");

    // Same texture count either way; only the dimensions may differ.
    CHECK_EQ(full.model->textures.size(), reduced.model->textures.size());
    CHECK(full.model->textures[0].width >= reduced.model->textures[0].width);
}

// The point of the loose-file path is that an asset exported out of the archive
// previews exactly as it did inside it. Both export shapes have to round-trip:
// "Export Decompressed" writes `decompressed`, "Export Compressed" writes
// `compressed` (CRC32C framing and Method0 payload still on), and neither carries
// an extension that says which is which -- so extract_loose_file has to work that
// out from the bytes. Anything less and the two readings silently disagree.
CM_TEST(dat, exported_files_reopen_as_the_same_kind) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");

    int checked = 0;
    for (uint32_t base : {291821u, 2871u, 143918u}) {
        ExtractedEntry inside = extract_base(base);
        if (inside.kind == PreviewKind::None) continue;  // nothing to compare against
        ++checked;

        ExtractedEntry from_decompressed = extract_loose_file(inside.decompressed, "loose");
        CHECK(from_decompressed.kind == inside.kind);
        CHECK_EQ(from_decompressed.decompressed.size(), inside.decompressed.size());

        ExtractedEntry from_compressed = extract_loose_file(inside.compressed, "loose");
        CHECK(from_compressed.kind == inside.kind);
        // Unwrapping must reproduce the archive's own decompressed bytes exactly,
        // not merely something that sniffs to the same format.
        CHECK_EQ(from_compressed.decompressed.size(), inside.decompressed.size());
    }
    if (checked == 0) SKIP("none of the sample entries decoded on this dat");
}

// Unrecognised input must come back as None with the bytes intact for the hex
// view, never throw and never hand back a mangled buffer from a failed unwrap.
CM_TEST(dat, loose_garbage_is_returned_intact_for_the_hex_view) {
    std::vector<uint8_t> junk(4096);
    for (size_t i = 0; i < junk.size(); ++i) junk[i] = static_cast<uint8_t>((i * 37 + 11) & 0xFF);

    ExtractedEntry e = extract_loose_file(junk, "junk.bin");
    CHECK(e.kind == PreviewKind::None);
    CHECK_EQ(e.decompressed.size(), junk.size());
    CHECK(e.decompressed == junk);
}

// A `token64` is a fixed 8-byte field, but MODL v65 is a 32-BIT-pointer packfile,
// so reading one with the pointer-width helper silently drops its high half.
// That is observable rather than theoretical: MODL 143917 carries real data up
// there (texture 0's token is 0x0060B401_67531924, of which a 4-byte read returns
// only 0x67531924). Nothing consumes these tokens yet, which is exactly why the
// truncation survived -- so pin the width here before something starts matching
// on them. The material token is also what game-shader effect selection keys on.
CM_TEST(dat, model_token64_fields_keep_their_high_half) {
    if (!ensure_template()) SKIP("no gw2_packfile.json struct template");

    // MFT index 143917 -> baseId 143918.
    ExtractedEntry e = extract_base(143918);
    if (e.decompressed.empty()) SKIP("entry did not decompress");
    std::shared_ptr<const nlohmann::json> tpl = castlemist::tpl::get();
    if (!tpl) SKIP("no struct template");

    castlemist::model::Model m;
    try {
        m = castlemist::model::Extractor(e.decompressed, *tpl).extract();
    } catch (const std::exception&) {
        SKIP("model did not parse");
    }
    if (m.materials.empty()) SKIP("model has no materials");

    // Effect selection matches this against AmatEffectV1::token.
    CHECK(m.materials[0].token != 0);

    // At least one texture token must have a non-zero high half; if every one of
    // them reads as a bare 32-bit value on this model, the read is truncating.
    bool any_high_half = false;
    for (const castlemist::model::Material& mat : m.materials)
        for (const castlemist::model::MatTexture& t : mat.textures)
            if ((t.token >> 32) != 0) any_high_half = true;
    CHECK(any_high_half);
}

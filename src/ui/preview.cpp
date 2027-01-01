/// @file
/// @brief Applying an extracted entry to the preview surfaces.

#include "detail/app_state.h"
#include "detail/manifest_browser.h"

#include "castlemist/core/text.h"
#include "castlemist/extract/dye.h"
#include "castlemist/extract/homestead_preview.h"
#include "castlemist/extract/map_overlay.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <cstdio>
#include <optional>
#include <thread>
#include <stdexcept>

#include "castlemist/format/strs_keys.h"
#include "castlemist/format/strs_view.h"

namespace castlemist::ui {

bool ensure_preview_device(PreviewKind kind) {
    if (kind == PreviewKind::Image || kind == PreviewKind::Video) {
        if (!g_app->image_initialized) {
            g_app->image_initialized = gfx::initialize(g_app->hwnd_preview);
            if (!g_app->image_initialized) gfx::shutdown();
        }
        return g_app->image_initialized;
    }
    if (kind == PreviewKind::Model || kind == PreviewKind::Map) {
        if (!g_app->model_initialized) {
            g_app->model_initialized = render::initialize(g_app->hwnd_model);
            if (!g_app->model_initialized) render::shutdown();
        }
        return g_app->model_initialized;
    }
    return true;
}

void search_preview(bool open_file) {
    const HWND report = g_app->hwnd_text_preview;
    wchar_t query[129]{};
    GetWindowTextW(g_app->hwnd_report_query, query, 129);
    DWORD first = 0, last = 0;
    SendMessageW(report, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
    std::wstring text(size_t(GetWindowTextLengthW(report))+1, L'\0');
    text.resize(GetWindowTextW(report, text.data(), int(text.size())));
    if (open_file) {
        auto id = last > first && last <= text.size() ? text.substr(first, last-first) : std::wstring(query);
        if (id.size() <= 10 && id.find_first_not_of(L"0123456789") == std::wstring::npos && !id.empty()) {
            auto file = std::wcstoull(id.c_str(), nullptr, 10);
            auto base = file <= UINT32_MAX ? get_by_base_id(g_app->data_gw2, uint32_t(file)) : 0;
            if (base && base <= g_app->data_gw2.mft_data_list.size()) {
                on_entry_selected(base-1);
                return;
            }
        }
        SetWindowTextW(g_app->hwnd_status_label, L"Select a numeric file ID in the preview or enter one from this archive.");
        return;
    }
    if (!*query) { SetFocus(g_app->hwnd_report_query); return; }
    auto find = [&](size_t offset) {
        return std::search(text.begin()+offset, text.end(), query, query+std::wcslen(query),
                           [](wchar_t a, wchar_t b) { return std::towlower(a) == std::towlower(b); });
    };
    auto found = find(std::min<size_t>(last, text.size()));
    if (found == text.end() && last) found = find(0);
    if (found == text.end()) {
        SetWindowTextW(g_app->hwnd_status_label, L"No match in this preview.");
        return;
    }
    const auto pos = found-text.begin();
    SendMessageW(report, EM_SETSEL, pos, pos+std::wcslen(query));
    SendMessageW(report, EM_SCROLLCARET, 0, 0);
    SetWindowTextW(g_app->hwnd_status_label, L"Match selected in preview.");
}

static void select_atlas_view(const extract::PimgView& view) {
    gfx::set_pimg(g_app->data_gw2, view);
    SetWindowTextW(g_app->hwnd_pimg_layer, core::from_ascii(view.label).c_str());
}

void show_pimg_preview(const ExtractedEntry& entry) {
    if(!entry.pimg || entry.pimg->views.empty()) return;
    const auto& view=entry.pimg->views.front();
    select_atlas_view(view);
    g_app->preview_zoom=1.f; g_app->preview_pan_x=g_app->preview_pan_y=0.f;
    g_app->preview_rotation_quarters=0;
    // PIMG can carry independent channels (terrain A is a fourth weight).
    // Compositing by default hides all RGB data wherever A is zero.
    castlemist::gfx::set_image_view(castlemist::gfx::ImageView::RGB);
    SendMessageW(g_app->hwnd_alpha,CB_SETCURSEL,0,0);
}

static void focus_area(const extract::MapMark& area) {
    const auto units = gfx::pimg_map_units();
    if (!units || area.bounds.size() != 2) return;
    const auto a = area.bounds[0], b = area.bounds[1];
    if (b.x <= a.x || b.y <= a.y) return;
    RECT r{};
    GetClientRect(g_app->hwnd_preview, &r);
    const float w = std::max<LONG>(1, r.right), h = std::max<LONG>(1, r.bottom);
    // Fit and pan refer to the composed continent, including its margins.
    const auto [width, height] = gfx::current_atlas()->size;
    const float fit = std::min(w / width, h / height);
    g_app->preview_pan_x = (a.x + b.x - width) * .5f * fit / w;
    g_app->preview_pan_y = (a.y + b.y - height) * .5f * fit / h;
    g_app->preview_rotation_quarters = 0;
    gfx::set_rotation(0);
    g_app->preview_zoom = 1;
    zoom_by(.92f * std::min(w / (b.x-a.x), h / (b.y-a.y)) / fit);
}

static void select_map(HWND hwnd, extract::MapSelection selection, bool preserve_view) {
    auto next = extract::load_world(g_app->data_gw2, gfx::current_world(), selection);
    if (next.levels.empty()) {
        MessageBoxW(hwnd, L"This map floor has no available pages in the archive.", L"World maps", MB_ICONWARNING);
        return;
    }
    const auto layers = gfx::pimg_layers();
    const auto label = core::from_ascii(extract::floor_label(next.world,next.floor)) + L" - Layers...";
    gfx::set_world_map(g_app->data_gw2, std::move(next));
    gfx::set_pimg_layers(layers);
    SetWindowTextW(g_app->hwnd_pimg_layer,label.c_str());
    if (preserve_view) {
        gfx::set_rotation(g_app->preview_rotation_quarters);
        zoom_by(1);
    } else {
        for (const auto& m : gfx::current_atlas()->marks) {
            if (m.kind==extract::MapKind::Map && m.map_id==selection.map) {
                focus_area(m);
                return;
            }
        }
        fit_view();
    }
}

static std::wstring menu_name(const std::string& name) {
    auto label = core::bytes_to_wide({name.begin(),name.end()});
    for (size_t i=0; (i=label.find(L'&',i))!=std::wstring::npos; i+=2)
        label.insert(i,1,L'&');
    return label;
}

void choose_pimg_layer(HWND hwnd) {
    const auto& e=g_app->current_entry.kind==PreviewKind::Content ? g_app->content_sub : g_app->current_entry;
    const bool world = gfx::pimg_map_units() != 0;
    if(!world && (!e.pimg || e.pimg->views.empty())) return;
    auto atlas=e.pimg;
    HMENU menu=CreatePopupMenu();
    if(!menu) return;
    constexpr UINT toggle = 200, floor_id = 300, jump = 2000;
    if (!world) for(size_t i=0;i<atlas->views.size();++i) {
        const auto& v=atlas->views[i];
        std::wstring label(v.label.begin(),v.label.end());
        label+=L" - "+std::to_wstring(v.width())+L" x "+std::to_wstring(v.height());
        AppendMenuW(menu,MF_STRING,UINT_PTR(i+1),label.c_str());
    }
    const auto* current = gfx::current_atlas();
    if (world) {
        const auto continent = gfx::current_world();
        AppendMenuW(menu, continent == extract::World::Tyria ? MF_CHECKED : MF_STRING, ID_TOOLS_TYRIA, L"Tyria");
        AppendMenuW(menu, continent == extract::World::Mists ? MF_CHECKED : MF_STRING, ID_TOOLS_MISTS, L"The Mists");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        HMENU floors = CreatePopupMenu();
        for (size_t i=0; i<current->floors.size(); ++i) {
            const auto n = current->floors[i];
            auto label = core::from_ascii(extract::floor_label(continent,n));
            AppendMenuW(floors,n==current->floor ? MF_CHECKED : MF_STRING,floor_id+i,label.c_str());
        }
        if (!current->floors.empty())
            AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(floors),L"Map floor");
        else DestroyMenu(floors);
        const auto& areas = current->areas;
        for (size_t start=0; start<areas.size();) {
            size_t end=start+1;
            while (end<areas.size() && areas[end].group==areas[start].group) ++end;
            auto title = areas[start].group.empty() ? L"Go to area" : menu_name(areas[start].group);
            HMENU maps = CreatePopupMenu();
            for (size_t i=start; i<end;) {
                const size_t limit = std::min(i+24,end);
                HMENU page = maps;
                if (end-start>24) {
                    page = CreatePopupMenu();
                    const auto first = menu_name(areas[i].name).substr(0,15);
                    const auto last = menu_name(areas[limit-1].name).substr(0,15);
                    auto range = first==last ? menu_name(areas[i].name) : first+L" ... "+last;
                    AppendMenuW(maps,MF_POPUP,reinterpret_cast<UINT_PTR>(page),range.c_str());
                }
                for (; i<limit; ++i)
                    AppendMenuW(page,areas[i].id==current->selection.map ? MF_CHECKED : MF_STRING,
                                jump+i,menu_name(areas[i].name).c_str());
            }
            AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(maps),title.c_str());
            start=end;
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        if (current->marks.empty()) {
            AppendMenuW(menu, MF_GRAYED, 0, L"Generate map_overlays.json to enable overlays");
        } else {
            for (unsigned i=0; i<extract::map_layers.size(); ++i) {
                const auto layer = extract::MapLayer(i);
                if (continent == extract::World::Tyria && layer == extract::MapLayer::Objectives) continue;
                if (continent == extract::World::Mists &&
                    (layer == extract::MapLayer::Coverage || layer == extract::MapLayer::Hearts)) continue;
                const auto label = core::from_ascii(extract::map_layers[i]);
                AppendMenuW(menu, gfx::pimg_layers() & (1u << i) ? MF_CHECKED : MF_STRING,
                            toggle+i, label.c_str());
            }
        }
    }
    RECT r{}; GetWindowRect(g_app->hwnd_pimg_layer,&r);
    UINT choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,r.left,r.bottom,0,hwnd,nullptr);
    DestroyMenu(menu);
    if(!choice || e.pimg!=atlas) return;
    if (!world) {
        if (choice <= atlas->views.size()) {
            select_atlas_view(atlas->views[choice - 1]);
            g_app->preview_rotation_quarters = 0;
            fit_view();
        }
        return;
    }
    if (choice == ID_TOOLS_TYRIA || choice == ID_TOOLS_MISTS) {
        open_world_map(hwnd, choice == ID_TOOLS_MISTS);
        return;
    }
    if (current!=gfx::current_atlas()) return;
    if (choice >= floor_id && choice-floor_id < current->floors.size()) {
        select_map(hwnd,{current->selection.map,current->floors[choice-floor_id]},true);
        return;
    }
    if (choice >= jump && choice-jump < current->areas.size()) {
        select_map(hwnd,{current->areas[choice-jump].id,{}},false);
        return;
    }
    if (choice >= toggle && choice-toggle < extract::map_layers.size()) {
        gfx::set_pimg_layers(gfx::pimg_layers() ^ (1u << (choice-toggle)));
        return;
    }
}

void update_preview_texture() {
    if(g_app->current_entry.pimg) {
        show_pimg_preview(g_app->current_entry);
        return;
    }
    if (!g_app->current_entry.is_image || g_app->current_entry.preview_pixels.empty()) {
        castlemist::gfx::clear_texture();
        return;
    }

    castlemist::gfx::set_texture(g_app->current_entry.preview_dxgi_format, g_app->current_entry.preview_width,
                         g_app->current_entry.preview_height, g_app->current_entry.preview_pitch,
                         g_app->current_entry.preview_pixels.data(), g_app->current_entry.chart_stars);
    g_app->preview_zoom = 1.0f;
    g_app->preview_pan_x = 0.0f;
    g_app->preview_pan_y = 0.0f;
    g_app->preview_rotation_quarters = 0;
}

// Fills the "Chunk:" combo from the CURRENT entry's own already-parsed tree
// (g_app->struct_root, set at the end of populate_struct_tree() below) --
// i.e. exactly the chunks this specific packfile actually contains, not the
// full universe of container fourccs the loaded template knows about. Each
// row is one of root's immediate children as BinaryParser::parseGw2Packfile
// built them: the "Header" node, then one "FOURCC  (vNN)" node per real
// chunk, in file order, with a combo-box index -> ParsedNode::offset mapping
// stashed via CB_SETITEMDATA so on_struct_container_changed() can hand that
// offset straight to struct_tree::select_chunk_by_offset() with no re-parse
// and no string round-trip. Item 0 is always "(select a chunk)" and carries
// no node -- it just means "nothing to jump to yet".
void populate_struct_container_combo() {
    if (g_app == nullptr || g_app->hwnd_struct_container_combo == nullptr) {
        return;
    }
    HWND combo = g_app->hwnd_struct_container_combo;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"(select a chunk)"));
    SendMessageW(combo, CB_SETITEMDATA, 0, static_cast<LPARAM>(-1));

    if (!g_app->struct_root) {
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        return;
    }

    // Each row shows "0xOFFSET  FOURCC (vNN)  (ResolvedTypeName)" so the raw
    // chunk id (its byte offset in the entry, matching what the hex view and
    // the tree's own "@0x..." suffix show), its fourcc+version, and its
    // resolved schema name are all visible without opening the tree first.
    // ("Header" is the one row with a placeholder typeName of "PF" rather
    // than a chunk schema -- it's the PF header entry, not a real chunk.)
    for (const auto& child : g_app->struct_root->children) {
        if (!child) continue;
        wchar_t buf[512];
        // name/typeName are ArenaNet fourcc/type identifiers -- always ASCII
        // (see the same assumption in struct_tree.cpp's format_label).
        std::wstring name = castlemist::core::from_ascii(child->name);
        std::wstring type = castlemist::core::from_ascii(child->typeName);
        swprintf(buf, 512, L"0x%zX  %ls  (%ls)", child->offset, name.c_str(), type.c_str());
        int idx = static_cast<int>(SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(buf)));
        if (idx >= 0) {
            SendMessageW(combo, CB_SETITEMDATA, idx, static_cast<LPARAM>(child->offset));
        }
    }
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

// The combo's CBN_SELCHANGE handler: jump the Structure tree straight to the
// chosen chunk. No re-parse -- the tree already holds every chunk this entry
// has, this just scrolls to and selects the matching node (see
// struct_tree::select_chunk_by_offset).
void on_struct_container_changed() {
    if (g_app == nullptr || g_app->hwnd_struct_container_combo == nullptr) {
        return;
    }
    int sel = static_cast<int>(SendMessageW(g_app->hwnd_struct_container_combo, CB_GETCURSEL, 0, 0));
    if (sel <= 0) {
        return;
    }
    LRESULT data = SendMessageW(g_app->hwnd_struct_container_combo, CB_GETITEMDATA, sel, 0);
    if (data == CB_ERR || data < 0) {
        return;
    }
    castlemist::structtree::select_chunk_by_offset(g_app->hwnd_struct_tree, static_cast<size_t>(data));
}

// Walks current_entry.decompressed against the loaded JSON struct template
// and feeds the resulting ParsedNode tree to the "Structure" tab. Mirrors the
// same tpl-or-nothing pattern build_model_preview and build_map_scene already
// use: the app works with no template loaded, the tree just explains why it's
// empty instead of showing one.
//
// This does real work -- the struct template can be a multi-megabyte JSON
// file, and the binary walk itself isn't free either -- so it is deliberately
// NOT called unconditionally from apply_extracted_entry() any more. Only
// populate_struct_tree_if_visible() calls it, and only when the Structure tab
// is actually the one on screen; see that function and its callers
// (relayout()'s TCN_SELCHANGE path, and here once per fresh selection).
void populate_struct_tree() {
    if (g_app == nullptr) {
        return;
    }
    g_app->struct_tree_dirty = false;
    if (g_app->current_entry.decompressed.empty()) {
        castlemist::structtree::clear(g_app->hwnd_struct_tree);
        g_app->struct_root.reset();
        populate_struct_container_combo();
        return;
    }

    // Lazy: parses gw2_packfile.json on this first real need, not at startup.
    auto tpl = castlemist::tpl::get_or_auto_load();
    if (!tpl) {
        castlemist::structtree::set_message(g_app->hwnd_struct_tree,
            L"No struct template is loaded.\r\n"
            L"Use File -> Load Struct JSON... (gw2_packfile.json) to enable the parsed structure tree.");
        g_app->struct_root.reset();
        populate_struct_container_combo();
        return;
    }

    BinaryParser parser;
    ParsedNodePtr root;
    std::string error;
    bool ok = parser.parse(g_app->current_entry.decompressed, *tpl, root, error);
    if (!ok || !root) {
        std::wstring werror(error.begin(), error.end());
        castlemist::structtree::set_message(g_app->hwnd_struct_tree,
            L"Could not parse this entry against the loaded template:\r\n" + werror);
        g_app->struct_root.reset();
        populate_struct_container_combo();
        return;
    }

    castlemist::structtree::set_tree(g_app->hwnd_struct_tree, root);

    // The "Chunk:" combo is a navigator over THIS entry's own parsed tree, so
    // it's rebuilt on every fresh parse (new entry selected, or the template
    // got reloaded and changed what's here) -- not just once like the old
    // template-wide fileTypes list used to be.
    g_app->struct_root = root;
    populate_struct_container_combo();
}

void populate_struct_tree_if_visible() {
    if (g_app == nullptr || g_app->hwnd_tab == nullptr || g_app->hwnd_struct_tree == nullptr) {
        return;
    }
    if (!g_app->struct_tree_dirty) {
        return; // already up to date for the current entry -- nothing to do
    }
    int sel = TabCtrl_GetCurSel(g_app->hwnd_tab);
    if (sel != static_cast<int>(MiddleTab::Structure)) {
        return; // Structure tab isn't showing -- defer the parse until it is
    }
    populate_struct_tree();
}

// Applies a (freshly extracted or failed) entry to the UI. Called only from
// the main thread: either synchronously right after a same-thread extract
// (there isn't one anymore, but kept generic) or from the WM_APP_EXTRACT_DONE
// handler once a background result's generation is confirmed current.
void apply_extracted_entry(uint32_t mft_index, ExtractedEntry&& entry) {
    if (g_app == nullptr) {
        return;
    }

    castlemist::snd::stop(); // stop any audio from the previously selected entry
    KillTimer(g_app->hwnd_main, TIMER_AUDIO);
    g_app->audio_seek_dragging = false;
    g_app->audio_sel_info = castlemist::snd::ClipInfo{}; // drop the previous clip's duration
    // MUST happen before current_entry is replaced: the Bink player reads the
    // movie in place out of the old entry's `decompressed` buffer.
    stop_video();

    close_character_dialog();
    if (!ensure_preview_device(entry.kind)) {
        entry.kind = PreviewKind::Text;
        entry.text_preview = L"Could not initialize Direct3D for this preview.";
    }
    g_app->current_entry = std::move(entry);
    g_app->has_loaded_entry = true;
    g_app->scene_timeline = false;

    castlemist::hex::set_data(g_app->hwnd_hex_before, g_app->current_entry.compressed.data(),
                      g_app->current_entry.compressed.size());
    castlemist::hex::set_data(g_app->hwnd_hex_after, g_app->current_entry.decompressed.data(),
                      g_app->current_entry.decompressed.size());
    // Lazy: mark the struct tree stale for this entry, but only actually parse
    // it (template load + binary walk) if the Structure tab happens to be the
    // one showing right now. If the user is looking at another tab, the parse
    // is deferred until they click into Structure -- see TCN_SELCHANGE in
    // window_proc.cpp / relayout().
    g_app->struct_tree_dirty = true;
    populate_struct_tree_if_visible();

    // One choke point for the texture panel: every branch below either leaves it
    // empty or refills it, and clearing here also releases the previous model's
    // thumbnail bitmaps at the same moment its pixels go away.
    castlemist::texpanel::set_model(g_app->hwnd_tex_info, nullptr);

    // Route the decoded payload to whichever preview surface fits its type.
    // Keep a cached map available without covering the newly selected file.
    if (g_app->current_entry.kind != PreviewKind::Map) {
        castlemist::render::set_scene_shown(false);
        SendMessageW(g_app->hwnd_show_map, BM_SETCHECK, BST_UNCHECKED, 0);
    }
    switch (g_app->current_entry.kind) {
    case PreviewKind::Image:
        castlemist::render::clear_model();
        update_preview_texture();
        break;
    case PreviewKind::Model:
        castlemist::gfx::clear_texture();
        // A different entry is on screen now, so the "Game 1:1" surface has to
        // reload. Deferred to its next paint rather than done here: the view is
        // usually hidden, and loading a model it is not showing costs a full
        // archive read and a pile of GPU uploads for nothing.
        g_app->bgfx_model_loaded = false;
        if (g_app->current_entry.model) {
            resolve_weapon_sounds(*g_app->current_entry.model, mft_index + 1);
            if (g_app->hwnd_character) {
                bool mount = false;
                for (const auto& material : g_app->current_entry.model->gameMaterials)
                    for (const auto& uniform : material.psUniforms)
                        mount |= extract::mount_dye_row(uniform.name) >= 0;
                SetWindowTextW(g_app->hwnd_character, mount ? L"Mount dyes..." : L"Character...");
            }
            castlemist::render::set_model(*g_app->current_entry.model);
            populate_model_sounds(*g_app->current_entry.model);
            // set_model hands the surface to the model but leaves any loaded map
            // standing behind it. "Fly" is a map-only view, so fall back to a
            // model mode; the map (and the fly camera where it left off) come
            // straight back from the "Map" toggle, with nothing re-loaded.
            if (g_app->model_mode == castlemist::render::RenderMode::MapFly)
                g_app->model_mode = castlemist::render::RenderMode::Full;
            SendMessageW(g_app->hwnd_show_map, BM_SETCHECK, BST_UNCHECKED, 0);
            update_fly_timer();
            // A standalone skin/model has no env of its own -> light it with the
            // baked GW2-daylight rig (clears any rig left over from a map view).
            castlemist::render::clear_environment_rig();
            castlemist::render::set_mode(g_app->model_mode);
            // Restore the skeleton toggle; disable + uncheck it for rig-less models.
            bool has_skel = castlemist::render::has_skeleton();
            EnableWindow(g_app->hwnd_skel_toggle, has_skel);
            bool on = has_skel && g_app->show_skeleton;
            SendMessageW(g_app->hwnd_skel_toggle, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
            castlemist::render::set_show_skeleton(on);
            // Per-submesh texture panel (bottom right). Built from the ModelPreview
            // rather than the renderer because the decoded RGBA, the material
            // bindings and the submesh list all live here -- the GPU side only ever
            // sees the two textures it binds. The toggle persists across models, but
            // a model whose textures didn't resolve has nothing to show.
            castlemist::texpanel::set_model(g_app->hwnd_tex_info, g_app->current_entry.model.get());
            bool texOn = castlemist::texpanel::row_count(g_app->hwnd_tex_info) > 0 && g_app->show_tex_panel;
            SendMessageW(g_app->hwnd_tex_panel, BM_SETCHECK, texOn ? BST_CHECKED : BST_UNCHECKED, 0);

            populate_animation_controls(*g_app->current_entry.model);
            populate_lod_controls();
            update_gizmo_readout();
            // Baked particle/light effects run on their own spawn timers, so keep
            // repainting the model surface even when no animation is playing --
            // that's what makes an idle weapon's fire keep blazing.
            update_model_timer();
        } else {
            castlemist::render::clear_model();
            SetWindowTextW(g_app->hwnd_text_preview,
                           L"This is a .modl model, but no struct template is loaded.\r\n"
                           L"Use File -> Load Struct JSON... (gw2_packfile.json) to enable model preview.");
        }
        break;
    case PreviewKind::Map:
        leave_archive_bgfx();
        g_app->bgfx_model_loaded = false;
        castlemist::gfx::clear_texture();
        if (g_app->current_entry.map) {
            const MapScene& ms = *g_app->current_entry.map;
            std::vector<castlemist::render::SceneInstance> insts;
            insts.reserve(ms.instances.size());
            for (const MapInstance& mi : ms.instances) {
                castlemist::render::SceneInstance si;
                si.model = mi.model;
                for (int k = 0; k < 3; ++k) { si.pos[k] = mi.pos[k]; si.rot[k] = mi.rot[k]; }
                si.scale = mi.scale;
                si.layer = mi.layer;
                insts.push_back(si);
            }
            castlemist::render::set_scene(ms.models, insts, ms.terrain.get());
            // Light the scene with the map's own env chunk (real per-map sun + SH
            // ambient) when present; otherwise fall back to the baked daylight rig.
            castlemist::render::set_environment_rig(ms.env);
            // A map opens in the instanced fly view: it is the only mode that can
            // actually push a whole map at frame rate, and it is the one that
            // frames the scene sensibly. The textured/orbit modes stay one click
            // away on the toolbar.
            g_app->model_mode = castlemist::render::fly_ready() ? castlemist::render::RenderMode::MapFly
                                                               : castlemist::render::RenderMode::Full;
            castlemist::render::set_mode(g_app->model_mode);
            // Default layers: props + terrain on, zones + collision off.
            g_app->map_zone_loaded = false;
            castlemist::render::set_layer_visible(castlemist::render::LAYER_PROP, true);
            castlemist::render::set_layer_visible(castlemist::render::LAYER_TERRAIN, true);
            castlemist::render::set_layer_visible(castlemist::render::LAYER_ZONE, false);
            castlemist::render::set_layer_visible(castlemist::render::LAYER_COLLISION, false);
            castlemist::render::set_layer_visible(castlemist::render::LAYER_HOMESTEAD, true);
            if (ms.homesteadLoaded)
                castlemist::render::frame_scene_layer(castlemist::render::LAYER_HOMESTEAD);
            SendMessageW(g_app->hwnd_layer_homestead, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(g_app->hwnd_layer_prop, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(g_app->hwnd_layer_terrain, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(g_app->hwnd_layer_zone, BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(g_app->hwnd_layer_coll, BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(g_app->hwnd_show_map, BM_SETCHECK, BST_CHECKED, 0);
            if (ms.deferredNativeModels) {
                g_app->bgfx_view_active = true;
                SendMessageW(g_app->hwnd_mode_gw2bgfx, BM_SETCHECK, BST_CHECKED, 0);
            }
            update_fly_timer();
        } else {
            castlemist::render::clear_model();
            SetWindowTextW(g_app->hwnd_text_preview,
                           L"This is a map (mapc/area), but its prop scene could not be built.\r\n"
                           L"Load the struct template (gw2_packfile.json) to enable map preview.");
        }
        break;
    case PreviewKind::Manifest:
        preview_manifest(g_app->current_entry.manifest, mft_index != UINT32_MAX);
        [[fallthrough]];
    case PreviewKind::Text:
        castlemist::gfx::clear_texture();
        castlemist::render::clear_model();
        SetWindowTextW(g_app->hwnd_text_preview, g_app->current_entry.text_preview.c_str());
        break;
    case PreviewKind::Strs: {
        castlemist::gfx::clear_texture();
        castlemist::render::clear_model();
        // Tabular preview: one row per string record (#, textId, encoding, bytes,
        // text). The file's baseTextId comes from the txtm-derived textbase map, so
        // rows carry real global textIds and packed records can be RC4-decrypted.
        std::vector<uint32_t> fids = get_by_file_id(g_app->data_gw2, mft_index + 1);
        long long base = castlemist::skeys::base_for_fileids(fids);
        populate_strs_table(g_app->current_entry.decompressed, base);
        break;
    }
    case PreviewKind::Audio: {
        castlemist::gfx::clear_texture();
        castlemist::render::clear_model();
        populate_audio();
        break;
    }
    case PreviewKind::Video: {
        castlemist::render::clear_model();
        castlemist::gfx::clear_texture();
        // The stream plays directly out of current_entry.decompressed -- no copy,
        // no temp file, which matters when a cinematic is ~100 MB.
        std::wstring err = start_video(g_app->current_entry);
        SetWindowTextW(g_app->hwnd_text_preview, video_info_text(g_app->current_entry.video, err).c_str());
        break;
    }
    case PreviewKind::Cinematic: {
        castlemist::render::clear_model();
        castlemist::gfx::clear_texture();
        // The CINP already handed us the dialogue; only the movie has to be
        // fetched. Subtitles are therefore ON from the start here -- unlike the
        // bare-.bik path, nothing has to be searched for.
        g_app->video_subs = g_app->current_entry.subtitles;
        g_app->video_subs_searched = true;
        g_app->video_subs_cinp = mft_index + 1;
        g_app->video_subs_on = !g_app->video_subs.empty();
        SendMessageW(g_app->hwnd_video_subs, BM_SETCHECK,
                     g_app->video_subs_on ? BST_CHECKED : BST_UNCHECKED, 0);
        populate_video_clips();
        std::wstring err = g_app->current_entry.cinp_video_ids.empty()
                               ? L"this cinematic references no movie"
                               : start_cinp_video(0);
        SetWindowTextW(g_app->hwnd_text_preview,
                       cinematic_info_text(g_app->current_entry, err).c_str());
        break;
    }
    case PreviewKind::Content: {
        castlemist::gfx::clear_texture();
        castlemist::render::clear_model();
        g_app->content_sub = ExtractedEntry{};
        g_app->content_sub_loaded = false;
        // Master = content types; child (entries) + detail (preview) fill on click.
        populate_content_master();
        SetWindowTextW(g_app->hwnd_text_preview, g_app->current_entry.text_preview.c_str());
        break;
    }
    default:
        castlemist::gfx::clear_texture();
        castlemist::render::clear_model();
        SetWindowTextW(g_app->hwnd_text_preview, L"(no preview available for this entry)");
        break;
    }

    castlemist::info::show_entry_info(g_app->hwnd_info, g_app->data_gw2, mft_index, g_app->current_entry);
    set_export_enabled(true);
    relayout(); // swap in the surface that matches this entry's type
    if (g_app->bgfx_view_active && g_app->hwnd_model_bgfx)
        InvalidateRect(g_app->hwnd_model_bgfx, nullptr, FALSE);
    InvalidateRect(g_app->hwnd_preview, nullptr, FALSE);
    InvalidateRect(g_app->hwnd_model, nullptr, FALSE);
}

static void clear_entry_preview() {
    // Immediately wipe the previous entry's data from all three content panels
    // so nothing stale lingers while the new entry decodes in the background;
    // the WM_APP_EXTRACT_DONE handler refills them once it's ready.
    stop_video(); // the Bink stream reads out of the buffer we're about to free
    snd::stop_effect();
    snd::clear_cues();
    g_app->sound_variations.clear();
    KillTimer(g_app->hwnd_main, TIMER_ANIM);
    close_character_dialog();
    if (gw2bgfxview::has_map()) {
        gw2bgfxview::clear_model();
        leave_archive_bgfx();
        g_app->bgfx_model_loaded = false;
    }
    g_app->current_entry = ExtractedEntry{};
    g_app->has_loaded_entry = false;
    set_export_enabled(false);
    castlemist::hex::set_data(g_app->hwnd_hex_before, nullptr, 0);
    castlemist::hex::set_data(g_app->hwnd_hex_after, nullptr, 0);
    castlemist::structtree::clear(g_app->hwnd_struct_tree);
    g_app->struct_tree_dirty = false; // just cleared it -- nothing stale to lazily repopulate yet
    castlemist::gfx::clear_texture();
    castlemist::render::clear_model();
    castlemist::texpanel::set_model(g_app->hwnd_tex_info, nullptr);
    SetWindowTextW(g_app->hwnd_text_preview, L"");
    InvalidateRect(g_app->hwnd_preview, nullptr, FALSE);
    InvalidateRect(g_app->hwnd_model, nullptr, FALSE);
}

static void clear_selection() {
    ++g_app->request_generation;
    g_app->current_mft_index = UINT32_MAX;
    clear_entry_preview();
    snd::stop();
    KillTimer(g_app->hwnd_main, TIMER_AUDIO);
    show_loading(false, 0);
    if (g_app->dat_loaded) info::show_dat_info(g_app->hwnd_info, g_app->data_gw2);
    TabCtrl_SetCurSel(g_app->hwnd_tab, int(MiddleTab::Preview));
}

void open_world_map(HWND hwnd, bool mists) {
    if (!g_app->dat_loaded) {
        MessageBoxW(hwnd, L"Open Gw2.dat to explore the world maps.", L"World maps", MB_ICONINFORMATION);
        return;
    }
    auto world = extract::load_world(g_app->data_gw2, mists ? extract::World::Mists : extract::World::Tyria);
    if (world.levels.empty() || !ensure_preview_device(PreviewKind::Image)) {
        MessageBoxW(hwnd, L"Could not open this map. Check the archive and graphics device.", L"World maps", MB_ICONWARNING);
        return;
    }
    clear_selection();
    render::set_scene_shown(false);
    SendMessageW(g_app->hwnd_show_map, BM_SETCHECK, BST_UNCHECKED, 0);
    gfx::set_world_map(g_app->data_gw2, std::move(world));
    SetWindowTextW(g_app->hwnd_pimg_layer, mists ? L"The Mists - Layers..." : L"Tyria - Layers...");
    g_app->preview_rotation_quarters = 0;
    fit_view();
    relayout();
}

void show_manifest_note(const std::wstring& text) {
    clear_selection();
    SetWindowTextW(g_app->hwnd_text_preview, text.c_str());
    relayout();
}

static void start_entry_load(uint32_t mft_index, std::optional<extract::HomesteadPreview> layout) {
    if (g_app == nullptr || mft_index >= g_app->data_gw2.mft_data_list.size()) {
        return;
    }

    // A fresh mouse click on a new row emits both LVN_ITEMCHANGED and NM_CLICK
    // for it; skip the duplicate while that exact row's extraction is still in
    // flight (has_loaded_entry flips true only once it completes). Re-clicking a
    // row that has already finished loading still reloads it, which is the point
    // of also listening to NM_CLICK/NM_DBLCLK.
    if (!layout && g_app->request_generation != 0 && mft_index == g_app->current_mft_index && !g_app->has_loaded_entry) {
        return;
    }

    uint64_t generation = ++g_app->request_generation;
    g_app->current_mft_index = mft_index;

    clear_entry_preview();
    show_loading(true, mft_index);

    std::string file_path = g_app->data_gw2.file_info.file_path;
    MftData entry_copy = g_app->data_gw2.mft_data_list[mft_index];
    HWND hwnd_main = g_app->hwnd_main;
    wchar_t nativeFlag[8]{};
    const bool deferMap = gw2bgfxview::available() &&
        GetEnvironmentVariableW(L"CASTLEMIST_NATIVE_MAP", nativeFlag, 8) == 1 && nativeFlag[0] == L'1';

    // Fully self-contained: touches no shared state (own file handle inside
    // extract_entry, copies of everything else), so it's safe to just detach
    // and let stale results be discarded by generation number when they
    // arrive -- no thread ever needs to be waited on or interrupted.
    std::thread([hwnd_main, generation, mft_index, file_path = std::move(file_path), entry_copy, deferMap, layout = std::move(layout)]() {
        auto result = std::make_unique<ExtractResult>();
        result->generation = generation;
        result->mft_index = mft_index;
        try {
            // Indexed overload: lets decompress_raw_entry() consult the
            // gw2index DB (base_id = mft_index + 1) for this entry's real
            // type/container/chunks before falling back to byte-sniffing.
            result->entry = extract_entry_indexed_tiled(file_path, entry_copy, mft_index, deferMap);
            if (layout) {
                if (result->entry.kind != PreviewKind::Map || !result->entry.map)
                    throw std::runtime_error("Could not decode the homestead map. Check the archive and packfile JSON.");
                extract::append_homestead_preview(*result->entry.map, file_path, mft_index + 1, *layout);
            }
            result->success = true;
        } catch (const std::exception& e) {
            result->success = false;
            result->error_message = e.what();
        }
        PostMessageW(hwnd_main, WM_APP_EXTRACT_DONE, static_cast<WPARAM>(generation),
                     reinterpret_cast<LPARAM>(result.release()));
    }).detach();
}

void on_entry_selected(uint32_t mft_index) {
    start_entry_load(mft_index, std::nullopt);
}

void open_homestead(HWND hwnd, const std::filesystem::path& path, uint32_t expectedBase) {
    // Resolve against the current index before replacing the current preview.
    // The detached worker owns a snapshot, even if the user changes index.
    try {
        auto layout = extract::load_homestead_preview(path);
        const auto base = layout.mapBaseId;
        if (expectedBase && expectedBase != base)
            throw std::runtime_error("The template is for a different map base ID (" + std::to_string(base) + ").");
        auto& dat = g_app->data_gw2;
        if (!base || base > dat.mft_data_list.size() || get_by_base_id(dat, layout.mapFileId) != base)
            throw std::runtime_error("The template map does not match the open archive. Check your index.");
        TabCtrl_SetCurSel(g_app->hwnd_tab, int(MiddleTab::Preview));
        start_entry_load(base - 1, std::move(layout));
    } catch (const std::exception& error) {
        MessageBoxA(hwnd, error.what(), "Homestead preview", MB_ICONWARNING);
    }
}

} // namespace castlemist::ui

/// @file
/// @brief Positioning every child window for the current client size.

#include "detail/app_state.h"
#include "detail/manifest_browser.h"

#include "castlemist/core/text.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <cwchar>

namespace castlemist::ui {

void layout_children(int client_w, int client_h) {
    if (g_app == nullptr) {
        return;
    }

    // Reserve the bottom status strip (loading label + progress bar) out of
    // the height every other pane gets to use.
    const int usable_h = std::max(0, client_h - kStatusBarHeight);
    const int buttonH = kToolbarHeight - 6;
    const int extra = buttonH - 22;

    int list_w = std::clamp(static_cast<int>(client_w * g_app->list_width_ratio), kMinPaneSize,
                             std::max(kMinPaneSize, client_w - 2 * kMinPaneSize - 2 * kSplitterThickness));
    int info_w = std::clamp(static_cast<int>(client_w * g_app->info_width_ratio), kMinPaneSize,
                             std::max(kMinPaneSize, client_w - list_w - kMinPaneSize - 2 * kSplitterThickness));
    int middle_w = std::max(kMinPaneSize, client_w - list_w - info_w - 2 * kSplitterThickness);

    // Left column: search bar + list.
    MoveWindow(g_app->hwnd_search_edit, 6, 6, std::max(0, list_w - 12), buttonH, TRUE);
    MoveWindow(g_app->hwnd_search_fileid_check, 6, 32 + extra, std::max(0, list_w - 142 - 4*extra), buttonH, TRUE);
    MoveWindow(g_app->hwnd_search_button, std::max(6, list_w - 122 - 4*extra), 32 + extra, 55 + 2*extra, buttonH, TRUE);
    MoveWindow(g_app->hwnd_clear_button, std::max(6, list_w - 63 - 2*extra), 32 + extra, 55 + 2*extra, buttonH, TRUE);
    // Filter combos (index mode): Type | Container share a row; Content gets its
    // own below, because its entries are sentences rather than fourccs.
    {
        int cw = std::max(40, (list_w - 12 - 6) / 2);
        MoveWindow(g_app->hwnd_filter_type, 6, 60 + 2*extra, cw, 200 + extra, TRUE);
        MoveWindow(g_app->hwnd_filter_container, 6 + cw + 6, 60 + 2*extra, cw, 200 + extra, TRUE);
        MoveWindow(g_app->hwnd_filter_content, 6, 86 + 3*extra, std::max(40, list_w - 12), 260, TRUE);
    }
    MoveWindow(g_app->hwnd_list, 0, kSearchBarHeight, list_w, std::max(0, usable_h - kSearchBarHeight), TRUE);
    layout_manifest_browser(list_w, usable_h);

    int x = list_w;
    MoveWindow(g_app->hwnd_split_list_middle, x, 0, kSplitterThickness, usable_h, TRUE);
    x += kSplitterThickness;

    const int middle_x = x;
    MoveWindow(g_app->hwnd_tab, middle_x, 0, middle_w, kTabHeight, TRUE);

    int content_y = kTabHeight;
    int content_h = std::max(0, usable_h - content_y);
    int sel = TabCtrl_GetCurSel(g_app->hwnd_tab);
    MiddleTab tab = (sel == 0)   ? MiddleTab::Compressed
                     : (sel == 1) ? MiddleTab::Decompressed
                     : (sel == 2) ? MiddleTab::Structure
                                  : MiddleTab::Preview;

    ShowWindow(g_app->hwnd_hex_before, tab == MiddleTab::Compressed ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_hex_after, tab == MiddleTab::Decompressed ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_struct_tree, tab == MiddleTab::Structure ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_struct_container_label, tab == MiddleTab::Structure ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_struct_container_combo, tab == MiddleTab::Structure ? SW_SHOW : SW_HIDE);
    // Lazy struct-tree parse: this is the single choke point that already knows
    // whether the Structure tab just became the active one (covers both the
    // TCN_SELCHANGE click and a resize that leaves it selected), so it's the
    // right place to trigger the deferred template load + binary walk. A no-op
    // when the tree isn't stale or Structure isn't showing.
    populate_struct_tree_if_visible();

    // The single Preview tab hosts one of three surfaces depending on the
    // selected entry's detected type: image (gw2gfx), model (gw2m3d), or a
    // read-only text control (text/strs, and the fallback for anything else).
    bool show_preview = tab == MiddleTab::Preview;
    const bool character = show_preview && g_app->character_preview;
    PreviewKind pk = !character && g_app->has_loaded_entry ? g_app->current_entry.kind : PreviewKind::None;
    // cntc content browser: types list | entries list; the right pane shows the
    // clicked entry's asset, so its type ("ek") drives which surface is shown.
    bool content_mode = show_preview && pk == PreviewKind::Content;
    PreviewKind ek = content_mode ? (g_app->content_sub_loaded ? g_app->content_sub.kind : PreviewKind::None) : pk;
    const ExtractedEntry& se = content_mode ? g_app->content_sub : g_app->current_entry;
    // A Bink cinematic streams into the very same gw2gfx surface as a still
    // image (its frames are just a texture that changes 30 times a second), so
    // "show_image" covers the D3D pane for both; only the toolbar differs.
    // ...but only once the stream is actually open; if the Bink runtime is
    // missing or refused the file we fall through to the text surface, which
    // carries the header details plus the reason.
    const bool movie = show_preview && ek == PreviewKind::Cinematic && castlemist::vid::is_open();
    bool show_video = show_preview && ((movie && !g_app->scene_timeline) ||
        (ek == PreviewKind::Video && castlemist::vid::is_open()));
    bool show_image = show_preview && !character && (ek == PreviewKind::Image || show_video || gfx::pimg_map_units());
    bool map_entry = show_preview && !content_mode && ek == PreviewKind::Map &&
                     g_app->current_entry.map != nullptr;
    // A loaded map now outlives the entry that loaded it -- previewing a model no
    // longer tears the scene down -- so the map controls stay available whenever a
    // scene is live, not only while a map entry happens to be selected. That is
    // what lets you flip back to the map (and fly it) with a model still loaded.
    bool show_map = map_entry || (show_preview && !character && !content_mode &&
                                  !manifest_browser_active() && castlemist::render::scene_shown());
    bool show_model = show_preview && ((ek == PreviewKind::Model && se.model != nullptr) || show_map);
    bool show_audio = show_preview && ek == PreviewKind::Audio;
    // strs gets its own table surface instead of the plain-text control.
    bool show_strs = show_preview && ek == PreviewKind::Strs;
    bool show_text = show_preview && !character && !show_image && !show_model && !show_strs;
    const bool report = show_text && (ek == PreviewKind::Text || ek == PreviewKind::Cinematic ||
                                      ek == PreviewKind::Video || show_audio || content_mode ||
                                      GetWindowTextLengthW(g_app->hwnd_text_preview) > 0);
    for (HWND tool : {g_app->hwnd_wrap, g_app->hwnd_smaller, g_app->hwnd_larger, g_app->hwnd_text_options})
        ShowWindow(tool, report ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_report_query, report ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_report_find, report ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_report_open, report && g_app->dat_loaded ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_scene_timeline, movie ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_audio_source, show_audio && !se.audio_sources.empty() ? SW_SHOW : SW_HIDE);
    // cntc browser tables: Types | Entries (side by side, top) + Assets (below).
    // All three are always visible in content mode -- the asset table is a real
    // pane in the left column now, not a dropdown floating over the preview toolbar.
    ShowWindow(g_app->hwnd_content_list, content_mode ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_content_child, content_mode ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_content_asset_list, content_mode ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_split_content, content_mode ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_split_content_h, content_mode ? SW_SHOW : SW_HIDE);

    ShowWindow(g_app->hwnd_preview, show_image ? SW_SHOW : SW_HIDE);
    // Exactly one 3D surface is up at a time: the "Game 1:1" bgfx view takes
    // the pane when it is toggled on, otherwise the Direct3D 11 renderer keeps
    // it. Neither is destroyed, so switching back restores the other view's
    // camera and model untouched.
    const auto game_target = game_preview_target();
    const bool map_surface = show_model && game_target == GamePreviewTarget::MapScene;
    const bool native_map = supports_native_map(game_target, map_entry);
    const bool show_game_button = g_app->hwnd_mode_gw2bgfx &&
                                  (character || (show_model && (supports_bgfx(game_target)||native_map)));
    if (map_surface && !native_map && g_app->bgfx_view_active) {
        leave_archive_bgfx();
        update_fly_timer();
    }
    const bool use_bgfx = character || (show_game_button && g_app->bgfx_view_active && g_app->hwnd_model_bgfx != nullptr);
    ShowWindow(g_app->hwnd_model, (show_model && !use_bgfx) ? SW_SHOW : SW_HIDE);
    if (g_app->hwnd_model_bgfx != nullptr && !g_app->hero_panel)
        ShowWindow(g_app->hwnd_model_bgfx, use_bgfx ? SW_SHOW : SW_HIDE);
    const bool show_afnt = show_text && ek == PreviewKind::Text && !se.bitmap_fonts.empty();
    ShowWindow(g_app->hwnd_afnt_preview, show_afnt ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_text_preview, show_text ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_strs_list, show_strs ? SW_SHOW : SW_HIDE);
    bool show_still = show_image && !show_video;
    ShowWindow(g_app->hwnd_zoom_in, show_still ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_zoom_out, show_still ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_rotate, show_still ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_fit, show_still ? SW_SHOW : SW_HIDE);
    const bool world = show_still && gfx::pimg_map_units();
    ShowWindow(g_app->hwnd_alpha, show_still && !world ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_image_background, show_still ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_pimg_layer, (show_still && (se.pimg || world)) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_play, show_video ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_stop, show_video ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_loop, show_video ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_mute, (show_video && castlemist::vid::has_audio()) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_volume, (show_video && castlemist::vid::has_audio()) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_seek, show_video ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_time, show_video ? SW_SHOW : SW_HIDE);
    // Track selector only earns its space when the movie really has >1 track.
    bool video_multi_track = show_video && castlemist::vid::track_count() > 1;
    ShowWindow(g_app->hwnd_video_track, video_multi_track ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_video_subs, show_video ? SW_SHOW : SW_HIDE);
    bool video_multi_clip = show_video && g_app->current_entry.cinp_video_ids.size() > 1;
    ShowWindow(g_app->hwnd_video_clip, video_multi_clip ? SW_SHOW : SW_HIDE);
    if (!show_video) ShowWindow(g_app->hwnd_video_subtitle, SW_HIDE);
    ShowWindow(g_app->hwnd_mode_full, show_model ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_mode_plain, show_model ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_mode_wire, show_model ? SW_SHOW : SW_HIDE);
    // "Shader" (real DXBC) mode now applies to the map scene too (lazily builds
    // the game materials on first use), so show it for any 3D model surface.
    ShowWindow(g_app->hwnd_mode_shader, show_model ? SW_SHOW : SW_HIDE);
    SetWindowTextW(g_app->hwnd_mode_shader, map_surface ? L"Map shaders" : L"Shader");
    // "Fly" is a map-only view: it needs a scene to fly through.
    ShowWindow(g_app->hwnd_mode_fly, show_map ? SW_SHOW : SW_HIDE);
    if (g_app->hwnd_mode_gw2bgfx != nullptr) {
        SetWindowTextW(g_app->hwnd_mode_gw2bgfx,native_map ? L"Native map" : L"Game 1:1");
        ShowWindow(g_app->hwnd_mode_gw2bgfx, show_game_button ? SW_SHOW : SW_HIDE);
    }
    ShowWindow(g_app->hwnd_model_reset, (show_model || character) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_skel_toggle, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    bool show_anim = show_model && !show_map && castlemist::render::has_skeleton() &&
                     !(use_bgfx && castlemist::gw2bgfxview::character_race() >= 0);
    if (g_app->hwnd_character)
        ShowWindow(g_app->hwnd_character, character || (show_model && !show_map && !content_mode) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_anim_combo, show_anim ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_anim_play, show_anim ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_emotes, show_anim ? SW_SHOW : SW_HIDE);
    const bool standalone = show_model && se.model && (use_bgfx || !render::scene_shown());
    const bool show_variant = standalone &&
                              SendMessageW(g_app->hwnd_model_variant, CB_GETCOUNT, 0, 0) > 1;
    ShowWindow(g_app->hwnd_model_variant, show_variant ? SW_SHOW : SW_HIDE);
    const bool has_parts = standalone && g_app->parts.size() > 1;
    const bool show_parts = has_parts && SendMessageW(g_app->hwnd_model_parts, BM_GETCHECK, 0, 0) == BST_CHECKED;
    ShowWindow(g_app->hwnd_model_parts, has_parts ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_part_list, show_parts ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_reset_parts, show_parts ? SW_SHOW : SW_HIDE);
    const bool modelControls = show_model && !show_map;
    const bool timedSound = show_anim && se.model && !se.model->soundVariants.empty();
    const bool manualSound = modelControls && se.model && !se.model->soundFiles.empty();
    const bool soundAvailable = timedSound || manualSound;
    ShowWindow(g_app->hwnd_model_speed, (modelControls || character) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_anim_sound, timedSound ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_model_sound, modelControls && (manualSound || !timedSound) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_model_volume, soundAvailable ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_model_volume_label, soundAvailable ? SW_SHOW : SW_HIDE);
    if (!timedSound && !g_app->sound_variations.empty()) {
        snd::clear_cues();
        g_app->sound_variations.clear();
    }
    if (!manualSound && snd::effect_playing()) {
        snd::stop_effect();
        SendMessageW(g_app->hwnd_model_sound, CB_SETCURSEL, 0, 0);
    }
    ShowWindow(g_app->hwnd_tex_fullres, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_light_toggle, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_effects_toggle, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_cloth_toggle, (show_model && !show_map && castlemist::render::has_cloth()) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_light_label, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_light_slider, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_light_follow, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_light_angle, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_light_gw2rig, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_submesh_combo, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_lod_combo, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_tex_reduced, (show_model && !show_map) ? SW_SHOW : SW_HIDE);
    bool gizmo_ui = show_model && !show_map;
    ShowWindow(g_app->hwnd_gizmo_move, gizmo_ui ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_gizmo_rotate, gizmo_ui ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_gizmo_scale, gizmo_ui ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_gizmo_grid, gizmo_ui ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_gizmo_reset, gizmo_ui ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_gizmo_readout, gizmo_ui ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_tex_panel,
               (gizmo_ui && castlemist::texpanel::row_count(g_app->hwnd_tex_info) > 0) ? SW_SHOW : SW_HIDE);
    bool audio_multi = show_audio && se.audio_clips.size() > 1;
    ShowWindow(g_app->hwnd_audio_play, show_audio ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_audio_stop, show_audio ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_audio_combo, audio_multi ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_audio_seek, show_audio ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_audio_time, show_audio ? SW_SHOW : SW_HIDE);
    const bool show_homestead = show_map && (render::scene_layer_count(render::LAYER_HOMESTEAD)>0 ||
        (se.map && se.map->homesteadPreview));
    ShowWindow(g_app->hwnd_layer_homestead,show_homestead ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_frame_homestead,show_homestead ? SW_SHOW : SW_HIDE);
    EnableWindow(g_app->hwnd_mode_fly,render::fly_ready());
    ShowWindow(g_app->hwnd_layer_prop, show_map ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_layer_zone, show_map ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_layer_coll, show_map && !(native_map&&use_bgfx) ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_layer_terrain, show_map ? SW_SHOW : SW_HIDE);
    const bool map_toggle = show_map || (show_model && !content_mode && render::scene_active());
    ShowWindow(g_app->hwnd_show_map, map_toggle ? SW_SHOW : SW_HIDE);
    // The inset preview belongs to the orbit map view; the fly view has no pick.
    ShowWindow(g_app->hwnd_map_preview, (show_map && !fly_view_active() && !use_bgfx) ? SW_SHOW : SW_HIDE);

    if (tab == MiddleTab::Compressed) {
        MoveWindow(g_app->hwnd_hex_before, middle_x, content_y, middle_w, content_h, TRUE);
    } else if (tab == MiddleTab::Decompressed) {
        MoveWindow(g_app->hwnd_hex_after, middle_x, content_y, middle_w, content_h, TRUE);
    } else if (tab == MiddleTab::Structure) {
        // A thin toolbar row above the tree: "Chunk:" combo lists every chunk
        // actually present in the current entry's own parsed packfile (id +
        // name) and jumps the tree to whichever one is picked (see preview.cpp's
        // populate_struct_container_combo / on_struct_container_changed).
        constexpr int kComboRowH = 26;
        constexpr int kLabelW = 64;
        MoveWindow(g_app->hwnd_struct_container_label, middle_x + 6, content_y + 5, kLabelW, 18, TRUE);
        MoveWindow(g_app->hwnd_struct_container_combo, middle_x + 6 + kLabelW + 4, content_y + 2,
                   std::max(80, middle_w - kLabelW - 16), 260, TRUE);
        MoveWindow(g_app->hwnd_struct_tree, middle_x, content_y + kComboRowH, middle_w,
                   std::max(0, content_h - kComboRowH), TRUE);
    } else {
        const int kButtonW = 70 + 3*extra;
        const int kButtonH = buttonH;
        constexpr int kGap = 6;
        // In cntc content-browser mode the left portion is a 3-table browser:
        //   Types | Entries   (side by side, top band)
        //   Assets            (full-width table, stacked below them)
        // The preview surface takes whatever is left to the right. The asset table
        // living here (rather than a dropdown over the toolbar) is what keeps the
        // per-surface buttons from ever being covered, at any window size.
        // Content-browser block is now resizable: content_browser_w (total width,
        // dragged by the vertical splitter) and content_assets_ratio (Assets height
        // fraction, dragged by the horizontal splitter). Types/Entries share the
        // block width ~43/57. All clamped so both the block and the preview keep a
        // usable minimum at any window size.
        int clist_col_w = 0;
        if (content_mode) {
            clist_col_w = std::clamp(g_app->content_browser_w, 240, std::max(240, middle_w - 260));
            int master_w = std::max(80, static_cast<int>((clist_col_w - kGap) * 0.43));
            int child_w = std::max(80, clist_col_w - kGap - master_w);
            int avail = std::max(0, content_h - kGap - kSplitterThickness);
            int assets_h = std::clamp(static_cast<int>(avail * g_app->content_assets_ratio),
                                      std::min(avail, 60), std::min(avail, std::max(60, avail - 60)));
            int top_h = std::max(0, avail - assets_h);
            MoveWindow(g_app->hwnd_content_list, middle_x, content_y, master_w, top_h, TRUE);
            MoveWindow(g_app->hwnd_content_child, middle_x + master_w + kGap, content_y, child_w, top_h, TRUE);
            // Horizontal splitter between the top tables and the assets table.
            MoveWindow(g_app->hwnd_split_content_h, middle_x, content_y + top_h, clist_col_w, kSplitterThickness, TRUE);
            MoveWindow(g_app->hwnd_content_asset_list, middle_x,
                       content_y + top_h + kSplitterThickness, clist_col_w, assets_h, TRUE);
            // Vertical splitter between the browser block and the preview surface.
            MoveWindow(g_app->hwnd_split_content, middle_x + clist_col_w, content_y, kSplitterThickness, content_h, TRUE);
        }
        int clist_w = content_mode ? (clist_col_w + kSplitterThickness) : 0;
        int pane_x = middle_x + (content_mode ? clist_w + kGap : 0);
        int pane_w = middle_w - (content_mode ? clist_w + kGap : 0);
        // Wrap the preview controls before positioning the surface below them.
        struct TB { HWND h; int w; int ch; int yPad; };
        auto layout_toolbar = [&](const std::vector<TB>& tb) {
            int rowLeft = pane_x + kGap;
            int right = pane_x + pane_w - kGap;
            int fx = rowLeft, fy = content_y + 3, rows = 1;
            for (const auto& it : tb) {
                if (fx > rowLeft && fx + it.w > right) { fx = rowLeft; fy += kToolbarHeight; rows++; }
                MoveWindow(it.h, fx, fy + it.yPad, it.w, it.ch, TRUE);
                fx += it.w + kGap;
            }
            return rows * kToolbarHeight;
        };
        if (report || movie) {
            std::vector<TB> controls;
            if (movie) {
                SetWindowTextW(g_app->hwnd_scene_timeline, show_video ? L"Timeline" : L"Movie");
                controls.push_back({g_app->hwnd_scene_timeline, 80, kButtonH, 0});
            }
            if (report) {
                if (show_audio && !se.audio_sources.empty())
                    controls.push_back({g_app->hwnd_audio_source, 160, 320, 0});
                const int w = std::clamp(pane_w - 430 - 12*extra - (movie ? 86 : 0) - (show_audio && !se.audio_sources.empty() ? 166 : 0), 120, 280);
                controls.push_back({g_app->hwnd_report_query, w, kButtonH, 0});
                controls.push_back({g_app->hwnd_report_find, 76 + 3*extra, kButtonH, 0});
                if (g_app->dat_loaded) controls.push_back({g_app->hwnd_report_open, 98 + 3*extra, kButtonH, 0});
                controls.push_back({g_app->hwnd_wrap, 54 + 2*extra, kButtonH, 0});
                controls.push_back({g_app->hwnd_smaller, 34 + extra, kButtonH, 0});
                controls.push_back({g_app->hwnd_larger, 34 + extra, kButtonH, 0});
                controls.push_back({g_app->hwnd_text_options, 88 + 3*extra, kButtonH, 0});
            }
            const int height = layout_toolbar(controls);
            content_y += height;
            content_h = std::max(0, content_h - height);
        }
        auto place_button = [&](HWND h, int slot) {
            MoveWindow(h, pane_x + kGap + (kButtonW + kGap) * slot, content_y + 3, kButtonW, kButtonH, TRUE);
        };
        int surface_y = content_y + kToolbarHeight;
        int surface_h = std::max(0, content_h - kToolbarHeight);
        if (show_image) {
            if (show_video) {
                // Transport row: Play/Pause  Stop  Loop  Mute | volume | seek | m:ss
                place_button(g_app->hwnd_video_play, 0);
                place_button(g_app->hwnd_video_stop, 1);
                int vx = pane_x + kGap + (kButtonW + kGap) * 2;
                MoveWindow(g_app->hwnd_video_loop, vx, content_y + 3, 52, kButtonH, TRUE);
                vx += 52 + kGap;
                if (castlemist::vid::has_audio()) {
                    MoveWindow(g_app->hwnd_video_mute, vx, content_y + 3, 52, kButtonH, TRUE);
                    vx += 52 + kGap;
                    MoveWindow(g_app->hwnd_video_volume, vx, content_y + 3, 80, kButtonH, TRUE);
                    vx += 80 + kGap;
                    if (castlemist::vid::track_count() > 1) {
                        MoveWindow(g_app->hwnd_video_track, vx, content_y + 3, 190, 300, TRUE);
                        vx += 190 + kGap;
                    }
                }
                MoveWindow(g_app->hwnd_video_subs, vx, content_y + 3, 52, kButtonH, TRUE);
                vx += 52 + kGap;
                if (g_app->current_entry.cinp_video_ids.size() > 1) {
                    MoveWindow(g_app->hwnd_video_clip, vx, content_y + 3, 150, 300, TRUE);
                    vx += 150 + kGap;
                }
                const int vtime_w = 150; // "m:ss / m:ss  (1234/5678)"
                int vseek_w = std::max(80, (pane_x + pane_w - kGap) - vx - vtime_w - kGap);
                MoveWindow(g_app->hwnd_video_seek, vx, content_y + 3, vseek_w, kButtonH, TRUE);
                MoveWindow(g_app->hwnd_video_time, vx + vseek_w + kGap, content_y + 3, vtime_w, kButtonH, TRUE);
            } else {
                std::vector<TB> image_tb{
                    {g_app->hwnd_zoom_in, kButtonW, kButtonH, 0},
                    {g_app->hwnd_zoom_out, kButtonW, kButtonH, 0},
                    {g_app->hwnd_rotate, kButtonW, kButtonH, 0},
                    {g_app->hwnd_fit, kButtonW, kButtonH, 0},
                    {g_app->hwnd_image_background, 116, kButtonH, 0}
                };
                if (!world) image_tb.insert(image_tb.end()-1, TB{g_app->hwnd_alpha,124,120,0});
                if(se.pimg || world) image_tb.push_back({g_app->hwnd_pimg_layer,150,kButtonH,0});
                const int toolbar_h=layout_toolbar(image_tb);
                surface_y = content_y + toolbar_h;
                surface_h = std::max(0, content_h - toolbar_h);
            }
            MoveWindow(g_app->hwnd_preview, pane_x, surface_y, pane_w, surface_h, TRUE);
            layout_video_subtitle();
            castlemist::gfx::on_resize(pane_w, surface_h);
            // A DXGI_SWAP_EFFECT_DISCARD swapchain otherwise keeps showing its
            // last-Presented frame stretched into the new size until the next
            // real Present() -- force one immediately so resizes never look stale.
            castlemist::gfx::render();
        } else if (show_model || character) {
            const int comboH = 240; // combobox height param drives its dropdown list
            std::vector<TB> tb;
            if (!character) {
                tb.push_back({g_app->hwnd_mode_full, kButtonW, kButtonH, 0});
                tb.push_back({g_app->hwnd_mode_plain, kButtonW, kButtonH, 0});
                tb.push_back({g_app->hwnd_mode_wire, kButtonW, kButtonH, 0});
                tb.push_back({g_app->hwnd_mode_shader, map_surface ? 92 : kButtonW, kButtonH, 0});
                if (show_map) tb.push_back({g_app->hwnd_mode_fly, kButtonW, kButtonH, 0});
                if (show_game_button)
                    tb.push_back({g_app->hwnd_mode_gw2bgfx, native_map ? 88 : 72, kButtonH, 0});
            }
            if (g_app->hwnd_character && !show_map && !content_mode)
                tb.push_back({g_app->hwnd_character, 90, kButtonH, 0});
            tb.push_back({g_app->hwnd_model_reset, kButtonW, kButtonH, 0});
            if (show_variant) tb.push_back({g_app->hwnd_model_variant, 260, comboH, 0});
            if (has_parts) tb.push_back({g_app->hwnd_model_parts, kButtonW, kButtonH, 0});
            if (map_toggle) tb.push_back({g_app->hwnd_show_map, kButtonW, kButtonH, 0});
            if (character) {
                tb.push_back({g_app->hwnd_mode_gw2bgfx, 116, kButtonH, 0});
                tb.push_back({g_app->hwnd_model_speed, 112, comboH, 0});
            } else if (show_map) {
                tb.push_back({g_app->hwnd_layer_prop, kButtonW, kButtonH, 0});
                tb.push_back({g_app->hwnd_layer_terrain, kButtonW, kButtonH, 0});
                tb.push_back({g_app->hwnd_layer_zone, kButtonW, kButtonH, 0});
                tb.push_back({g_app->hwnd_layer_coll, kButtonW, kButtonH, 0});
                if (show_homestead) {
                    tb.push_back({g_app->hwnd_layer_homestead,100,kButtonH,0});
                    tb.push_back({g_app->hwnd_frame_homestead,100,kButtonH,0});
                }
                if (!fly_view_active())
                    tb.push_back({g_app->hwnd_map_preview, kButtonW, kButtonH, 0});
            } else {
                tb.push_back({g_app->hwnd_skel_toggle, kButtonW, kButtonH, 0});
                if (show_anim) {
                    tb.push_back({g_app->hwnd_anim_combo, 150, comboH, 0});
                    tb.push_back({g_app->hwnd_anim_play, 56, kButtonH, 0});
                    if (timedSound) tb.push_back({g_app->hwnd_anim_sound, 94, kButtonH, 0});
                    tb.push_back({g_app->hwnd_emotes, 68, kButtonH, 0});
                }
                tb.push_back({g_app->hwnd_tex_fullres, 90, kButtonH, 0});
                tb.push_back({g_app->hwnd_light_toggle, 70, kButtonH, 0});
                tb.push_back({g_app->hwnd_submesh_combo, 190, comboH, 0});
                tb.push_back({g_app->hwnd_lod_combo, 90, comboH, 0});
                tb.push_back({g_app->hwnd_tex_reduced, 100, kButtonH, 0});
                if (castlemist::texpanel::row_count(g_app->hwnd_tex_info) > 0)
                    tb.push_back({g_app->hwnd_tex_panel, 74, kButtonH, 0});
                tb.push_back({g_app->hwnd_effects_toggle, 76, kButtonH, 0});
                tb.push_back({g_app->hwnd_model_speed, 112, comboH, 0});
                if (manualSound || !timedSound) tb.push_back({g_app->hwnd_model_sound, 142, comboH, 0});
                if (soundAvailable) {
                    tb.push_back({g_app->hwnd_model_volume_label, 86, kButtonH, 3});
                    tb.push_back({g_app->hwnd_model_volume, 112, kButtonH, 0});
                }
                if (castlemist::render::has_cloth()) tb.push_back({g_app->hwnd_cloth_toggle, 60, kButtonH, 0});
                tb.push_back({g_app->hwnd_light_label, 34, kButtonH, 4});
                tb.push_back({g_app->hwnd_light_slider, 130, kButtonH, 0});
                tb.push_back({g_app->hwnd_light_gw2rig, 62, kButtonH, 0});
                tb.push_back({g_app->hwnd_light_follow, 78, kButtonH, 0});
                tb.push_back({g_app->hwnd_light_angle, 110, kButtonH, 0});
                tb.push_back({g_app->hwnd_gizmo_move, 52, kButtonH, 0});
                tb.push_back({g_app->hwnd_gizmo_rotate, 52, kButtonH, 0});
                tb.push_back({g_app->hwnd_gizmo_scale, 52, kButtonH, 0});
                tb.push_back({g_app->hwnd_gizmo_grid, 44, kButtonH, 0});
                tb.push_back({g_app->hwnd_gizmo_reset, 68, kButtonH, 0});
            }
            int toolbar_h = layout_toolbar(tb);
            int surf_y = content_y + toolbar_h;
            int surf_h = std::max(0, content_h - toolbar_h);
            if (show_parts) {
                const int width = std::min(220, std::max(0, pane_w / 3));
                const int list_h = std::max(0, surf_h - kButtonH - kGap);
                pane_w -= width;
                MoveWindow(g_app->hwnd_part_list, pane_x + pane_w, surf_y, width, list_h, TRUE);
                ListView_SetColumnWidth(g_app->hwnd_part_list, 0, std::max(100, width - 22));
                MoveWindow(g_app->hwnd_reset_parts, pane_x + pane_w, surf_y + list_h + kGap, width, kButtonH, TRUE);
            }
            if (use_bgfx) {
                if (!g_app->hero_panel) {
                    MoveWindow(g_app->hwnd_model_bgfx, pane_x, surf_y, pane_w, surf_h, TRUE);
                    castlemist::gw2bgfxview::on_resize(pane_w, surf_h);
                    render_model_frame(true);
                }
            } else {
                MoveWindow(g_app->hwnd_model, pane_x, surf_y, pane_w, surf_h, TRUE);
                castlemist::render::on_resize(pane_w, surf_h);
                render_model_frame(false);
            }
        } else if (show_audio) {
            // Audio: a Play/Stop row + a seek bar + "m:ss / m:ss" time readout above
            // the info text (with a sound selector for multi-sound banks).
            place_button(g_app->hwnd_audio_play, 0);
            place_button(g_app->hwnd_audio_stop, 1);
            int cx = pane_x + kGap + (kButtonW + kGap) * 2;
            if (se.audio_clips.size() > 1) {
                MoveWindow(g_app->hwnd_audio_combo, cx, content_y + 3, 160, 300, TRUE);
                cx += 160 + kGap;
            }
            const int time_w = 96;
            int seek_w = std::max(80, (pane_x + pane_w - kGap) - cx - time_w - kGap);
            MoveWindow(g_app->hwnd_audio_seek, cx, content_y + 3, seek_w, kButtonH, TRUE);
            MoveWindow(g_app->hwnd_audio_time, cx + seek_w + kGap, content_y + 3, time_w, kButtonH, TRUE);
            MoveWindow(g_app->hwnd_text_preview, pane_x, surface_y, pane_w, surface_h, TRUE);
        } else if (show_strs) {
            // strs: the record table fills the whole pane (no toolbar of its own).
            MoveWindow(g_app->hwnd_strs_list, pane_x, content_y, pane_w, content_h, TRUE);
        } else {
            // text / unrecognized / content summary: full-height text control.
            // Nothing floats over the toolbar band anymore, so it can fill the pane.
            if (show_afnt) {
                MoveWindow(g_app->hwnd_afnt_preview, pane_x + kGap, content_y + 3,
                           std::max(0, std::min(160, pane_w - 2 * kGap)), kButtonH, TRUE);
                MoveWindow(g_app->hwnd_text_preview, pane_x, surface_y, pane_w, surface_h, TRUE);
            } else {
                MoveWindow(g_app->hwnd_text_preview, pane_x, content_y, pane_w, content_h, TRUE);
            }
        }
    }

    x = middle_x + middle_w;
    MoveWindow(g_app->hwnd_split_middle_info, x, 0, kSplitterThickness, usable_h, TRUE);
    x += kSplitterThickness;
    int right_w = std::max(0, client_w - x);

    // Right column: info panel on top, the per-submesh texture panel below it.
    // The texture panel only claims space when there is actually something to
    // show -- a single-model preview, the toggle on, and at least one resolved
    // texture -- so every other entry type keeps the full-height info panel it had
    // before. (Map scenes are excluded: they are many models, not one submesh set.)
    bool tex_visible = gizmo_ui && g_app->show_tex_panel && castlemist::texpanel::row_count(g_app->hwnd_tex_info) > 0;
    ShowWindow(g_app->hwnd_tex_info, tex_visible ? SW_SHOW : SW_HIDE);
    ShowWindow(g_app->hwnd_split_info_tex, tex_visible ? SW_SHOW : SW_HIDE);
    if (tex_visible) {
        int avail = std::max(0, usable_h - kSplitterThickness);
        int tex_h = std::clamp(static_cast<int>(avail * g_app->tex_panel_ratio), std::min(avail, 80),
                               std::max(0, avail - 60));
        int info_h = std::max(0, avail - tex_h);
        MoveWindow(g_app->hwnd_info, x, 0, right_w, info_h, TRUE);
        MoveWindow(g_app->hwnd_split_info_tex, x, info_h, right_w, kSplitterThickness, TRUE);
        MoveWindow(g_app->hwnd_tex_info, x, info_h + kSplitterThickness, right_w, tex_h, TRUE);
    } else {
        MoveWindow(g_app->hwnd_info, x, 0, right_w, usable_h, TRUE);
    }

    // Bottom status strip: label on the left, progress bar on the right.
    const int status_y = usable_h;
    const int progress_w = 200;
    const int inner_h = kStatusBarHeight - 6;
    MoveWindow(g_app->hwnd_progress, std::max(0, client_w - progress_w - 8), status_y + 3, progress_w, inner_h, TRUE);
    MoveWindow(g_app->hwnd_status_label, 8, status_y + 3, std::max(0, client_w - progress_w - 24), inner_h, TRUE);
}

void relayout() {
    if (g_app == nullptr) {
        return;
    }
    RECT rc;
    GetClientRect(g_app->hwnd_main, &rc);
    layout_children(rc.right - rc.left, rc.bottom - rc.top);
}


} // namespace castlemist::ui

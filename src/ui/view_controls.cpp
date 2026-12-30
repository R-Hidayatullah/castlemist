/// @file
/// @brief Toolbar commands: zoom, fit, render mode, gizmo mode, LOD selectors.

#include "detail/app_state.h"
#include "detail/emotes.h"

#include "castlemist/core/text.h"
#include "castlemist/native/gw2model.hpp"
#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <map>

namespace castlemist::ui {

// Pausing a clip must leave the independent particle and cloth clocks running.
void update_model_timer() {
    const bool active = render::is_playing() || render::cloth_enabled() || render::has_effects();
    if (active) SetTimer(g_app->hwnd_main, TIMER_ANIM, 16, nullptr);
    else KillTimer(g_app->hwnd_main, TIMER_ANIM);
}

void set_export_enabled(bool enabled) {
    if (g_file_menu == nullptr) {
        return;
    }
    UINT flags = enabled ? MF_ENABLED : (MF_GRAYED | MF_DISABLED);
    EnableMenuItem(g_file_menu, ID_FILE_EXPORT_COMPRESSED, flags);
    EnableMenuItem(g_file_menu, ID_FILE_EXPORT_DECOMPRESSED, flags);
}

void show_loading(bool loading, uint32_t mft_index) {
    if (g_app == nullptr) {
        return;
    }
    if (loading) {
        wchar_t buf[128];
        swprintf(buf, 128, L"Loading entry #%u...", mft_index);
        SetWindowTextW(g_app->hwnd_status_label, buf);
        ShowWindow(g_app->hwnd_progress, SW_SHOW);
        SendMessageW(g_app->hwnd_progress, PBM_SETMARQUEE, TRUE, 30);
    } else {
        SendMessageW(g_app->hwnd_progress, PBM_SETMARQUEE, FALSE, 0);
        ShowWindow(g_app->hwnd_progress, SW_HIDE);
        SetWindowTextW(g_app->hwnd_status_label, L"Ready");
    }
}

void zoom_by(float factor) {
    if (g_app == nullptr) {
        return;
    }
    g_app->preview_zoom = std::clamp(g_app->preview_zoom * factor, 0.05f, castlemist::gfx::pimg_active()?1024.f:40.f);
    castlemist::gfx::set_view(g_app->preview_zoom, g_app->preview_pan_x, g_app->preview_pan_y);
    InvalidateRect(g_app->hwnd_preview, nullptr, FALSE);
}

void rotate_90() {
    if (g_app == nullptr) {
        return;
    }
    g_app->preview_rotation_quarters = (g_app->preview_rotation_quarters + 1) % 4;
    g_app->preview_pan_x = 0.0f;
    g_app->preview_pan_y = 0.0f;
    castlemist::gfx::set_rotation(g_app->preview_rotation_quarters);
    castlemist::gfx::set_view(g_app->preview_zoom, g_app->preview_pan_x, g_app->preview_pan_y);
    InvalidateRect(g_app->hwnd_preview, nullptr, FALSE);
}

void fit_view() {
    if (g_app == nullptr) {
        return;
    }
    g_app->preview_zoom = 1.0f;
    g_app->preview_pan_x = 0.0f;
    g_app->preview_pan_y = 0.0f;
    castlemist::gfx::reset_view();
    InvalidateRect(g_app->hwnd_preview, nullptr, FALSE);
}

GamePreviewTarget game_preview_target() {
    if (!g_app) return GamePreviewTarget::None;
    const bool content = g_app->current_entry.kind == PreviewKind::Content;
    const auto& entry = content ? g_app->content_sub : g_app->current_entry;
    const uint32_t row = content ? g_app->content_sub_mft_index : g_app->current_mft_index;
    const bool model = g_app->has_loaded_entry && (!content || g_app->content_sub_loaded) &&
                       entry.kind == PreviewKind::Model && entry.model &&
                       row < g_app->data_gw2.mft_data_list.size();
    return choose_game_preview_target(g_app->character_preview,
                                      !content && (render::scene_shown() ||
                                          (g_app->has_loaded_entry && entry.kind==PreviewKind::Map && entry.map && entry.map->deferredNativeModels)), model);
}

void leave_archive_bgfx() {
    if (!g_app || !g_app->bgfx_view_active) return;
    close_character_dialog();
    if (gw2bgfxview::has_map()) { gw2bgfxview::clear_model(); g_app->bgfx_model_loaded=false; }
    g_app->bgfx_view_active = false;
    if (g_app->hwnd_mode_gw2bgfx)
        SendMessageW(g_app->hwnd_mode_gw2bgfx, BM_SETCHECK, BST_UNCHECKED, 0);
}

// Lazily extract + build the real game (bgfx DXBC) shaders for the current map
// scene the first time the map "Shader" mode is picked. Kept out of the initial
// map load (which stays prop-only fast); done here on demand with a wait cursor.
void ensure_map_game_materials() {
    if (g_app == nullptr || !castlemist::render::scene_shown()) return;
    if (castlemist::render::scene_game_ready()) return;
    if (!g_app->current_entry.map) return;
    MapScene& ms = *g_app->current_entry.map;
    SetWindowTextW(g_app->hwnd_status_label, L"Building map game shaders...");
    UpdateWindow(g_app->hwnd_status_label);
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    if (augment_map_scene_game(ms, g_app->data_gw2.file_info.file_path))
        castlemist::render::build_scene_game_materials(ms.models);
    SetCursor(old);
}

// The fly view owns the surface only when it is the selected mode, a map is
// loaded, and the bgfx "Game 1:1" surface is not on top of it.
bool fly_view_active() {
    return g_app != nullptr && !g_app->bgfx_view_active &&
           g_app->model_mode == castlemist::render::RenderMode::MapFly &&
           castlemist::render::fly_ready() && castlemist::render::scene_shown();
}

// The fly camera integrates WASD over real time, so unlike every other view here
// it needs a clock rather than a repaint-on-demand. The timer runs only while the
// fly view is actually up; leaving the mode stops it (and releases the keys, so a
// key held during the switch cannot leave the camera drifting).
void update_fly_timer() {
    if (g_app == nullptr || g_app->hwnd_main == nullptr) return;
    bool want = fly_view_active();
    if (want) {
        QueryPerformanceCounter(&g_app->fly_qpc_last);
        g_app->fly_qpc_init = true;
        SetTimer(g_app->hwnd_main, TIMER_FLY, 16, nullptr); // ~60 Hz
    } else {
        KillTimer(g_app->hwnd_main, TIMER_FLY);
        g_app->fly_qpc_init = false;
        g_app->fly_looking = false;
        castlemist::render::fly_clear_keys();
    }
    if (g_app->hwnd_fly_hud != nullptr)
        ShowWindow(g_app->hwnd_fly_hud, want ? SW_SHOW : SW_HIDE);
    if (want) update_fly_hud();
}

void update_fly_hud() {
    if (g_app == nullptr || g_app->hwnd_fly_hud == nullptr) return;
    float pos[3];
    castlemist::render::fly_get_pos(pos);
    int visible = 0, draws = 0, ktris = 0;
    float ms = 0;
    castlemist::render::fly_stats(visible, draws, ktris, ms);
    wchar_t buf[320];
    _snwprintf_s(buf, _TRUNCATE,
                 L"%.0f, %.0f, %.0f\n"
                 L"speed %.0f/s   view %.0f\n"
                 L"%d instances  %d draws  %dk tris\n"
                 L"cull+submit %.2f ms\n"
                 L"WASD move  Q/E alt  drag look (free)  Z/C roll  L level  wheel speed",
                 pos[0], pos[1], pos[2], castlemist::render::fly_speed(),
                 castlemist::render::fly_view_distance(), visible, draws, ktris, ms);
    wchar_t previous[320]{};
    GetWindowTextW(g_app->hwnd_fly_hud,previous,320);
    if (wcscmp(previous,buf)!=0) SetWindowTextW(g_app->hwnd_fly_hud, buf);
}

void set_model_mode(castlemist::render::RenderMode mode) {
    if (g_app == nullptr) {
        return;
    }
    if (mode == castlemist::render::RenderMode::MapFly && !castlemist::render::fly_ready())
        mode = castlemist::render::RenderMode::Full;
    const bool wasFly = fly_view_active();
    const bool wasMapShader = g_app->model_mode == render::RenderMode::GameShader && render::scene_shown();
    g_app->model_mode = mode;
    // Full / Plain / Wireframe / Shader all belong to the Direct3D 11 renderer,
    // so picking one has to bring its surface back. Without this the mode did
    // change underneath, but the "Game 1:1" bgfx surface stayed on top of it
    // and nothing appeared to happen -- the buttons looked dead.
    const bool wasBgfx = g_app->bgfx_view_active;
    leave_archive_bgfx();
    // A retained map is not the active surface while previewing a model.
    const bool mapShader = mode == render::RenderMode::GameShader && render::scene_shown();
    if (mapShader && !(g_app->current_entry.map && g_app->current_entry.map->deferredNativeModels)) ensure_map_game_materials();
    // The fly view is a map view: selecting it brings the map back to the surface
    // even if a model preview had taken it.
    if (mode == castlemist::render::RenderMode::MapFly && castlemist::render::scene_active()) {
        castlemist::render::set_scene_shown(true);
        if (g_app->hwnd_show_map != nullptr)
            SendMessageW(g_app->hwnd_show_map, BM_SETCHECK, BST_CHECKED, 0);
    }
    castlemist::render::set_mode(mode);
    update_model_timer();
    update_fly_timer();
    if (wasBgfx || wasFly != fly_view_active() || mode == render::RenderMode::MapFly)
        relayout();
    InvalidateRect(g_app->hwnd_model, nullptr, FALSE);
    if (mapShader) SetWindowTextW(g_app->hwnd_status_label,
        render::scene_game_ready() ? L"Map shaders: game prop shaders + reconstruction fallback."
                                   : L"Map shaders unavailable; using reconstructed materials.");
    else if (wasMapShader) SetWindowTextW(g_app->hwnd_status_label, L"Ready");
    if (g_app->current_entry.map && g_app->current_entry.map->deferredNativeModels)
        SetWindowTextW(g_app->hwnd_status_label,L"Legacy ground only: reopen without CASTLEMIST_NATIVE_MAP for full legacy preview.");
}

void reset_model_view() {
    // Reset whichever surface is actually on screen.
    if (g_app != nullptr && g_app->bgfx_view_active) {
        castlemist::gw2bgfxview::reset_view();
        InvalidateRect(g_app->hwnd_model_bgfx, nullptr, FALSE);
        return;
    }
    castlemist::render::reset_view();
    InvalidateRect(g_app->hwnd_model, nullptr, FALSE);
}

// Refresh the transform-readout overlay with the current Loc/Rot/Scale values.
void update_gizmo_readout() {
    if (g_app == nullptr || g_app->hwnd_gizmo_readout == nullptr) return;
    float p[3], r[3], s[3];
    castlemist::render::get_object_transform(p, r, s);
    const wchar_t* mode = L"Move";
    switch (castlemist::render::gizmo_mode()) {
        case castlemist::render::GizmoMode::Rotate: mode = L"Rotate"; break;
        case castlemist::render::GizmoMode::Scale: mode = L"Scale"; break;
        case castlemist::render::GizmoMode::None: mode = L"View"; break;
        default: break;
    }
    wchar_t buf[256];
    swprintf(buf, 256,
             L"%ls\nLoc   X %.2f  Y %.2f  Z %.2f\nRot   X %.1f  Y %.1f  Z %.1f\nScale X %.2f  Y %.2f  Z %.2f",
             mode, p[0], p[1], p[2], r[0], r[1], r[2], s[0], s[1], s[2]);
    SetWindowTextW(g_app->hwnd_gizmo_readout, buf);
}

// Switch gizmo mode and keep the three push-buttons in a radio state.
void set_gizmo_mode_ui(castlemist::render::GizmoMode m) {
    castlemist::render::set_gizmo_mode(m);
    SendMessageW(g_app->hwnd_gizmo_move, BM_SETCHECK,
                 m == castlemist::render::GizmoMode::Translate ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_app->hwnd_gizmo_rotate, BM_SETCHECK,
                 m == castlemist::render::GizmoMode::Rotate ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_app->hwnd_gizmo_scale, BM_SETCHECK,
                 m == castlemist::render::GizmoMode::Scale ? BST_CHECKED : BST_UNCHECKED, 0);
    update_gizmo_readout();
    InvalidateRect(g_app->hwnd_model, nullptr, FALSE);
}

static std::wstring model_name(const std::string& name) {
    if (name.find_first_not_of(" \t\r\n") == std::string::npos) return {};
    return core::bytes_to_wide({name.begin(), name.end()});
}

static std::map<uint64_t, std::wstring> part_names(const ModelPreview& model) {
    std::map<uint64_t, std::wstring> names;
    for (const auto& mesh : model.meshes)
        if (mesh.visBone) names.try_emplace(mesh.visBone);
    if (names.empty()) return names;
    for (const auto& joint : model.joints) {
        auto bone = castlemist::model::tokenizeBoneName(joint.name);
        auto it = names.find(bone);
        if (it == names.end() || !it->second.empty()) continue;
        // GEOM references the leaf of the skeleton joint name by token.
        it->second = model_name(joint.name.substr(joint.name.rfind(':') + 1));
    }
    return names;
}

// Keep all materials of a named part together. Without a visibility group,
// let the user control each mesh separately, even on models with no rig.
std::vector<ModelPart> model_parts(const ModelPreview& model) {
    std::vector<ModelPart> parts;
    std::map<uint64_t, size_t> rows;
    auto names = part_names(model);
    for (const auto& mesh : model.meshes) {
        if (mesh.indices.empty() || mesh.vertices.empty()) continue;
        if (mesh.visBone) {
            auto [it, added] = rows.emplace(mesh.visBone, parts.size());
            if (!added) {
                parts[it->second].meshes.push_back(mesh.sourceIndex);
                continue;
            }
        }
        auto label = names[mesh.visBone];
        if (label.empty())
            label = L"Mesh " + std::to_wstring(mesh.sourceIndex) + L" (mat " + std::to_wstring(mesh.materialIndex) + L")";
        parts.push_back({std::move(label), mesh.visBone, {mesh.sourceIndex}});
    }
    return parts;
}

// Props can use one-frame clips to swap entire sets of meshes. Keep the clip
// index so its pose and emitters always travel with the geometry in both views.
std::vector<ModelVariant> model_variants(const ModelPreview& model) {
    // Count how many distinct states show each group so shared parts can be
    // left out of the labels, even when several materials use the same group.
    std::map<uint64_t, size_t> groups;
    for (const auto& mesh : model.meshes)
        if (mesh.visBone) groups.emplace(mesh.visBone, 0);
    if (groups.empty()) return {};

    std::vector<ModelVariant> variants;
    std::map<std::vector<uint64_t>, size_t> rows;
    const auto count = std::min(model.animClips.size(), model.visibility.clips.size());
    for (int clip = -1; clip < int(count); ++clip) {
        // Imported motion belongs in the animation menu only.
        if (clip >= 0 && size_t(clip) < model.animClipBank.size() && model.animClipBank[clip]) continue;
        const auto& vis = model.visibility.select(clip);
        if (vis.tracks.empty()) continue;
        std::vector<uint64_t> visible;
        bool changing = false;
        for (const auto& [bone, uses] : groups) {
            const bool shown = vis.shown(bone);
            auto track = vis.tracks.find(bone);
            if (track != vis.tracks.end() && !track->second.empty() && track->second.back() > 0) {
                changing = true;
                break;
            }
            if (shown) visible.push_back(bone);
        }
        if (changing || visible.empty()) continue;
        auto [it, added] = rows.emplace(visible, variants.size());
        if (added) {
            variants.emplace_back();
            for (auto bone : visible) ++groups[bone];
        }
        variants[it->second].clips.push_back(clip);
    }
    if (variants.size() < 2) return {};

    // Name only the parts that change between presets.
    auto names = part_names(model);
    for (const auto& [visible, row] : rows) {
        auto& variant = variants[row];
        for (auto bone : visible) {
            if (groups[bone] == variants.size()) continue;
            if (names[bone].empty()) { variant.label.clear(); break; }
            if (!variant.label.empty()) variant.label += L" + ";
            variant.label += names[bone];
        }
        // Bind pose (-1) can share its visible meshes with a named clip.
        if (variant.label.empty()) {
            for (int clip : variant.clips) {
                if (clip < 0) continue;
                variant.label = model_name(model.animClips[clip].name);
                if (!variant.label.empty()) break;
            }
        }
        variant.label = variant.label.empty() ? L"Variant " + std::to_wstring(row + 1)
                                              : L"Variant - " + variant.label;
    }
    return variants;
}

void refresh_part_checks() {
    const auto& entry = g_app->current_entry.kind == PreviewKind::Content ? g_app->content_sub : g_app->current_entry;
    if (!entry.model) return;
    const int clip = render::current_animation();
    const auto& vis = entry.model->visibility.select(clip);
    const float duration = render::animation_duration(clip);
    const float time = g_app->bgfx_view_active ? gw2bgfxview::anim_time() : render::anim_time();
    const float seconds = castlemist::model::clip_time(time, duration);
    HWND list = g_app->hwnd_part_list;
    g_app->updating_parts = true;
    for (int i = 0; i < int(g_app->parts.size()); ++i) {
        const auto& part = g_app->parts[i];
        bool shown = g_app->mesh_overrides.shown(part.meshes.front(), part.bone, vis, seconds);
        if (ListView_GetCheckState(list, i) != shown) ListView_SetCheckState(list, i, shown);
    }
    g_app->updating_parts = false;
}

static void apply_part_choices() {
    const auto& overrides = g_app->mesh_overrides;
    render::set_mesh_overrides(overrides);
    if (g_app->bgfx_model_loaded) gw2bgfxview::set_mesh_overrides(overrides);
    const bool custom = !overrides.meshes.empty();
    EnableWindow(g_app->hwnd_reset_parts, custom);
    SetWindowTextW(g_app->hwnd_model_parts, custom ? L"Parts *" : L"Parts");
    HWND variants = g_app->hwnd_model_variant;
    auto variant = SendMessageW(g_app->hwnd_anim_combo, CB_GETITEMDATA, render::current_animation() + 1, 0);
    SendMessageW(variants, CB_SETCURSEL, custom || variant <= 0 ? -1 : variant - 1, 0);
    SendMessageW(variants, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(custom ? L"Custom parts" : L"Choose variant"));
    refresh_part_checks();
    InvalidateRect(g_app->hwnd_model, nullptr, FALSE);
    if (g_app->hwnd_model_bgfx) InvalidateRect(g_app->hwnd_model_bgfx, nullptr, FALSE);
}

void toggle_model_part(int row, bool shown) {
    if (row < 0 || row >= int(g_app->parts.size())) return;
    for (auto index : g_app->parts[row].meshes) g_app->mesh_overrides.meshes[index] = shown;
    apply_part_choices();
}

void reset_model_parts() {
    g_app->mesh_overrides.meshes.clear();
    apply_part_choices();
}

int choose_emote(HWND button, bool character) {
    const auto choices = emoteClips(extract::emote_tokens(g_app->data_gw2),
        character ? gw2bgfxview::animation_count() : render::animation_count(),
        character ? gw2bgfxview::animation_name : render::animation_name);
    auto menu = CreatePopupMenu();
    if (!menu) return -1;
    if (choices.empty())
        AppendMenuW(menu, MF_GRAYED, 0, L"No matching emote clips in this rig");
    for (const auto& [label, index] : choices)
        AppendMenuW(menu, MF_STRING, index + 1, core::from_ascii(label).c_str());
    RECT r{};
    GetWindowRect(button, &r);
    int selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                  r.left, r.bottom, 0, GetParent(button), nullptr);
    DestroyMenu(menu);
    return selected - 1;
}

void select_model_animation(int clip) {
    // Both views decode valid clips in file order. Combo item 0 is bind pose.
    snd::clear_cues();
    g_app->anim_sound_start = clip >= 0;
    render::set_animation(clip);
    if (gw2bgfxview::character_race() < 0) gw2bgfxview::set_animation(clip);
    SendMessageW(g_app->hwnd_anim_combo, CB_SETCURSEL, clip + 1, 0);
    reset_model_parts();
}

void populate_animation_controls(const ModelPreview& model) {
    KillTimer(g_app->hwnd_main, TIMER_ANIM);
    SendMessageW(g_app->hwnd_anim_play, BM_SETCHECK, BST_UNCHECKED, 0);
    render::set_playing(false);
    gw2bgfxview::set_playing(false);
    HWND clips = g_app->hwnd_anim_combo, variants = g_app->hwnd_model_variant;
    SendMessageW(clips, CB_RESETCONTENT, 0, 0);
    SendMessageW(variants, CB_RESETCONTENT, 0, 0);
    g_app->updating_parts = true;
    g_app->parts = model_parts(model);
    ListView_DeleteAllItems(g_app->hwnd_part_list);
    for (const auto& part : g_app->parts)
        lv_add_row(g_app->hwnd_part_list, 0, part.label.c_str());
    g_app->updating_parts = false;
    if (!render::has_skeleton()) {
        gw2bgfxview::set_animation(-1);
        reset_model_parts();
        return;
    }

    SendMessageW(clips, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Bind pose (rest)"));
    for (int i = 0; i < render::animation_count(); ++i) {
        wchar_t item[160], name[96]{};
        const char* nm = render::animation_name(i);
        MultiByteToWideChar(CP_UTF8, 0, (nm && *nm) ? nm : "clip", -1, name, 96);
        swprintf(item, 160, L"%ls  (%.2fs)", name, render::animation_duration(i));
        std::wstring label = item;
        if (size_t(i) < model.soundTracks.size() && !model.soundTracks[i].events.empty())
            label = L"[S] " + label;
        SendMessageW(clips, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    // Each variant points to a representative clip. Several clips can point
    // back to the same variant, and a zero item value means no static match.
    for (const auto& variant : model_variants(model)) {
        auto row = SendMessageW(variants, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(variant.label.c_str()));
        SendMessageW(variants, CB_SETITEMDATA, row, variant.clips.front() + 1);
        for (int clip : variant.clips)
            SendMessageW(clips, CB_SETITEMDATA, clip + 1, row + 1);
    }
    // Some models have no visible preset in bind pose. Start on the first
    // authored configuration in that case instead of stacking every variant.
    const bool missingRest = SendMessageW(variants, CB_GETCOUNT, 0, 0) > 1 &&
                             SendMessageW(clips, CB_GETITEMDATA, 0, 0) == 0;
    select_model_animation(missingRest ? int(SendMessageW(variants, CB_GETITEMDATA, 0, 0)) - 1 : -1);
}

// The LOD/texture controls target this submesh: combo item 0 = "All submeshes"
// (-1, the overall control); item k = submesh k-1.
int lod_target_submesh() {
    int c = static_cast<int>(SendMessageW(g_app->hwnd_submesh_combo, CB_GETCURSEL, 0, 0));
    return c <= 0 ? -1 : c - 1;
}

// Repopulate the LOD combo + reduced-tex checkbox to reflect the current submesh
// selection ("All" shows the max LOD range and an unchecked box as a neutral start).
void refresh_lod_controls() {
    if (g_app == nullptr) return;
    int sub = lod_target_submesh();
    int nlod = (sub < 0) ? castlemist::render::max_lod_count() : castlemist::render::submesh_lod_count(sub);
    if (nlod < 1) nlod = 1;
    SendMessageW(g_app->hwnd_lod_combo, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < nlod; ++i) {
        wchar_t b[24];
        swprintf(b, 24, L"LOD %d", i);
        SendMessageW(g_app->hwnd_lod_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
    }
    int curLod = (sub < 0) ? 0 : castlemist::render::submesh_lod(sub);
    SendMessageW(g_app->hwnd_lod_combo, CB_SETCURSEL, std::min(curLod, nlod - 1), 0);
    bool reduced = (sub >= 0) && castlemist::render::submesh_tex_reduced(sub);
    SendMessageW(g_app->hwnd_tex_reduced, BM_SETCHECK, reduced ? BST_CHECKED : BST_UNCHECKED, 0);
}

// Rebuild the submesh selector for a freshly loaded model.
void populate_lod_controls() {
    if (g_app == nullptr) return;
    SendMessageW(g_app->hwnd_submesh_combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_app->hwnd_submesh_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"All submeshes"));
    int n = castlemist::render::submesh_count();
    for (int i = 0; i < n; ++i) {
        wchar_t w[160];
        MultiByteToWideChar(CP_UTF8, 0, castlemist::render::submesh_label(i), -1, w, 160);
        SendMessageW(g_app->hwnd_submesh_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(w));
    }
    SendMessageW(g_app->hwnd_submesh_combo, CB_SETCURSEL, 0, 0);
    refresh_lod_controls();
}

// Index of the audio sound currently selected (0 for single-clip entries).
// The entry whose audio is active: the clicked content sub-asset in cntc browser mode,
// otherwise the main selected entry.

} // namespace castlemist::ui

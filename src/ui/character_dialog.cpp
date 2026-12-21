/// Modeless character and equipment editor for the archive's bgfx surface.
#include "detail/app_state.h"
#include "detail/character_ids.h"
#include "detail/character_lookup.h"

#include "castlemist/core/text.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <commdlg.h>
#include <cwchar>

namespace castlemist::ui {
namespace {
namespace view = castlemist::gw2bgfxview;
using view::Slot;

constexpr const wchar_t* slots[] = {
    L"Main hand", L"Off hand", L"Shield", L"Back", L"Head", L"Hair", L"Face",
    L"Shoulders", L"Chest", L"Gloves", L"Legs", L"Boots", L"Outfit"
};
static_assert(std::size(slots) == size_t(Slot::Count));
constexpr uint32_t types[] = {0, cmap::CONTENT_TYPE_SKIN, cmap::CONTENT_TYPE_OUTFIT, cmap::CONTENT_TYPE_ITEM};

Slot selectedSlot(HWND dlg) {
    return static_cast<Slot>(SendDlgItemMessageW(dlg, IDC_PARTS, LB_GETCURSEL, 0, 0));
}

void status(HWND dlg, const std::wstring& text) {
    SetDlgItemTextW(dlg, IDC_CHARACTER_STATUS, text.c_str());
}

void refresh() {
    InvalidateRect(g_app->hwnd_model_bgfx, nullptr, FALSE);
}

constexpr COLORREF colors[] = {
    RGB(182, 44, 51), RGB(248, 179, 64), RGB(36, 175, 130), RGB(48, 132, 246),
    RGB(156, 78, 229), RGB(230, 237, 244), RGB(48, 53, 67)
};
constexpr COLORREF tones[] = {
    RGB(255, 231, 215), RGB(233, 181, 148), RGB(193, 135, 95), RGB(136, 85, 65),
    RGB(89, 56, 48), RGB(130, 203, 143), RGB(134, 175, 244)
};
static_assert(std::size(colors) == std::size(tones));

bool swatch(int id, bool& skin, COLORREF& color) {
    skin = id >= IDC_SKIN_SWATCH;
    unsigned i = id - (skin ? IDC_SKIN_SWATCH : IDC_PIECE_SWATCH);
    if (i >= std::size(colors)) return false;
    color = skin ? tones[i] : colors[i];
    return true;
}

void updateColors(HWND dlg) {
    const auto slot = selectedSlot(dlg);
    if (slot < Slot::MainHand || slot >= Slot::Count) return;
    SetDlgItemTextW(dlg, IDC_PIECE_LABEL, slots[int(slot)]);
    const bool piece = view::can_color(slot);
    const bool skin = view::character_race() >= 0;
    EnableWindow(GetDlgItem(dlg, IDC_PIECE_COLOR), piece);
    EnableWindow(GetDlgItem(dlg, IDC_SKIN_COLOR), skin);
    EnableWindow(GetDlgItem(dlg, IDC_RESET_PIECE), piece && view::equipped(slot).color != CLR_INVALID);
    EnableWindow(GetDlgItem(dlg, IDC_RESET_SKIN), skin && view::skin_color() != CLR_INVALID);
    for (int row : {IDC_PIECE_SWATCH, IDC_SKIN_SWATCH}) {
        for (int i = 0; i < int(std::size(colors)); ++i) {
            HWND button = GetDlgItem(dlg, row + i);
            EnableWindow(button, row == IDC_PIECE_SWATCH ? piece : skin);
            InvalidateRect(button, nullptr, TRUE);
        }
    }
}

void changeColor(HWND dlg, bool skin, COLORREF value) {
    const auto slot = selectedSlot(dlg);
    if (skin) {
        view::set_skin_color(value);
    } else {
        auto item = view::equipped(slot);
        if (!view::can_color(slot)) return;
        item.color = value;
        std::string error;
        if (!view::equip(g_app->data_gw2, slot, item, error)) {
            status(dlg, core::from_ascii(error));
            return;
        }
    }
    updateColors(dlg);
    refresh();
    wchar_t rgb[12]{};
    swprintf(rgb, std::size(rgb), L"#%02X%02X%02X", GetRValue(value), GetGValue(value), GetBValue(value));
    status(dlg, std::wstring(skin ? L"Skin tone" : slots[int(slot)]) +
        (value == CLR_INVALID ? L" restored to original color." : L" preview " + std::wstring(rgb)));
}

void pickColor(HWND dlg, bool skin) {
    static COLORREF custom[16]{};
    auto current = skin ? view::skin_color() : view::equipped(selectedSlot(dlg)).color;
    CHOOSECOLORW choose{};
    choose.lStructSize = sizeof(choose);
    choose.hwndOwner = dlg;
    choose.rgbResult = current == CLR_INVALID ? (skin ? tones[1] : colors[3]) : current;
    choose.lpCustColors = custom;
    choose.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&choose)) changeColor(dlg, skin, choose.rgbResult);
}

void populateSlots(HWND dlg, Slot active) {
    SendDlgItemMessageW(dlg, IDC_PARTS, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < std::size(slots); ++i) {
        auto id = view::equipped(static_cast<Slot>(i)).fileId;
        std::wstring label = slots[i];
        if (id) label += L"   " + std::to_wstring(id);
        SendDlgItemMessageW(dlg, IDC_PARTS, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendDlgItemMessageW(dlg, IDC_PARTS, LB_SETCURSEL, int(active), 0);
}

void bones(HWND dlg, int control, const wchar_t* automatic, const std::vector<std::string>& names,
           const std::string& selected) {
    HWND combo = GetDlgItem(dlg, control);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(automatic));
    int index = 0;
    for (const auto& name : names) {
        const auto value = core::from_ascii(name);
        int i = int(SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value.c_str())));
        if (name == selected) index = i;
    }
    SendMessageW(combo, CB_SETCURSEL, index, 0);
}

std::string selectedBone(HWND dlg, int id, const std::vector<std::string>& names) {
    int i = int(SendDlgItemMessageW(dlg, id, CB_GETCURSEL, 0, 0));
    return i > 0 && i <= int(names.size()) ? names[i - 1] : std::string{};
}

void number(HWND dlg, int control, uint32_t value) {
    if (value) SetDlgItemInt(dlg, control, value, FALSE);
    else SetDlgItemTextW(dlg, control, L"");
}

void addModel(HWND dlg, uint32_t fileId, const std::wstring& name = {}) {
    const auto label = std::to_wstring(fileId) + L"    " + name;
    HWND combo = GetDlgItem(dlg, IDC_VARIANT);
    auto i = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    SendMessageW(combo, CB_SETITEMDATA, i, fileId);
    if (!i) SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

CharacterLookup lookupInput(HWND dlg) {
    wchar_t text[128]{};
    GetDlgItemTextW(dlg, IDC_ASSET_ID, text, int(std::size(text)));
    return characterLookup(text);
}

void showWardrobe(HWND dlg) {
    const auto slot = selectedSlot(dlg);
    int race = view::character_race();
    const auto entries = view::wardrobe(race, slot);
    auto current = view::equipped(slot).fileId;
    number(dlg, IDC_ASSET_ID, current);
    HWND list = GetDlgItem(dlg, IDC_VARIANT);
    SendMessageW(list, CB_RESETCONTENT, 0, 0);
    for (const auto& entry : entries) {
        addModel(dlg, entry.fileId, core::from_ascii(entry.name));
        if (entry.fileId == current)
            SendMessageW(list, CB_SETCURSEL, SendMessageW(list, CB_GETCOUNT, 0, 0)-1, 0);
    }
    status(dlg, entries.empty() ? L"Choose a model or paste a skin chat link and click Find."
                                : L"Select a skin or use < and > to preview. Drag the character to rotate.");
}

void selectSlot(HWND dlg) {
    const auto slot = selectedSlot(dlg);
    const auto item = view::equipped(slot);
    SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, 0, 0);
    number(dlg, IDC_ASSET_ID, item.fileId);
    number(dlg, IDC_ATLAS, item.baseAtlas);
    number(dlg, IDC_NORMAL, item.normalAtlas);
    SendDlgItemMessageW(dlg, IDC_VARIANT, CB_RESETCONTENT, 0, 0);
    if (item.fileId) addModel(dlg, item.fileId);
    bool rigid = slot == Slot::MainHand || slot == Slot::OffHand || slot == Slot::Shield || slot == Slot::Back;
    bones(dlg, IDC_SOCKET, rigid ? L"Automatic socket" : L"Fit to shared skeleton",
          view::bone_names(), item.socket);
    bones(dlg, IDC_GRIP, L"Automatic grip or model origin", view::equipment_bone_names(slot), item.grip);
    EnableWindow(GetDlgItem(dlg, IDC_UNEQUIP), item.fileId != 0);
    updateColors(dlg);
    status(dlg, rigid ? L"Paste a skin chat link or enter a model file ID and click Find."
                      : L"Choose a skin for this rig. Atlas fields supply textures for models with empty slots.");
    if (!rigid && slot != Slot::Outfit && view::character_race() >= 0) {
        SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, 4, 0);
        showWardrobe(dlg);
    }
}

bool findModels(HWND dlg, bool completed = false) {
    HWND variant = GetDlgItem(dlg, IDC_VARIANT);
    SendMessageW(variant, CB_RESETCONTENT, 0, 0);
    const auto input = lookupInput(dlg);
    const auto id = input.id;
    if (input.skinLink) SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, 1, 0);
    const auto source = SendDlgItemMessageW(dlg, IDC_SOURCE, CB_GETCURSEL, 0, 0);
    if (source == 4) {
        showWardrobe(dlg);
        return SendMessageW(variant, CB_GETCOUNT, 0, 0) > 0;
    }
    if (!id || source < 0 || size_t(source) >= std::size(types)) {
        status(dlg, L"Enter a positive ID or a skin chat link such as [&CmgqAAA=].");
        return false;
    }
    if (source == 0) {
        addModel(dlg, id);
    } else {
        if (completed && !cmap::built()) {
            status(dlg, L"The archive's content map could not be built.");
            return false;
        }
        if (!ensure_content_map(dlg, GetDlgItem(dlg, IDC_CHARACTER_STATUS))) return false;
        std::vector<uint32_t> seen;
        auto files = cmap::resolve_all(types[source], id);
        if (types[source] == cmap::CONTENT_TYPE_ITEM) {
            auto it = g_app->api.item_models.find(id);
            if (it != g_app->api.item_models.end()) files.insert(files.end(), it->second.begin(), it->second.end());
        }
        for (auto file : files) {
            const auto base = get_by_base_id(g_app->data_gw2, file);
            if (!base || db::lookup(base).container != "MODL") continue;
            auto model = view::wardrobe_variant(file);
            if (std::find(seen.begin(), seen.end(), model) != seen.end()) continue;
            seen.push_back(model);
            addModel(dlg, model, source == 1 ? L"Skin " + std::to_wstring(id) : L"");
        }
    }
    int count = int(SendMessageW(variant, CB_GETCOUNT, 0, 0));
    if (!count) status(dlg, L"No model found for that ID. Try a model file ID directly.");
    else if (count > 1) status(dlg, L"Multiple model files found. Choose a variant to preview.");
    else status(dlg, L"Model selected. Apply to preview.");
    return count > 0;
}

void apply(HWND dlg) {
    HWND variant = GetDlgItem(dlg, IDC_VARIANT);
    if (SendMessageW(variant, CB_GETCURSEL, 0, 0) == CB_ERR && !findModels(dlg)) return;
    const auto slot = selectedSlot(dlg);
    auto index = SendMessageW(variant, CB_GETCURSEL, 0, 0);
    view::Equipment item;
    item.fileId = uint32_t(SendMessageW(variant, CB_GETITEMDATA, index, 0));
    item.color = view::equipped(slot).color;
    item.socket = selectedBone(dlg, IDC_SOCKET, view::bone_names());
    if (item.fileId == view::equipped(slot).fileId)
        item.grip = selectedBone(dlg, IDC_GRIP, view::equipment_bone_names(slot));
    item.baseAtlas = GetDlgItemInt(dlg, IDC_ATLAS, nullptr, FALSE);
    item.normalAtlas = GetDlgItemInt(dlg, IDC_NORMAL, nullptr, FALSE);
    std::string error;
    auto old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    bool ok = view::equip(g_app->data_gw2, slot, item, error);
    SetCursor(old);
    if (ok) {
        populateSlots(dlg, slot);
        bones(dlg, IDC_GRIP, L"Automatic grip or model origin", view::equipment_bone_names(slot), item.grip);
        EnableWindow(GetDlgItem(dlg, IDC_UNEQUIP), TRUE);
        if (SendDlgItemMessageW(dlg, IDC_SOURCE, CB_GETCURSEL, 0, 0) == 4)
            number(dlg, IDC_ASSET_ID, item.fileId);
        updateColors(dlg);
        refresh();
    }
    status(dlg, core::from_ascii(ok ? view::last_status() : error));
}

// A standalone skeleton has no base meshes to hide. Collapse the empty
// controls so the swatches and Done stay within reach on smaller displays.
void layoutBaseControls(HWND dlg, bool show) {
    HWND group = GetDlgItem(dlg, IDC_BASE_GROUP);
    const bool visible = (GetWindowLongPtrW(group, GWL_STYLE) & WS_VISIBLE) != 0;
    if (visible == show) return;
    for (int id : {IDC_BASE_GROUP, IDC_BODY, IDC_HIDE_INFO, IDC_RESTORE, IDC_FLIP})
        ShowWindow(GetDlgItem(dlg, id), show ? SW_SHOW : SW_HIDE);
    RECT gap{0, 0, 0, 57};
    MapDialogRect(dlg, &gap);
    int dy = show ? gap.bottom : -gap.bottom;
    RECT r{};
    for (int id : {IDC_CHARACTER_STATUS, IDCANCEL}) {
        HWND item = GetDlgItem(dlg, id);
        GetWindowRect(item, &r);
        MapWindowPoints(nullptr, dlg, reinterpret_cast<POINT*>(&r), 2);
        SetWindowPos(item, nullptr, r.left, r.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    GetWindowRect(dlg, &r);
    SetWindowPos(dlg, nullptr, 0, 0, r.right - r.left, r.bottom - r.top + dy, SWP_NOMOVE | SWP_NOZORDER);
}

void updateCharacter(HWND dlg) {
    layoutBaseControls(dlg, view::base_draw_count() > 0);
    SendDlgItemMessageW(dlg, IDC_BODY, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < view::base_draw_count(); ++i) {
        auto label = L"Base mesh " + std::to_wstring(i + 1);
        SendDlgItemMessageW(dlg, IDC_BODY, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        SendDlgItemMessageW(dlg, IDC_BODY, LB_SETSEL, !view::base_draw_visible(i), i);
    }
    HWND clips = GetDlgItem(dlg, IDC_MOTION);
    SendMessageW(clips, CB_RESETCONTENT, 0, 0);
    SendMessageW(clips, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Bind pose"));
    for (int i = 0; i < view::animation_count(); ++i) {
        auto label = std::to_wstring(i + 1) + L"   " + core::from_ascii(view::animation_name(i));
        SendMessageW(clips, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendMessageW(clips, CB_SETCURSEL, view::current_animation() + 1, 0);
    CheckDlgButton(dlg, IDC_PLAY_MOTION, view::is_playing() ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(clips, view::character_race() >= 0 && view::animation_count());
    EnableWindow(GetDlgItem(dlg, IDC_PLAY_MOTION), IsWindowEnabled(clips));
    EnableWindow(GetDlgItem(dlg, IDC_RESTORE), view::base_draw_count() > 0);
    populateSlots(dlg, view::character_race() >= 0 ? Slot::Chest : Slot::MainHand);
    selectSlot(dlg);
    if (!view::has_skeleton()) status(dlg, L"Choose a race and select Build / reset to start.");
}

void standalone(bool on) {
    g_app->character_preview = on;
    SetWindowTextW(g_app->hwnd_mode_gw2bgfx, on ? L"Back to archive" : L"Game 1:1");
}

void buildCharacter(HWND dlg) {
    auto index = SendDlgItemMessageW(dlg, IDC_RACE, CB_GETCURSEL, 0, 0);
    if (index == CB_ERR) return;
    int race = int(SendDlgItemMessageW(dlg, IDC_RACE, CB_GETITEMDATA, index, 0));
    const auto cursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::string error;
    if (race < 0) {
        standalone(false);
        g_app->bgfx_model_loaded = false;
        sync_bgfx_view();
    } else {
        if (view::create_character(g_app->data_gw2, race, error)) {
            standalone(true);
            g_app->bgfx_model_loaded = true;
        }
    }
    SetCursor(cursor);
    updateCharacter(dlg);
    status(dlg, core::from_ascii(error.empty() ? view::last_status() : error));
    relayout();
    refresh();
}

void resolvePreview(HWND dlg, bool completed = false) {
    if (findModels(dlg, completed) &&
        SendDlgItemMessageW(dlg, IDC_VARIANT, CB_GETCOUNT, 0, 0) == 1) apply(dlg);
}

INT_PTR CALLBACK characterProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INITDIALOG: {
        SendDlgItemMessageW(dlg, IDC_ASSET_ID, EM_SETLIMITTEXT, 127, 0);
        for (auto name : {L"Model file", L"Skin", L"Outfit", L"Item", L"Wardrobe"})
            SendDlgItemMessageW(dlg, IDC_SOURCE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        auto addRace = [&](int race, const wchar_t* name) {
            auto i = SendDlgItemMessageW(dlg, IDC_RACE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            SendDlgItemMessageW(dlg, IDC_RACE, CB_SETITEMDATA, i, race);
            if (view::character_race() == race) SendDlgItemMessageW(dlg, IDC_RACE, CB_SETCURSEL, i, 0);
        };
        if (g_app->has_loaded_entry && g_app->current_entry.kind == PreviewKind::Model &&
            g_app->current_mft_index < g_app->data_gw2.mft_data_list.size())
            addRace(-1, L"Selected archive model");
        const auto names = view::character_races(g_app->data_gw2);
        for (int i = 0; i < int(names.size()); ++i) addRace(i, names[i].c_str());
        updateCharacter(dlg);
        if (names.empty())
            status(dlg, L"No compatible cmpc file. Open a rigged MODL to equip individual files.");
        return TRUE;
    }
    case WM_DRAWITEM: {
        const auto& button = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        bool skin;
        COLORREF color;
        if (!swatch(int(button.CtlID), skin, color)) return FALSE;
        const auto active = skin ? view::skin_color() : view::equipped(selectedSlot(dlg)).color;
        RECT r = button.rcItem;
        FillRect(button.hDC, &r, GetSysColorBrush(COLOR_BTNFACE));
        if (button.itemState & ODS_DISABLED) color = GetSysColor(COLOR_3DLIGHT);
        if (active == color || (button.itemState & ODS_SELECTED))
            FrameRect(button.hDC, &r, GetSysColorBrush(COLOR_BTNTEXT));
        InflateRect(&r, -2, -2);
        auto brush = CreateSolidBrush(color);
        FillRect(button.hDC, &r, brush);
        DeleteObject(brush);
        if (button.itemState & ODS_FOCUS) DrawFocusRect(button.hDC, &r);
        return TRUE;
    }
    case WM_APP_CMAP_DONE:
        resolvePreview(dlg, true);
        return TRUE;
    case WM_COMMAND: {
        bool skin;
        COLORREF color;
        if (swatch(LOWORD(wp), skin, color)) {
            changeColor(dlg, skin, color);
            return TRUE;
        }
        switch (LOWORD(wp)) {
        case IDC_PARTS:
            if (HIWORD(wp) == LBN_SELCHANGE) selectSlot(dlg);
            break;
        case IDC_SOURCE:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                SendDlgItemMessageW(dlg, IDC_VARIANT, CB_RESETCONTENT, 0, 0);
                if (SendDlgItemMessageW(dlg, IDC_SOURCE, CB_GETCURSEL, 0, 0) == 4)
                    showWardrobe(dlg);
                else {
                    number(dlg, IDC_ASSET_ID, 0);
                }
            }
            break;
        case IDC_ASSET_ID:
            if (HIWORD(wp) == EN_CHANGE) {
                auto input = lookupInput(dlg);
                if (input.skinLink) {
                    SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, 1, 0);
                    status(dlg, L"Skin " + std::to_wstring(input.id) + L". Click Find to preview.");
                } else if (SendDlgItemMessageW(dlg, IDC_SOURCE, CB_GETCURSEL, 0, 0) == 4) {
                    // Wardrobe navigation writes the equipped file ID here.
                    // Only manual changes should leave wardrobe browsing.
                    if (input.id == view::equipped(selectedSlot(dlg)).fileId &&
                        (input.id || !GetWindowTextLengthW(GetDlgItem(dlg, IDC_ASSET_ID)))) break;
                    SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, 0, 0);
                }
                SendDlgItemMessageW(dlg, IDC_VARIANT, CB_RESETCONTENT, 0, 0);
            }
            break;
        case IDC_RACE:
            if (HIWORD(wp) == CBN_SELCHANGE)
                status(dlg, L"Build / reset replaces the character and its colors with the selected rig.");
            break;
        case IDC_VARIANT:
            if (HIWORD(wp) == CBN_SELENDOK) apply(dlg);
            break;
        case IDC_PREV_SKIN:
        case IDC_NEXT_SKIN: {
            auto list = GetDlgItem(dlg, IDC_VARIANT);
            int count = int(SendMessageW(list, CB_GETCOUNT, 0, 0));
            if (count <= 0) { resolvePreview(dlg); break; }
            int i = int(SendMessageW(list, CB_GETCURSEL, 0, 0));
            int step = LOWORD(wp) == IDC_PREV_SKIN ? -1 : 1;
            SendMessageW(list, CB_SETCURSEL, (i + count + step) % count, 0);
            apply(dlg);
            break;
        }
        case IDC_PIECE_COLOR: pickColor(dlg, false); break;
        case IDC_SKIN_COLOR: pickColor(dlg, true); break;
        case IDC_RESET_PIECE: changeColor(dlg, false, CLR_INVALID); break;
        case IDC_RESET_SKIN: changeColor(dlg, true, CLR_INVALID); break;
        case IDC_BUILD: buildCharacter(dlg); break;
        case IDC_MOTION:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                view::set_animation(int(SendDlgItemMessageW(dlg, IDC_MOTION, CB_GETCURSEL, 0, 0)) - 1);
                refresh();
            }
            break;
        case IDC_PLAY_MOTION:
            if (view::current_animation() < 0) {
                for (int i = 0; i < view::animation_count(); ++i) {
                    if (view::animation_duration(i) <= 0.05f) continue;
                    view::set_animation(i);
                    SendDlgItemMessageW(dlg, IDC_MOTION, CB_SETCURSEL, i + 1, 0);
                    break;
                }
            }
            view::set_playing(IsDlgButtonChecked(dlg, IDC_PLAY_MOTION) == BST_CHECKED);
            refresh();
            break;
        case IDC_RESOLVE: resolvePreview(dlg); break;
        case IDC_EQUIP: apply(dlg); break;
        case IDC_UNEQUIP: {
            auto slot = selectedSlot(dlg);
            view::unequip(slot);
            populateSlots(dlg, slot);
            selectSlot(dlg);
            refresh();
            break;
        }
        case IDC_RESTORE:
            SendDlgItemMessageW(dlg, IDC_BODY, LB_SETSEL, FALSE, -1);
            [[fallthrough]];
        case IDC_BODY:
            for (int i = 0; i < view::base_draw_count(); ++i)
                view::set_base_draw_visible(i, SendDlgItemMessageW(dlg, IDC_BODY, LB_GETSEL, i, 0) == 0);
            refresh();
            break;
        case IDC_FLIP: {
            float t[3];
            view::rotation_trim(t);
            view::set_rotation_trim(t[0] == 0 ? 180.0f : 0.0f, t[1], t[2]);
            refresh();
            break;
        }
        case IDCANCEL: DestroyWindow(dlg); break;
        default: return FALSE;
        }
        return TRUE;
    }
    case WM_CLOSE: DestroyWindow(dlg); return TRUE;
    case WM_DESTROY:
        if (g_app) g_app->character_dialog = nullptr;
        return TRUE;
    }
    return FALSE;
}
} // namespace

void close_character_dialog() {
    if (!g_app) return;
    if (g_app->character_dialog) DestroyWindow(g_app->character_dialog);
    if (g_app->character_preview) {
        standalone(false);
        view::clear_model();
        g_app->bgfx_model_loaded = false;
        g_app->bgfx_view_active = false;
        SendMessageW(g_app->hwnd_mode_gw2bgfx, BM_SETCHECK, BST_UNCHECKED, 0);
        update_fly_timer();
    }
}

void open_character_dialog(bool startNew) {
    if (!g_app || !g_app->hwnd_model_bgfx) return;
    if (!g_app->dat_loaded) do_open_file(g_app->hwnd_main);
    if (!g_app->dat_loaded) return;
    TabCtrl_SetCurSel(g_app->hwnd_tab, int(MiddleTab::Preview));
    if (g_app->character_dialog) {
        relayout();
        SetForegroundWindow(g_app->character_dialog);
        return;
    }
    if (!view::initialize(g_app->hwnd_model_bgfx)) {
        MessageBoxW(g_app->hwnd_main, core::from_ascii(view::last_status()).c_str(),
                    L"Character Creation", MB_ICONERROR);
        return;
    }
    if (startNew && !g_app->character_preview) {
        auto cursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        const auto races = view::character_races(g_app->data_gw2);
        auto human = std::find(races.begin(), races.end(), L"HumanFemale");
        int race = human == races.end() ? 0 : int(human - races.begin());
        std::string error;
        bool ok = !races.empty() && view::create_character(g_app->data_gw2, race, error);
        SetCursor(cursor);
        if (!ok) {
            if (error.empty()) error = "Could not load character data. Open a compatible Gw2.dat.";
            g_app->bgfx_model_loaded = false;
            relayout();
            MessageBoxW(g_app->hwnd_main, core::from_ascii(error).c_str(), L"Character Creation", MB_ICONWARNING);
            return;
        }
        // An outstanding asynchronous archive read must not close the new
        // editor when its completion arrives. Allow re-selecting that row.
        if (!g_app->has_loaded_entry) {
            ++g_app->request_generation;
            g_app->current_mft_index = UINT32_MAX;
            show_loading(false, 0);
        }
        standalone(true);
        g_app->bgfx_model_loaded = true;
    }
    g_app->bgfx_view_active = true;
    update_fly_timer();
    SendMessageW(g_app->hwnd_mode_gw2bgfx, BM_SETCHECK, BST_CHECKED, 0);
    relayout();
    sync_bgfx_view();
    g_app->character_dialog = CreateDialogParamW(g_hinstance, MAKEINTRESOURCEW(IDD_CHARACTER),
                                                 g_app->hwnd_main, characterProc, 0);
    if (auto dlg = g_app->character_dialog) {
        // Put the editor alongside the character instead of covering the viewport.
        RECT box{}, pane{};
        GetWindowRect(dlg, &box);
        GetWindowRect(g_app->hwnd_model_bgfx, &pane);
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(g_app->hwnd_main, MONITOR_DEFAULTTONEAREST), &monitor)) {
            const auto& area = monitor.rcWork;
            auto width = box.right - box.left;
            auto height = box.bottom - box.top;
            auto x = pane.left - width - 6;
            if (x < area.left && pane.right + width + 6 <= area.right) x = pane.right + 6;
            x = std::clamp(x, area.left, std::max(area.left, area.right - width));
            auto y = std::clamp(pane.top, area.top, std::max(area.top, area.bottom - height));
            SetWindowPos(dlg, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        }
        ShowWindow(dlg, SW_SHOW);
    } else MessageBoxW(g_app->hwnd_main, L"Could not load the character dialog.", L"Character", MB_ICONERROR);
}

} // namespace castlemist::ui

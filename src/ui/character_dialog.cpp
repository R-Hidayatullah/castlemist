/// Modeless character and equipment editor for the archive's bgfx surface.
#include "detail/app_state.h"
#include "detail/character_ids.h"
#include "detail/character_lookup.h"
#include "detail/emotes.h"
#include "detail/explorer.h"
#include "detail/hero_art.h"
#include "detail/hero_texture.h"

#include <windowsx.h>
#include "detail/wardrobe.h"
#include "detail/character_import.h"
#include <filesystem>
#include <fstream>
#include <future>
#include <random>

#include "castlemist/core/text.h"
#include "castlemist/extract/explorer.h"
#include "castlemist/extract/composite.h"
#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <commdlg.h>
#include <cwchar>
#include <deque>
#include <dxgiformat.h>

namespace castlemist::ui {
namespace {
namespace view = castlemist::gw2bgfxview;
using view::Slot;
namespace hs = hero_surface;

constexpr const wchar_t* slots[] = {
    L"Main hand", L"Off hand", L"Shield", L"Back", L"Head", L"Hair", L"Face",
    L"Shoulders", L"Chest", L"Gloves", L"Legs", L"Boots", L"Outfit", L"Ears / horns"
};
static_assert(std::size(slots) == size_t(Slot::Count));
static_assert(std::size(hs::defaultSlotArt) == size_t(Slot::Count));
static_assert(std::size(hs::slotRects) == size_t(Slot::Count));
// The dialog resource positions controls by these CastleMist enum ordinals.
static_assert(unsigned(Slot::MainHand) == 0 && unsigned(Slot::OffHand) == 1 &&
              unsigned(Slot::Shield) == 2 && unsigned(Slot::Back) == 3 &&
              unsigned(Slot::Head) == 4 && unsigned(Slot::Hair) == 5 &&
              unsigned(Slot::Face) == 6 && unsigned(Slot::Shoulders) == 7 &&
              unsigned(Slot::Chest) == 8 && unsigned(Slot::Gloves) == 9 &&
              unsigned(Slot::Legs) == 10 && unsigned(Slot::Boots) == 11 &&
              unsigned(Slot::Outfit) == 12 && unsigned(Slot::Ears) == 13 &&
              unsigned(Slot::Count) == 14);
constexpr uint32_t types[] = {0, cmap::CONTENT_TYPE_SKIN, cmap::CONTENT_TYPE_OUTFIT, cmap::CONTENT_TYPE_ITEM};
constexpr int wardrobeSource = 4;

struct Editor {
    std::optional<extract::ExplorerData> explorer;
    std::vector<WardrobeChoice> wardrobe, results;
    std::vector<const WardrobeChoice*> visible;
    std::array<WardrobeChoice, size_t(Slot::Count)> worn{};
    Slot selected = Slot::MainHand;
    // Art choices are cosmetic and never used to resolve equipment models.
    std::array<uint32_t, size_t(Slot::Count)> slotArt{};
    HWND hero = nullptr, heroSearch = nullptr;
    int heroScroll = 0, heroHoverX = -1, heroHoverY = -1, heroPressed = -1;
    bool heroSync = false, heroBackgroundOk = false, heroEquipmentBrowse = false;
    int heroWheel = 0;
    LONG_PTR heroModelExStyle = 0;
    uint32_t heroPage = hs::pageArt;
    std::unique_ptr<hs::Surface> heroBackground;
    std::unordered_map<uint32_t, hs::Texture> heroChrome, heroIcons;
    std::deque<uint32_t> heroChromeOrder, heroIconOrder;
    HFONT heroFont = nullptr;
    std::unordered_map<uint32_t, hero_art::Image> heroImages;
    // Keep decoded, small icons only for the lifetime of this editor.
    std::unordered_map<uint32_t, std::vector<uint32_t>> icons;
    extract::DyeColors defaults = extract::original_colors;
    bool changing = false;
    bool mount = false;
};

Editor& editor(HWND dlg) {
    return *reinterpret_cast<Editor*>(GetWindowLongPtrW(dlg, DWLP_USER));
}

Slot selectedSlot(HWND dlg) {
    if (editor(dlg).mount) return Slot::Count;
    return editor(dlg).selected;
}

int channel(HWND dlg) {
    int index = int(SendDlgItemMessageW(dlg, IDC_DYE_CHANNEL, CB_GETCURSEL, 0, 0));
    return index > 0 ? int(SendDlgItemMessageW(dlg, IDC_DYE_CHANNEL, CB_GETITEMDATA, index, 0)) : 0;
}

void channels(HWND dlg) {
    auto& state = editor(dlg);
    const bool mount = state.mount;
    const auto slot = selectedSlot(dlg);
    const auto race = view::character_race();
    const auto* worn = mount ? nullptr : &state.worn[int(slot)];
    const auto base = mount ? g_app->current_mft_index+1 : get_by_base_id(g_app->data_gw2, worn->file);
    std::wstring rig;
    if (race >= 0) {
        auto catalog = extract::composite::catalog(g_app->data_gw2);
        if (race < int(catalog->races.size())) rig = catalog->races[race].name;
    }
    auto dyes = db::default_dyes(base, rig, worn ? worn->skin : 0,
                                  mount ? db::DyeIds{} : view::equipped(slot).apiDyes);
    state.defaults = extract::original_colors;
    unsigned mask = mount ? 0 : view::dye_mask(slot);
    for (unsigned i = 0; i < dyes.size(); ++i) {
        if (!dyes[i]) continue;
        if (mount) mask |= 1u << i;
        // Show the material's reference shade, before scene lighting.
        constexpr uint8_t baseRgb[] = {128, 26, 26};
        uint8_t rgb[3]{};
        extract::DyeTransform(*dyes[i]).blend(baseRgb, rgb, 255);
        state.defaults[i] = RGB(rgb[0], rgb[1], rgb[2]);
    }
    if (mount && !mask) mask = 15; // older imports have no mount palettes
    HWND list = GetDlgItem(dlg, IDC_DYE_CHANNEL);
    SendMessageW(list, CB_RESETCONTENT, 0, 0);
    SendMessageW(list, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(mount ? L"All channels" : L"Whole piece"));
    for (int i = 0; i < 4; ++i) {
        if (!(mask & (1u << i))) continue;
        auto label = L"Channel " + std::to_wstring(i+1);
        auto n = SendMessageW(list, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        SendMessageW(list, CB_SETITEMDATA, n, i+1);
    }
    SendMessageW(list, CB_SETCURSEL, 0, 0);
    EnableWindow(list, mask != 0);
}

void drawChannel(HWND dlg, const DRAWITEMSTRUCT& item) {
    bool selected = item.itemState & ODS_SELECTED;
    auto box = item.rcItem;
    FillRect(item.hDC, &box, g_theme_is_dark ? theme_brush(selected ? kColHover : kColPanel) : GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    if (item.itemID == UINT(-1)) return;
    const auto& state = editor(dlg);
    int ch = int(item.itemData);
    auto piece = view::equipped(selectedSlot(dlg));
    auto colors = state.mount ? view::mount_colors() : piece.dyes;
    const int size = std::max(4L, box.bottom - box.top - 6);
    box.left += 3;
    auto chip = [&](COLORREF color) {
        if (color == CLR_INVALID) return;
        RECT r{box.left, box.top+3, box.left+size, box.top+3+size};
        auto brush = CreateSolidBrush(color);
        FillRect(item.hDC, &r, brush);
        DeleteObject(brush);
        FrameRect(item.hDC, &r, GetSysColorBrush(COLOR_3DSHADOW));
        box.left += size+4;
    };
    if (ch > 0 && ch <= 4)
        chip(colors[ch-1] == CLR_INVALID ? state.defaults[ch-1] : colors[ch-1]);
    else if (!state.mount) chip(piece.color);
    const int saved = SaveDC(item.hDC);
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, g_theme_is_dark ? kColText : GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
    wchar_t label[48]{};
    SendMessageW(item.hwndItem, CB_GETLBTEXT, item.itemID, reinterpret_cast<LPARAM>(label));
    DrawTextW(item.hDC, label, -1, &box, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    if (item.itemState & ODS_FOCUS) DrawFocusRect(item.hDC, &item.rcItem);
    RestoreDC(item.hDC, saved);
}

COLORREF activeColor(HWND dlg, bool skin) {
    if (skin) return view::skin_color();
    int ch = channel(dlg);
    if (editor(dlg).mount) {
        auto colors = view::mount_colors();
        if (ch) return colors[ch-1];
        return std::all_of(colors.begin(), colors.end(), [&](auto v) { return v == colors[0]; })
            ? colors[0] : CLR_INVALID;
    }
    auto item = view::equipped(selectedSlot(dlg));
    return ch ? item.dyes[ch-1] : item.color;
}

void invalidateHero(HWND dlg, bool syncSearch = false) {
    auto& s = editor(dlg);
    if (!s.hero) return;
    if (syncSearch && s.heroSearch) {
        wchar_t a[128]{}, b[128]{};
        GetDlgItemTextW(dlg, IDC_ASSET_ID, a, 128);
        GetWindowTextW(s.heroSearch, b, 128);
        if (std::wcscmp(a,b)) {
            s.heroSync = true;
            SetWindowTextW(s.heroSearch, a);
            s.heroSync = false;
        }
    }
    InvalidateRect(s.hero, nullptr, FALSE);
}

void status(HWND dlg, const std::wstring& text) {
    SetDlgItemTextW(dlg, IDC_CHARACTER_STATUS, text.c_str());
    invalidateHero(dlg, true);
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
    const bool mount = editor(dlg).mount;
    if (!mount && (slot < Slot::MainHand || slot >= Slot::Count)) return;
    const auto title = std::wstring(mount ? L"Mount" : slots[int(slot)]) + L" colors";
    SetDlgItemTextW(dlg, IDC_PIECE_LABEL, title.c_str());
    const bool piece = mount || view::can_color(slot);
    const bool skin = view::character_race() >= 0;
    EnableWindow(GetDlgItem(dlg, IDC_PIECE_COLOR), piece);
    EnableWindow(GetDlgItem(dlg, IDC_SKIN_COLOR), skin);
    auto dyes = mount ? view::mount_colors() : view::equipped(slot).dyes;
    bool changed = activeColor(dlg, false) != CLR_INVALID || (!channel(dlg) && dyes != extract::original_colors);
    EnableWindow(GetDlgItem(dlg, IDC_RESET_PIECE), piece && changed);
    InvalidateRect(GetDlgItem(dlg, IDC_DYE_CHANNEL), nullptr, TRUE);
    EnableWindow(GetDlgItem(dlg, IDC_RESET_SKIN), skin && view::skin_color() != CLR_INVALID);
    for (int row : {IDC_PIECE_SWATCH, IDC_SKIN_SWATCH}) {
        if (mount && row == IDC_SKIN_SWATCH) continue;
        for (int i = 0; i < int(std::size(colors)); ++i) {
            HWND button = GetDlgItem(dlg, row + i);
            EnableWindow(button, row == IDC_PIECE_SWATCH ? piece : skin);
            InvalidateRect(button, nullptr, TRUE);
        }
    }
}

void changeColor(HWND dlg, bool skin, COLORREF value) {
    const auto slot = selectedSlot(dlg);
    const int ch = channel(dlg);
    if (skin) {
        view::set_skin_color(value);
    } else if (editor(dlg).mount) {
        auto dyes = view::mount_colors();
        if (ch) dyes[ch-1] = value;
        else dyes.fill(value);
        view::set_mount_colors(dyes);
    } else {
        auto item = view::equipped(slot);
        if (!view::can_color(slot)) return;
        if (ch) {
            item.color = CLR_INVALID;
            item.dyes[ch-1] = value;
        } else {
            item.color = value;
            item.dyes = extract::original_colors;
        }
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
    std::wstring target = skin ? L"Skin tone" : editor(dlg).mount ? L"Mount" : slots[int(slot)];
    if (ch && !skin) target += L" channel " + std::to_wstring(ch);
    status(dlg, target + (value == CLR_INVALID ? L" restored to default." : L" preview " + std::wstring(rgb)));
}

void pickColor(HWND dlg, bool skin) {
    static COLORREF custom[16]{};
    auto current = activeColor(dlg, skin);
    if (!skin && current == CLR_INVALID && channel(dlg)) current = editor(dlg).defaults[channel(dlg)-1];
    CHOOSECOLORW choose{};
    choose.lStructSize = sizeof(choose);
    choose.hwndOwner = dlg;
    choose.rgbResult = current == CLR_INVALID ? (skin ? tones[1] : colors[3]) : current;
    choose.lpCustColors = custom;
    choose.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&choose)) changeColor(dlg, skin, choose.rgbResult);
}

// The API's icon role points at a texture in this same archive. Only decode
// visible rows. Keep a fixed-size BGRA thumbnail, never a full archive entry.
const std::vector<uint32_t>& thumbnail(HWND dlg, uint32_t file) {
    auto& cache = editor(dlg).icons;
    if (auto found = cache.find(file); found != cache.end()) return found->second;
    if (cache.size() >= 512) cache.clear();
    auto& pixels = cache[file];
    auto image = hs::load(g_app->data_gw2,file,128);
    if (!image.ready()) return pixels;
    pixels.resize(48*48);
    for (unsigned y=0;y<48;++y) for(unsigned x=0;x<48;++x) {
        auto p=image.rgba.data()+4*(size_t(y*image.h/48)*image.w+x*image.w/48);
        pixels[y*48+x]=hero_art::over(0x242424,p);
    }
    return pixels;
}

// Read the exact file reference from the opened archive, not a neighboring
// mip/alias or a model ID. Missing and unsupported images remain cached as
// empty entries so repaint never repeatedly tries a failing extraction.
const hero_art::Image& heroImage(HWND dlg, uint32_t file) {
    static const hero_art::Image empty;
    if (!file) return empty;
    auto& cache = editor(dlg).heroImages;
    auto [it, inserted] = cache.try_emplace(file);
    auto& result = it->second;
    if (!inserted) return result;
    auto& dat = g_app->data_gw2;
    result.baseId = get_by_base_id(dat, file);
    if (!result.baseId || result.baseId > dat.mft_data_list.size()) return result;
    auto image = hs::load(dat,file,128);
    if (image.ready()) result.rgba = hero_art::normalize(image.rgba,image.w,image.h,image.w*4);
    return result;
}

bool heroSlotControl(unsigned id) {
    return id >= IDC_HERO_SLOT_FIRST && id < IDC_HERO_SLOT_FIRST + unsigned(Slot::Count);
}

void repaintHeroSlots(HWND dlg) {
    for (unsigned i = 0; i < unsigned(Slot::Count); ++i)
        InvalidateRect(GetDlgItem(dlg, IDC_HERO_SLOT_FIRST + i), nullptr, FALSE);
    invalidateHero(dlg);
}

void drawHeroSlot(HWND dlg, const DRAWITEMSTRUCT& button) {
    auto& state = editor(dlg);
    const auto index = button.CtlID - IDC_HERO_SLOT_FIRST;
    const auto& choice = state.worn[index];
    const bool selected = state.selected == static_cast<Slot>(index);
    const int bg = selected ? COLOR_HIGHLIGHT : COLOR_BTNFACE;
    const int fg = selected ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT;
    RECT rect = button.rcItem;
    FillRect(button.hDC, &rect, GetSysColorBrush(bg));
    FrameRect(button.hDC, &rect, GetSysColorBrush(selected ? COLOR_HIGHLIGHTTEXT : COLOR_3DSHADOW));
    const auto& art = heroImage(dlg, state.slotArt[index]);
    const auto& icon = heroImage(dlg, choice.icon);
    const int side = std::max(1L, std::min(rect.bottom - rect.top - 4, rect.right - rect.left - 4));
    RECT imageRect{rect.left + 2, rect.top + 2, rect.left + 2 + side, rect.top + 2 + side};
    const int saved = SaveDC(button.hDC);
    SetBkMode(button.hDC, TRANSPARENT);
    SetTextColor(button.hDC, GetSysColor(fg));
    if (art.ready() || icon.ready()) {
        const auto color = GetSysColor(bg);
        const uint32_t rgb = (uint32_t(GetRValue(color)) << 16) |
                             (uint32_t(GetGValue(color)) << 8) | GetBValue(color);
        auto pixels = hero_art::compose(art, icon, rgb);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = hero_art::side;
        info.bmiHeader.biHeight = -int(hero_art::side);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        StretchDIBits(button.hDC, imageRect.left, imageRect.top, side, side,
                      0, 0, hero_art::side, hero_art::side, pixels.data(),
                      &info, DIB_RGB_COLORS, SRCCOPY);
    } else {
        InflateRect(&imageRect, -1, -1);
        FrameRect(button.hDC, &imageRect, GetSysColorBrush(fg));
        DrawTextW(button.hDC, choice.file ? L"+" : L"-", -1, &imageRect,
                  DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
    rect.left += side + 4;
    rect.right -= 2;
    RECT line = rect;
    line.bottom = (rect.top + rect.bottom) / 2;
    DrawTextW(button.hDC, slots[index], -1, &line,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    line.top = line.bottom;
    line.bottom = rect.bottom;
    if (!selected) SetTextColor(button.hDC, g_theme_is_dark ? kColSubtle : GetSysColor(COLOR_GRAYTEXT));
    DrawTextW(button.hDC, choice.file ? choice.name.c_str() : L"Empty", -1, &line,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (button.itemState & ODS_FOCUS) {
        RECT focus = button.rcItem;
        InflateRect(&focus, -2, -2);
        DrawFocusRect(button.hDC, &focus);
    }
    RestoreDC(button.hDC, saved);
}

void initHeroArt(HWND dlg) {
    HWND combo = GetDlgItem(dlg, IDC_HERO_ART);
    auto add = [&](uint32_t file, const std::wstring& label) {
        auto index = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        if (index >= 0) SendMessageW(combo, CB_SETITEMDATA, index, file);
    };
    add(0, L"None / item icon");
    for (auto file : hero_art::candidates) {
        auto base = get_by_base_id(g_app->data_gw2, file);
        auto label = L"File " + std::to_wstring(file);
        if (base && base <= g_app->data_gw2.mft_data_list.size())
            label += L" / Base " + std::to_wstring(base);
        else label += L" / missing";
        add(file, label);
    }
    RECT width{0, 0, 185, 0};
    MapDialogRect(dlg, &width);
    SendMessageW(combo, CB_SETDROPPEDWIDTH, width.right, 0);
}

void syncHeroArt(HWND dlg) {
    auto& state = editor(dlg);
    const auto file = state.slotArt[size_t(state.selected)];
    HWND combo = GetDlgItem(dlg, IDC_HERO_ART);
    int count = int(SendMessageW(combo, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        if (SendMessageW(combo, CB_GETITEMDATA, i, 0) == file) {
            SendMessageW(combo, CB_SETCURSEL, i, 0);
            return;
        }
    }
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

void changeHeroArt(HWND dlg) {
    auto& state = editor(dlg);
    HWND combo = GetDlgItem(dlg, IDC_HERO_ART);
    auto index = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (index == CB_ERR) return;
    auto data = SendMessageW(combo, CB_GETITEMDATA, index, 0);
    if (data == CB_ERR) return;
    auto file = uint32_t(data);
    state.slotArt[size_t(state.selected)] = file;
    if (!file) status(dlg, L"Slot art cleared. The worn item icon is still shown when available.");
    else {
        const auto& image = heroImage(dlg, file);
        auto label = L"File " + std::to_wstring(file);
        if (image.baseId && image.baseId <= g_app->data_gw2.mft_data_list.size()) {
            label += L" / Base " + std::to_wstring(image.baseId) + L" / MFT " + std::to_wstring(image.baseId - 1);
            label += image.ready() ? L" (candidate art)" : L" (no RGBA preview)";
        } else label += L" (not in archive)";
        status(dlg, label);
    }
    InvalidateRect(GetDlgItem(dlg, IDC_HERO_SLOT_FIRST + unsigned(state.selected)), nullptr, FALSE);
    invalidateHero(dlg);
}

void drawRow(HWND dlg, const DRAWITEMSTRUCT& row) {
    auto& state = editor(dlg);
    bool selected = row.itemState & ODS_SELECTED;
    RECT rect = row.rcItem;
    FillRect(row.hDC, &rect, g_theme_is_dark ? theme_brush(selected ? kColHover : kColPanel) : GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    if (row.itemID >= state.visible.size()) return;
    const auto& choice = *state.visible[row.itemID];
    int side = rect.bottom - rect.top - 4;
    if (choice.icon) {
        const auto& image = thumbnail(dlg, choice.icon);
        if (!image.empty()) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = 48;
            info.bmiHeader.biHeight = -48;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            StretchDIBits(row.hDC, rect.left+2, rect.top+2, side, side, 0, 0, 48, 48, image.data(),
                          &info, DIB_RGB_COLORS, SRCCOPY);
        }
    }
    const int saved = SaveDC(row.hDC);
    SetBkMode(row.hDC, TRANSPARENT);
    SetTextColor(row.hDC, g_theme_is_dark ? kColText : GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
    auto label = [&](const std::wstring& text, RECT box) {
        DrawTextW(row.hDC, text.c_str(), -1, &box, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    };
    rect.left += side+7;
    rect.right -= 3;
    RECT line = rect;
    line.bottom = (rect.top + rect.bottom)/2;
    label(choice.name, line);
    line.top = line.bottom;
    line.bottom = rect.bottom;
    if (!selected) SetTextColor(row.hDC, g_theme_is_dark ? kColSubtle : GetSysColor(COLOR_GRAYTEXT));
    std::wstring detail = slots[int(choice.slot)];
    if (choice.id) {
        detail += choice.type == 66 ? L"   Skin " : choice.type == 51 ? L"   Outfit " : L"   Item ";
        detail += std::to_wstring(choice.id);
    }
    label(detail + L"   File " + std::to_wstring(choice.file), line);
    if (row.itemState & ODS_FOCUS) DrawFocusRect(row.hDC, &row.rcItem);
    RestoreDC(row.hDC, saved);
}

void populateSlots(HWND dlg, Slot active) {
    auto& state = editor(dlg);
    // Trim decoded icon cache as the wardrobe changes; references never escape
    // a single paint. At most 34 candidate assets plus worn icons are needed.
    if (state.heroImages.size() >= 128) state.heroImages.clear();
    state.selected = active;
    for (size_t i = 0; i < std::size(slots); ++i) {
        const auto slot = static_cast<Slot>(i);
        auto equipped = view::equipped(slot);
        auto id = equipped.fileId;
        auto& worn = state.worn[i];
        if (worn.file != id) {
            worn = {slot, id, 0, 0, 0, 0, std::to_wstring(id)};
            if (id) {
                for (auto& choice : state.wardrobe) {
                    if (choice.slot != slot || choice.file != id) continue;
                    if (equipped.skinId && choice.skin != equipped.skinId) continue;
                    worn = choice;
                    if (choice.type == 66) break;
                }
            }
        }
        // Native button text is also the accessible name of the control.
        std::wstring label = slots[i];
        label += id ? L" - " + worn.name : L" - Empty";
        SetDlgItemTextW(dlg, IDC_HERO_SLOT_FIRST + i, label.c_str());
    }
    repaintHeroSlots(dlg);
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

std::wstring query(HWND dlg) {
    wchar_t text[128]{};
    GetDlgItemTextW(dlg, IDC_ASSET_ID, text, int(std::size(text)));
    std::wstring value(text);
    value.erase(0, value.find_first_not_of(L" \t\r\n"));
    value.erase(value.find_last_not_of(L" \t\r\n")+1);
    return value;
}

int source(HWND dlg) {
    return int(SendDlgItemMessageW(dlg, IDC_SOURCE, CB_GETCURSEL, 0, 0));
}

void showAdvanced(HWND dlg, bool on) {
    CheckDlgButton(dlg, IDC_ADVANCED, on ? BST_CHECKED : BST_UNCHECKED);
    for (int id : {IDC_SOCKET_LABEL, IDC_SOCKET, IDC_GRIP_LABEL, IDC_GRIP,
                   IDC_ATLAS_LABEL, IDC_ATLAS, IDC_NORMAL_LABEL, IDC_NORMAL})
        ShowWindow(GetDlgItem(dlg, id), on ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dlg, IDC_VARIANT), on ? SW_HIDE : SW_SHOW);
}

void displayRows(HWND dlg, int selected = -1) {
    auto& rows = editor(dlg).visible;
    HWND list = GetDlgItem(dlg, IDC_VARIANT);
    SendMessageW(list, LB_SETCOUNT, rows.size(), 0);
    SendMessageW(list, LB_SETCURSEL, selected, 0);
    if (selected < 0) SendMessageW(list, LB_SETTOPINDEX, 0, 0);
    InvalidateRect(list, nullptr, TRUE);
    auto count = std::to_wstring(rows.size()) + (rows.size() == 1 ? L" result" : L" results");
    SetDlgItemTextW(dlg, IDC_RESULTS, count.c_str());
    for (int id : {IDC_NEXT_SKIN, IDC_PREV_SKIN}) EnableWindow(GetDlgItem(dlg, id), !rows.empty());
    editor(dlg).heroPressed = -1;
    if (editor(dlg).hero && GetCapture()==editor(dlg).hero) ReleaseCapture();
    editor(dlg).heroScroll = selected >= 0 ? std::clamp(selected / hs::columns, 0, hs::maxScroll(rows.size())) : 0;
    invalidateHero(dlg,true);
}

void showWardrobe(HWND dlg) {
    auto& state = editor(dlg);
    const auto slot = selectedSlot(dlg);
    if (slot < Slot::MainHand || slot >= Slot::Count) return;
    const auto& equipped = state.worn[int(slot)];
    const auto text = query(dlg);
    const bool all = IsDlgButtonChecked(dlg, IDC_ALL_SLOTS) == BST_CHECKED;
    state.visible.clear();
    int selected = -1;
    for (const auto& row : state.wardrobe) {
        if (state.heroEquipmentBrowse && !hs::equipmentSlot(unsigned(row.slot))) continue;
        const bool matchesSlot = state.heroEquipmentBrowse
            ? hs::sameEquipmentSlot(unsigned(row.slot),unsigned(slot)) : row.slot == slot;
        if ((!all && !matchesSlot) || !row.matches(text)) continue;
        if (row.slot == slot && row.file == equipped.file && row.id == equipped.id)
            selected = int(state.visible.size());
        state.visible.push_back(&row);
    }
    if (selected < 0 && state.visible.size() == 1) selected = 0;
    displayRows(dlg, selected);
    if (g_app->api.equipment.empty())
        status(dlg, L"Import a GW2 API dump for skin names, equipment and icons. Model IDs and links still work.");
    else if (state.visible.empty())
        status(dlg, L"No matches. Try All slots, clear the search, or use a model file ID.");
    else
        status(dlg, L"Select a result to preview it. Use Advanced for bones and texture atlases.");
}

void resetSource(HWND dlg, int index) {
    auto& state = editor(dlg);
    state.changing = true;
    SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, index, 0);
    SetDlgItemTextW(dlg, IDC_QUERY_LABEL, index == wardrobeSource ? L"Search by name, ID or skin link" : L"ID or skin chat link");
    EnableWindow(GetDlgItem(dlg, IDC_ALL_SLOTS), index == wardrobeSource);
    SetDlgItemTextW(dlg, IDC_ASSET_ID, L"");
    state.changing = false;
    showAdvanced(dlg, false);
    if (index == wardrobeSource) showWardrobe(dlg);
    else {
        state.visible.clear();
        displayRows(dlg);
        status(dlg, L"Enter an ID or paste a skin link and click Find.");
    }
}

void selectSlot(HWND dlg, bool browse = true) {
    const auto slot = selectedSlot(dlg);
    if (slot < Slot::MainHand || slot >= Slot::Count) return;
    syncHeroArt(dlg);
    const auto item = view::equipped(slot);
    number(dlg, IDC_ATLAS, item.baseAtlas);
    number(dlg, IDC_NORMAL, item.normalAtlas);
    bool rigid = slot == Slot::MainHand || slot == Slot::OffHand || slot == Slot::Shield || slot == Slot::Back;
    bones(dlg, IDC_SOCKET, rigid ? L"Automatic socket" : L"Fit to shared skeleton",
          view::bone_names(), item.socket);
    bones(dlg, IDC_GRIP, L"Automatic grip or model origin", view::equipment_bone_names(slot), item.grip);
    EnableWindow(GetDlgItem(dlg, IDC_UNEQUIP), item.fileId != 0);
    channels(dlg);
    updateColors(dlg);
    if (browse) {
        CheckDlgButton(dlg, IDC_ALL_SLOTS, BST_UNCHECKED);
        resetSource(dlg, wardrobeSource);
    }
}

void syncInfusion(HWND dlg) {
    const auto* infusion = view::find_skin_infusion(view::skin_infusion());
    SendDlgItemMessageW(dlg, IDC_SKIN_INFUSION, CB_SETCURSEL,
                        infusion ? 1 + (infusion - view::skinInfusions) : 0, 0);
    EnableWindow(GetDlgItem(dlg, IDC_SKIN_INFUSION), view::character_race() >= 0);
}

bool findModels(HWND dlg, bool completed = false) {
    auto& state = editor(dlg);
    const auto input = characterLookup(query(dlg));
    const auto id = input.id;
    auto src = source(dlg);
    if (input.skinLink) {
        src = 1;
        SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, src, 0);
        EnableWindow(GetDlgItem(dlg, IDC_ALL_SLOTS), FALSE);
    }
    if (src == wardrobeSource) {
        showWardrobe(dlg);
        if (!id) return !state.visible.empty();
        // An exact file ID can also match a long list of item names.
        // Keep direct ID lookup working without an extra selection.
        if (!state.visible.empty()) {
            const WardrobeChoice* match = nullptr;
            for (auto row : state.visible) {
                const bool same = state.heroEquipmentBrowse
                    ? hs::sameEquipmentSlot(unsigned(row->slot),unsigned(selectedSlot(dlg)))
                    : row->slot == selectedSlot(dlg);
                if (row->file != id || !same) continue;
                match = row;
                if (row->type == cmap::CONTENT_TYPE_SKIN) break;
            }
            if (match) {
                state.visible.assign(1, match);
                displayRows(dlg, 0);
            }
            return true;
        }
        // A numeric model ID need not be listed in the wardrobe.
        src = 0;
    }
    state.visible.clear();
    state.results.clear();
    displayRows(dlg);
    if (!id || src < 0 || size_t(src) >= std::size(types)) {
        status(dlg, L"Enter a positive ID or a skin chat link such as [&CmgqAAA=].");
        return false;
    }
    const auto type = types[src];
    if (type == cmap::CONTENT_TYPE_ITEM && view::find_skin_infusion(id)) {
        if (view::character_race() < 0) {
            status(dlg, L"Build a character first to preview skin infusions.");
            return false;
        }
        view::set_skin_infusion(id);
        syncInfusion(dlg);
        refresh();
        status(dlg, L"Skin infusion preview for item " + std::to_wstring(id) + L".");
        return false; // Applied directly. There is no equipment mesh to select.
    }
    const auto slot = selectedSlot(dlg);
    auto sameSlot = [&](Slot other) {
        return state.heroEquipmentBrowse ? hs::sameEquipmentSlot(unsigned(other),unsigned(slot)) : other==slot;
    };
    auto add = [&](uint32_t file) {
        for (const auto& entry : state.results) if (entry.file == file) return;
        auto key = db::ApiCatalog::key(type, id);
        auto name = g_app->api.names.find(key);
        auto icon = g_app->api.icons.find(key);
        auto skin = type == cmap::CONTENT_TYPE_SKIN ? id : 0;
        state.results.push_back({slot, file, skin, icon == g_app->api.icons.end() ? 0u : icon->second,
                                 type, type ? id : 0, name == g_app->api.names.end() ? L"Model" : name->second});
    };
    if (src == 0) {
        for (const auto& row : state.wardrobe) {
            if (!sameSlot(row.slot) || row.file != id) continue;
            state.results.assign(1, row);
            if (row.type == cmap::CONTENT_TYPE_SKIN) break;
        }
        if (state.results.empty()) add(id);
    } else {
        for (const auto& row : state.wardrobe)
            if (row.type == type && row.id == id && sameSlot(row.slot)) state.results.push_back(row);
        if (state.results.empty()) {
            if (completed && !cmap::built()) {
                status(dlg, L"The archive's content map could not be built.");
                return false;
            }
            if (!ensure_content_map(dlg, GetDlgItem(dlg, IDC_CHARACTER_STATUS))) return false;
            auto files = cmap::resolve_all(type, id);
            if (type == cmap::CONTENT_TYPE_ITEM) {
                auto it = g_app->api.item_models.find(id);
                if (it != g_app->api.item_models.end()) files.insert(files.end(), it->second.begin(), it->second.end());
            }
            for (auto file : files) {
                const auto base = get_by_base_id(g_app->data_gw2, file);
                if (base && db::lookup(base).container == "MODL") add(view::wardrobe_variant(file));
            }
        }
    }
    for (const auto& row : state.results) state.visible.push_back(&row);
    displayRows(dlg, state.visible.empty() ? -1 : 0);
    status(dlg, state.visible.empty() ? L"No model found for that ID. Try a model file ID directly."
                                      : L"Choose a variant to preview.");
    return !state.visible.empty();
}

void apply(HWND dlg) {
    auto& state = editor(dlg);
    auto index = int(SendDlgItemMessageW(dlg, IDC_VARIANT, LB_GETCURSEL, 0, 0));
    if (index < 0 && state.visible.empty() && !findModels(dlg)) return;
    if (index < 0) {
        index = 0;
        SendDlgItemMessageW(dlg, IDC_VARIANT, LB_SETCURSEL, index, 0);
    }
    if (size_t(index) >= state.visible.size()) return;
    const auto& choice = *state.visible[index];
    if (state.heroEquipmentBrowse && !hs::equipmentSlot(unsigned(choice.slot))) {
        status(dlg,L"Appearance and outfits are edited through Editor tools."); return;
    }
    const auto slot = choice.slot;
    const auto current = view::equipped(slot);
    // Switching to another skin starts with its own defaults. Reapplying
    // attachment settings to the same piece keeps all chosen channels.
    view::Equipment item;
    if (current.fileId == choice.file && state.worn[int(slot)].skin == choice.skin) item = current;
    item.fileId = choice.file;
    item.skinId = choice.skin;
    if (selectedSlot(dlg) == slot) {
        item.socket = selectedBone(dlg, IDC_SOCKET, view::bone_names());
        if (item.fileId == current.fileId)
            item.grip = selectedBone(dlg, IDC_GRIP, view::equipment_bone_names(slot));
        item.baseAtlas = GetDlgItemInt(dlg, IDC_ATLAS, nullptr, FALSE);
        item.normalAtlas = GetDlgItemInt(dlg, IDC_NORMAL, nullptr, FALSE);
    }
    std::string error;
    auto old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    bool ok = view::equip(g_app->data_gw2, slot, item, error);
    SetCursor(old);
    if (ok) {
        // Hero has a single offhand slot. Keep the distinct shield socket in
        // the model backend, but only remove the alternative after equip succeeds.
        if (state.heroEquipmentBrowse && slot == Slot::Shield) view::unequip(Slot::OffHand);
        if (state.heroEquipmentBrowse && slot == Slot::OffHand) view::unequip(Slot::Shield);
        state.worn[int(slot)] = choice;
        populateSlots(dlg, slot);
        selectSlot(dlg, false);
        refresh();
    }
    status(dlg, ok ? choice.name + L"   " + core::from_ascii(view::last_status()) : core::from_ascii(error));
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
    for (int id : {IDC_CHARACTER_STATUS, IDC_RANDOMIZE, IDCANCEL}) {
        HWND item = GetDlgItem(dlg, id);
        GetWindowRect(item, &r);
        MapWindowPoints(nullptr, dlg, reinterpret_cast<POINT*>(&r), 2);
        SetWindowPos(item, nullptr, r.left, r.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    GetWindowRect(dlg, &r);
    SetWindowPos(dlg, nullptr, 0, 0, r.right - r.left, r.bottom - r.top + dy, SWP_NOMOVE | SWP_NOZORDER);
}

void updateCharacter(HWND dlg) {
    auto& state = editor(dlg);
    SendDlgItemMessageW(dlg, IDC_CHARACTER_MODE, CB_SETCURSEL, int(view::character_mode()), 0);
    EnableWindow(GetDlgItem(dlg, IDC_CHARACTER_MODE), view::character_race() >= 0);
    syncInfusion(dlg);
    state.visible.clear();
    state.worn = {};
    state.wardrobe = buildWardrobe(g_app->data_gw2, g_app->api,
        *extract::composite::catalog(g_app->data_gw2), view::character_race());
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
    EnableWindow(GetDlgItem(dlg, IDC_EMOTES), IsWindowEnabled(clips));
    EnableWindow(GetDlgItem(dlg, IDC_MOVEMENT), IsWindowEnabled(clips));
    EnableWindow(GetDlgItem(dlg, IDC_RANDOMIZE), view::character_race() >= 0);
    SendMessageW(clips, CB_SETDROPPEDWIDTH, 320, 0);
    EnableWindow(GetDlgItem(dlg, IDC_RESTORE), view::base_draw_count() > 0);
    populateSlots(dlg, view::character_race() >= 0 ? Slot::Chest : Slot::MainHand);
    selectSlot(dlg);
    if (!view::has_skeleton()) status(dlg, L"Choose a race and select Build / reset to start.");
}

void standalone(bool on) {
    g_app->character_preview = on;
    SetWindowTextW(g_app->hwnd_character, L"Character...");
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
    if (editor(dlg).hero && view::character_race() >= 0) view::reset_paper_doll_view();
    status(dlg, core::from_ascii(error.empty() ? view::last_status() : error));
    relayout();
    refresh();
}

void importCharacter(HWND dlg) {
    if (g_app->api.equipment.empty()) {
        status(dlg, L"Open the archive index and use File > Import GW2 API dump first.");
        return;
    }
    wchar_t path[4096]{};
    OPENFILENAMEW file{sizeof(file)};
    file.hwndOwner = dlg;
    file.lpstrFilter = L"GW2 character JSON\0*.json\0\0";
    file.lpstrTitle = L"Load equipped character (replaces this preview)";
    file.lpstrFile = path;
    file.nMaxFile = std::size(path);
    file.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&file)) return;

    CharacterImport character;
    try {
        std::ifstream input(std::filesystem::path(path), std::ios::binary | std::ios::ate);
        if (!input || input.tellg() > 8 * 1024 * 1024) throw std::invalid_argument("File size");
        input.seekg(0);
        character = readCharacter(nlohmann::json::parse(input));
    } catch (const std::exception&) {
        status(dlg, L"Choose one character JSON with race, gender and equipment. See tools/gw2_api.py --character.");
        return;
    }
    auto& dat = g_app->data_gw2;
    auto catalog = extract::composite::catalog(dat);
    const auto rig = std::find_if(catalog->races.begin(), catalog->races.end(),
        [&](const auto& r) { return r.name == character.rig; });
    if (rig == catalog->races.end()) {
        status(dlg, L"No matching character rig in this archive.");
        return;
    }
    const int race = int(rig - catalog->races.begin());
    auto wardrobe = buildWardrobe(dat, g_app->api, *catalog, race);
    const auto& pieces = character.pieces;
    if (std::none_of(pieces.begin(), pieces.end(), [&](const auto& piece) {
            return !matchPiece(piece, g_app->api, wardrobe).empty();
        })) {
        status(dlg, L"No matching land equipment. Check the API dump and the archive index.");
        return;
    }
    auto cursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::string error;
    if (!view::create_character(dat, race, error)) {
        SetCursor(cursor);
        status(dlg, core::from_ascii(error));
        return;
    }
    standalone(true);
    g_app->bgfx_view_active = g_app->bgfx_model_loaded = true;
    auto list = GetDlgItem(dlg, IDC_RACE);
    for (int i = 0; i < SendMessageW(list, CB_GETCOUNT, 0, 0); ++i)
        if (SendMessageW(list, CB_GETITEMDATA, i, 0) == race) SendMessageW(list, CB_SETCURSEL, i, 0);
    // Remove the starter armor so missing slots cannot look like a successful match.
    for (Slot slot : {Slot::Chest, Slot::Legs, Slot::Boots, Slot::Head, Slot::Gloves, Slot::Shoulders})
        view::unequip(slot);
    size_t count = 0;
    std::wstring missing;
    bool missingDyes = false;
    for (const auto& piece : pieces) {
        bool fitted = false;
        for (const auto* row : matchPiece(piece, g_app->api, wardrobe)) {
            view::Equipment item;
            item.fileId = row->file;
            item.skinId = row->skin;
            item.apiDyes = piece.dyes;
            if (!view::equip(dat, row->slot, item, error)) continue;
            const auto dyes = db::default_dyes(get_by_base_id(dat, item.fileId), character.rig,
                                               item.skinId, item.apiDyes);
            for (unsigned i = 0; i < 4; ++i)
                if (item.apiDyes[i] && (!dyes[i] || !(view::dye_mask(row->slot) & (1u << i)))) missingDyes = true;
            fitted = true;
            ++count;
            break;
        }
        if (!fitted) missing += L" " + std::wstring(slots[int(piece.slot)]) +
            L" (" + std::to_wstring(piece.skin ? piece.skin : piece.item) + L")";
    }
    view::set_skin_infusion(character.infusion);
    updateCharacter(dlg);
    if (editor(dlg).hero) view::reset_paper_doll_view();
    SetCursor(cursor);
    relayout();
    refresh();
    std::wstring report = character.rig + L"  " + std::to_wstring(count) + L"/" +
        std::to_wstring(pieces.size()) + L" pieces. Weapon set " + (character.secondSet ? L"B." : L"A.");
    if (!missing.empty()) report += L" Missing" + missing + L".";
    if (missingDyes) report += L" Some dye channels are unavailable.";
    if (character.infusion) report += L" Skin infusion item " + std::to_wstring(character.infusion) + L".";
    status(dlg, report);
}

void resolvePreview(HWND dlg, bool completed = false) {
    showAdvanced(dlg, false);
    if (findModels(dlg, completed) && editor(dlg).visible.size() == 1) apply(dlg);
}

void showEditor(bool mount);
void showHero(HWND dlg);
void resumeHero(HWND dlg);

INT_PTR editorColors(UINT msg, WPARAM wp) {
    if (!g_theme_is_dark) return FALSE;
    if (msg == WM_CTLCOLORDLG) return reinterpret_cast<INT_PTR>(theme_brush(kColBg));
    const bool panel = msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX;
    if (!panel && msg != WM_CTLCOLORSTATIC && msg != WM_CTLCOLORBTN) return FALSE;
    auto dc = reinterpret_cast<HDC>(wp);
    SetTextColor(dc, kColText);
    SetBkColor(dc, panel ? kColPanel : kColBg);
    return reinterpret_cast<INT_PTR>(theme_brush(panel ? kColPanel : kColBg));
}

INT_PTR CALLBACK faceProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (auto brush = editorColors(msg, wp)) return brush;
    using Controls = std::vector<view::FaceControl>;
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        const auto& controls = *reinterpret_cast<Controls*>(lp);
        for (const auto& control : controls) {
            auto name = core::from_ascii(extract::composite::componentName(control.token));
            if (control.bone) name += L"  (bone)";
            SendDlgItemMessageW(dlg, IDC_FACE_TARGET, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        }
        SendDlgItemMessageW(dlg, IDC_FACE_TARGET, LB_SETCURSEL, 0, 0);
        RECT owner{};
        GetWindowRect(GetParent(dlg), &owner);
        SetWindowPos(dlg, nullptr, owner.left, owner.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        CheckDlgButton(dlg, IDC_FACE_CLOSEUP, BST_CHECKED);
        view::frame_face(true);
        refresh_theme(dlg);
    } else if (msg == WM_CLOSE || (msg == WM_COMMAND && (LOWORD(wp) == IDCANCEL || LOWORD(wp) == IDOK))) {
        view::frame_face(false);
        refresh();
        EndDialog(dlg, IDOK);
        return TRUE;
    } else if (msg != WM_HSCROLL && msg != WM_COMMAND) return FALSE;

    auto* controls = reinterpret_cast<Controls*>(GetWindowLongPtrW(dlg, DWLP_USER));
    auto index = SendDlgItemMessageW(dlg, IDC_FACE_TARGET, LB_GETCURSEL, 0, 0);
    if (!controls || size_t(index) >= controls->size()) return FALSE;
    auto& c = (*controls)[index];
    HWND slider = GetDlgItem(dlg, IDC_FACE_WEIGHT);
    if (msg == WM_HSCROLL || (msg == WM_COMMAND && LOWORD(wp) == IDC_FACE_ZERO)) {
        c.value = msg == WM_HSCROLL ? float(SendMessageW(slider, TBM_GETPOS, 0, 0)) / 100.f : 0.f;
        view::set_face_control(c.token, c.bone, c.value);
    } else if (msg == WM_COMMAND && LOWORD(wp) == IDC_FACE_RESET) {
        view::reset_face();
        for (auto& control : *controls) control.value = 0;
    } else if (msg == WM_COMMAND && LOWORD(wp) == IDC_FACE_CLOSEUP) {
        view::frame_face(IsDlgButtonChecked(dlg, IDC_FACE_CLOSEUP) == BST_CHECKED);
    }
    const int value = int(std::lround(c.value*100));
    if (msg != WM_HSCROLL) {
        SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELONG(-100, c.bone ? 100 : 125));
        SendMessageW(slider, TBM_SETPOS, TRUE, value);
    }
    SetDlgItemTextW(dlg, IDC_FACE_VALUE, (std::to_wstring(value) + L"%").c_str());
    refresh();
    return TRUE;
}

#include "detail/movement_dialog.inl"
#include "detail/randomize_character.inl"

INT_PTR CALLBACK characterProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (auto brush = editorColors(msg, wp)) return brush;
    switch (msg) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(dlg, DWLP_USER, reinterpret_cast<LONG_PTR>(new Editor));
        if (GetDlgItem(dlg, IDC_MOUNT_NAME)) {
            editor(dlg).mount = true;
            auto name = g_app->api.labels.find(g_app->current_mft_index + 1);
            SetDlgItemTextW(dlg, IDC_MOUNT_NAME, name == g_app->api.labels.end() ? L"Mount" : name->second.c_str());
            channels(dlg);
            updateColors(dlg);
            status(dlg, L"Choose a dye channel or recolor the whole mount. Reset restores the selected defaults.");
            return TRUE;
        }
        RECT heights{0, 0, 0, 23};
        MapDialogRect(dlg, &heights);
        SendDlgItemMessageW(dlg, IDC_VARIANT, LB_SETITEMHEIGHT, 0, heights.bottom);
        std::copy(std::begin(hs::defaultSlotArt), std::end(hs::defaultSlotArt), editor(dlg).slotArt.begin());
        initHeroArt(dlg);
        for (auto mode : {L"Full", L"Plain", L"Wireframe", L"Shader", L"Game 1:1"})
            SendDlgItemMessageW(dlg, IDC_CHARACTER_MODE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(mode));
        SendDlgItemMessageW(dlg, IDC_SKIN_INFUSION, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"None"));
        for (const auto& infusion : view::skinInfusions)
            SendDlgItemMessageW(dlg, IDC_SKIN_INFUSION, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(infusion.name));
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
        if (button.CtlID == IDC_DYE_CHANNEL) {
            if (GetWindowLongPtrW(dlg, DWLP_USER)) drawChannel(dlg, button);
            return TRUE;
        }
        if (heroSlotControl(button.CtlID)) {
            if (GetWindowLongPtrW(dlg, DWLP_USER)) drawHeroSlot(dlg, button);
            return TRUE;
        }
        if (button.CtlID == IDC_VARIANT) {
            if (GetWindowLongPtrW(dlg, DWLP_USER)) drawRow(dlg, button);
            return TRUE;
        }
        bool skin;
        COLORREF color;
        if (!swatch(int(button.CtlID), skin, color)) return FALSE;
        const auto active = activeColor(dlg, skin);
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
        if (LOWORD(wp) == IDC_FACE_EDIT) {
            auto controls = view::face_controls();
            if (controls.empty()) {
                status(dlg, L"Choose a face in the Face slot or build a playable character to edit its shape.");
                return TRUE;
            }
            std::sort(controls.begin(), controls.end(), [](auto a, auto b) {
                return extract::composite::componentName(a.token) < extract::composite::componentName(b.token);
            });
            DialogBoxParamW(g_hinstance, MAKEINTRESOURCEW(IDD_FACE_EDIT), dlg, faceProc,
                            reinterpret_cast<LPARAM>(&controls));
            return TRUE;
        }
        if (heroSlotControl(LOWORD(wp))) {
            if (HIWORD(wp) == BN_CLICKED) {
                editor(dlg).selected = static_cast<Slot>(LOWORD(wp) - IDC_HERO_SLOT_FIRST);
                repaintHeroSlots(dlg);
                selectSlot(dlg);
            }
            return TRUE;
        }
        bool skin;
        COLORREF color;
        if (swatch(LOWORD(wp), skin, color)) {
            changeColor(dlg, skin, color);
            return TRUE;
        }
        switch (LOWORD(wp)) {
        case IDC_SKIN_INFUSION:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                auto i = SendDlgItemMessageW(dlg, IDC_SKIN_INFUSION, CB_GETCURSEL, 0, 0);
                if (i < 0 || size_t(i) > std::size(view::skinInfusions)) break;
                view::set_skin_infusion(i ? view::skinInfusions[i-1].items.front() : 0);
                refresh();
                status(dlg, i ? L"Skin preview only. Use Full or Game 1:1 to see the effect."
                              : L"Skin infusion removed.");
            }
            break;
        case IDC_CHARACTER_MODE:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                const auto mode = SendDlgItemMessageW(dlg, IDC_CHARACTER_MODE, CB_GETCURSEL, 0, 0);
                if (!view::set_character_mode(view::CharacterMode(mode))) {
                    SendDlgItemMessageW(dlg, IDC_CHARACTER_MODE, CB_SETCURSEL, int(view::character_mode()), 0);
                    status(dlg, core::from_ascii(view::last_status()));
                }
                refresh();
            }
            break;
        case IDC_HERO_ART:
            if (HIWORD(wp) == CBN_SELCHANGE) changeHeroArt(dlg);
            break;
        case IDC_SOURCE:
            if (HIWORD(wp) == CBN_SELCHANGE) resetSource(dlg, source(dlg));
            break;
        case IDC_ASSET_ID:
            if (HIWORD(wp) == EN_CHANGE && !editor(dlg).changing) {
                showAdvanced(dlg, false);
                if (characterLookup(query(dlg)).skinLink) {
                    SendDlgItemMessageW(dlg, IDC_SOURCE, CB_SETCURSEL, 1, 0);
                    EnableWindow(GetDlgItem(dlg, IDC_ALL_SLOTS), FALSE);
                    status(dlg, L"Click Find to preview this skin link.");
                } else if (source(dlg) == wardrobeSource) {
                    showWardrobe(dlg);
                    break;
                }
                editor(dlg).visible.clear();
                displayRows(dlg);
            }
            break;
        case IDC_ALL_SLOTS:
            showAdvanced(dlg, false);
            showWardrobe(dlg);
            break;
        case IDC_ADVANCED:
            showAdvanced(dlg, IsDlgButtonChecked(dlg, IDC_ADVANCED) == BST_CHECKED);
            break;
        case IDC_DYE_CHANNEL:
            if (HIWORD(wp) == CBN_SELCHANGE) updateColors(dlg);
            break;
        case IDC_RACE:
            if (HIWORD(wp) == CBN_SELCHANGE)
                status(dlg, L"Build / reset replaces the character and its colors with the selected rig.");
            break;
        case IDC_VARIANT:
            if (HIWORD(wp) == LBN_SELCHANGE) apply(dlg);
            break;
        case IDC_PREV_SKIN:
        case IDC_NEXT_SKIN: {
            auto list = GetDlgItem(dlg, IDC_VARIANT);
            int count = int(editor(dlg).visible.size());
            if (count <= 0) { resolvePreview(dlg); break; }
            int i = int(SendMessageW(list, LB_GETCURSEL, 0, 0));
            int step = LOWORD(wp) == IDC_PREV_SKIN ? -1 : 1;
            if (i < 0 && step < 0) i = 0;
            SendMessageW(list, LB_SETCURSEL, (i + count + step) % count, 0);
            apply(dlg);
            break;
        }
        case IDC_PIECE_COLOR: pickColor(dlg, false); break;
        case IDC_SKIN_COLOR: pickColor(dlg, true); break;
        case IDC_RESET_PIECE: changeColor(dlg, false, CLR_INVALID); break;
        case IDC_RESET_SKIN: changeColor(dlg, true, CLR_INVALID); break;
        case IDC_BUILD: buildCharacter(dlg); break;
        case IDC_RANDOMIZE:
        case IDC_RANDOM_CHARACTER:
        case IDC_RANDOM_EQUIPMENT:
        case IDC_RANDOM_WEAPONS: randomizeCharacter(dlg, LOWORD(wp)); break;
        case IDC_MOVEMENT: exploreCharacter(dlg,editor(dlg)); break;
        case IDC_LOAD_CHARACTER: importCharacter(dlg); break;
        case IDC_EMOTES: {
            const int clip = choose_emote(GetDlgItem(dlg, IDC_EMOTES), true);
            if (clip >= 0) {
                view::set_animation(clip);
                view::set_playing(true);
                SendDlgItemMessageW(dlg, IDC_MOTION, CB_SETCURSEL, clip + 1, 0);
                CheckDlgButton(dlg, IDC_PLAY_MOTION, BST_CHECKED);
                refresh();
            }
            break;
        }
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
        case IDC_ATTACH:
            DestroyWindow(dlg);
            showEditor(false);
            break;
        case IDCANCEL:
            if (editor(dlg).hero) resumeHero(dlg);
            else DestroyWindow(dlg);
            break;
        default: return FALSE;
        }
        return TRUE;
    }
    case WM_CLOSE:
        if (editor(dlg).hero) resumeHero(dlg);
        else DestroyWindow(dlg);
        return TRUE;
    case WM_DESTROY:
        if (GetWindowLongPtrW(dlg,DWLP_USER))
            if (auto h = editor(dlg).hero) DestroyWindow(h);
        if (g_app) g_app->character_dialog = nullptr;
        return TRUE;
    case WM_NCDESTROY:
        delete reinterpret_cast<Editor*>(GetWindowLongPtrW(dlg, DWLP_USER));
        SetWindowLongPtrW(dlg, DWLP_USER, 0);
        break;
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
    if (startNew && g_app->character_dialog && editor(g_app->character_dialog).mount)
        DestroyWindow(g_app->character_dialog);
    if (g_app->character_dialog) {
        relayout();
        SetForegroundWindow(g_app->hero_panel ? g_app->hero_panel : g_app->character_dialog);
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
    showEditor(!startNew && view::has_mount_dyes());
}

namespace {
#include "detail/hero_panel.inl"

void showEditor(bool mount) {
    auto resource = mount ? IDD_MOUNT : IDD_CHARACTER;
    g_app->character_dialog = CreateDialogParamW(g_hinstance, MAKEINTRESOURCEW(resource),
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
        refresh_theme(dlg);
        if (!mount) showHero(dlg);
        else ShowWindow(dlg, SW_SHOW);
    } else MessageBoxW(g_app->hwnd_main, L"Could not load the character dialog.", L"Character", MB_ICONERROR);
}

} // namespace
} // namespace castlemist::ui

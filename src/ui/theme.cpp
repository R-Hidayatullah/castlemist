/// @file
/// @brief Theme palettes, Segoe UI fonts and the shared brush cache.

#include "castlemist/ui/theme.h"

#include "detail/app_state.h"

#include "castlemist/core/text.h"

#include <algorithm>
#include <cwchar>
#include <unordered_map>

#include <commctrl.h>
#include <uxtheme.h>

namespace castlemist::ui {

HBRUSH theme_brush(COLORREF c) {
    // Small cache of solid brushes keyed by color (freed at process exit by the OS).
    static std::unordered_map<COLORREF, HBRUSH> cache;
    auto it = cache.find(c);
    if (it != cache.end()) return it->second;
    HBRUSH b = CreateSolidBrush(c);
    cache[c] = b;
    return b;
}

void ensure_ui_fonts() {
    if (g_ui_font) return;
    g_ui_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g_ui_font_bold = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

BOOL CALLBACK apply_font_cb(HWND child, LPARAM font) {
    // Skip the monospace text/hex preview + content tables (they set their own
    // Consolas font); everything else gets the Segoe UI shell font.
    if (g_app && (child == g_app->hwnd_text_preview || child == g_app->hwnd_content_list ||
                  child == g_app->hwnd_content_child || child == g_app->hwnd_content_asset_list))
        return TRUE;
    SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(font), TRUE);
    return TRUE;
}

// Windows' narrow file APIs (and MinGW's std::ifstream, which has no wide
// overload) expect the current ANSI code page, not UTF-8 -- convert here
// once rather than truncating the wide path byte-by-byte.

// ---------------------------------------------------------------------------
// Palettes
//
// Dark is the default. The two palettes are written out in full rather than
// derived from each other: a "dark mode" produced by inverting a light one gets
// the greys right and everything else wrong, and these values were picked
// against real texture and model previews.
// ---------------------------------------------------------------------------

namespace {

struct Palette {
    COLORREF bg, panel, band, text, subtle, accent, card, border, hover;
    bool dark;
};

constexpr Palette kDark{
    RGB(0x1B, 0x1F, 0x26), // bg
    RGB(0x24, 0x29, 0x33), // panel
    RGB(0x15, 0x18, 0x1E), // band
    RGB(0xE6, 0xEA, 0xF0), // text
    RGB(0x98, 0xA3, 0xB3), // subtle
    RGB(0x4C, 0x93, 0xFF), // accent
    RGB(0x2B, 0x31, 0x3C), // card
    RGB(0x39, 0x40, 0x4C), // border
    RGB(0x2E, 0x3A, 0x4E), // hover
    true,
};

constexpr Palette kLight{
    RGB(0xF3, 0xF4, 0xF6),
    RGB(0xFF, 0xFF, 0xFF),
    RGB(0xE9, 0xEC, 0xF1),
    RGB(0x22, 0x27, 0x30),
    RGB(0x5A, 0x63, 0x70),
    RGB(0x2D, 0x7F, 0xF9),
    RGB(0xF7, 0xF9, 0xFC),
    RGB(0xD3, 0xD8, 0xDF),
    RGB(0xEA, 0xF2, 0xFE),
    false,
};

/// @brief Perceived lightness, 0..1. The coefficients are the sRGB luma weights;
///        judging "is this dark" from the raw channels gets blue badly wrong.
double luminance(COLORREF c) {
    return (0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c)) / 255.0;
}

COLORREF mix(COLORREF a, COLORREF b, double t) {
    auto ch = [t](int x, int y) { return static_cast<int>(x + (y - x) * t + 0.5); };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)),
               ch(GetBValue(a), GetBValue(b)));
}

/// @brief A custom palette: whichever base reads better against @p accent, with
///        the accent mixed into the surfaces so the tint shows without losing
///        the text contrast the base guarantees.
Palette tinted(COLORREF accent) {
    // A pale accent on a pale background is unreadable, so the base is chosen
    // for the user rather than left as a second decision.
    Palette p = luminance(accent) < 0.5 ? kLight : kDark;
    p.accent = accent;
    p.bg     = mix(p.bg,     accent, 0.06);
    p.panel  = mix(p.panel,  accent, 0.04);
    p.band   = mix(p.band,   accent, 0.09);
    p.card   = mix(p.card,   accent, 0.05);
    p.border = mix(p.border, accent, 0.18);
    p.hover  = mix(p.hover,  accent, 0.22);
    return p;
}

void install(const Palette& p) {
    kColBg     = p.bg;
    kColPanel  = p.panel;
    kColBand   = p.band;
    kColText   = p.text;
    kColSubtle = p.subtle;
    kColAccent = p.accent;
    kColCard   = p.card;
    kColBorder = p.border;
    kColHover  = p.hover;
    g_theme_is_dark = p.dark;
}

const wchar_t* const kRegKey = L"Software\\castlemist";

} // namespace

void apply_theme(ThemeMode mode, COLORREF accent) {
    switch (mode) {
    case ThemeMode::Light:
        install(kLight);
        break;
    case ThemeMode::Custom:
        g_theme_custom_accent = accent;
        install(tinted(accent));
        break;
    case ThemeMode::Dark:
    default:
        install(kDark);
        break;
    }
    g_theme_mode = mode;
    enable_dark_mode_support(); // the opt-in follows the palette, not the process
}

// ---------------------------------------------------------------------------
// Opting the process into dark common controls.
//
// The DarkMode_Explorer / DarkMode_CFD theme names do nothing on their own:
// uxtheme ignores them unless the process has declared that it wants dark mode,
// and the call that declares it is exported by ordinal only, with no header and
// no documentation. Without this, SetWindowTheme succeeds, returns S_OK, and
// changes nothing -- which is what left the search box white inside a dark
// window.
//
// Everything here is resolved by ordinal and null-checked. On a Windows without
// these exports the controls simply stay light; nothing fails.
// ---------------------------------------------------------------------------

namespace {

enum class PreferredAppMode { Default = 0, AllowDark = 1, ForceDark = 2, ForceLight = 3 };

using PfnSetPreferredAppMode = PreferredAppMode(WINAPI*)(PreferredAppMode);
using PfnFlushMenuThemes = void(WINAPI*)();

PfnSetPreferredAppMode g_set_app_mode = nullptr;
PfnFlushMenuThemes     g_flush_menu_themes = nullptr;

void bind_dark_mode_api() {
    static bool tried = false;
    if (tried) return;
    tried = true;

    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (ux == nullptr) return;

    // Ordinal 135 is SetPreferredAppMode from Windows 10 1903 on. On 1809 the
    // same ordinal is AllowDarkModeForApp(BOOL), which also accepts nonzero for dark.
    g_set_app_mode =
        reinterpret_cast<PfnSetPreferredAppMode>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
    g_flush_menu_themes =
        reinterpret_cast<PfnFlushMenuThemes>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
}

} // namespace

void enable_dark_mode_support() {
    bind_dark_mode_api();
    if (g_set_app_mode == nullptr) return;

    // The app has its own theme selector, independent of Windows' preference.
    g_set_app_mode(g_theme_is_dark ? PreferredAppMode::ForceDark : PreferredAppMode::Default);
    if (g_flush_menu_themes != nullptr) g_flush_menu_themes();
}

// Windows exposes the dark title bar through a DWM attribute whose number
// changed: 19 before Windows 10 20H1, 20 from 20H1 on. Try the modern one and
// fall back, because passing the wrong one is a silent no-op and a light title
// bar over a dark window reads as a bug rather than as an unsupported OS.
void apply_titlebar_theme(HWND hwnd) {
    using PfnSetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static PfnSetAttr set_attr = [] {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        return dwm ? reinterpret_cast<PfnSetAttr>(GetProcAddress(dwm, "DwmSetWindowAttribute"))
                   : nullptr;
    }();
    if (set_attr == nullptr) return;

    BOOL dark = g_theme_is_dark ? TRUE : FALSE;
    if (FAILED(set_attr(hwnd, 20, &dark, sizeof(dark)))) {
        set_attr(hwnd, 19, &dark, sizeof(dark));
    }
}

namespace {

// Retain the native control for input, accessibility, selection and layout.
// Only the dark client area needs painting. Windows themes leave these white
// on several combinations of comctl32 and the desktop colour preference.
enum class Surface : DWORD_PTR { Tab, Header, Combo, Button, Cue };

void drawLabel(HDC dc, RECT rect, const wchar_t* text, COLORREF color, UINT align = DT_LEFT) {
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rect, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | align);
}

void drawSurface(HWND hwnd, HDC dc, Surface kind) {
    RECT area{};
    GetClientRect(hwnd, &area);
    const int saved = SaveDC(dc);
    SetBkMode(dc, TRANSPARENT);
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
    SelectObject(dc, font ? font : g_ui_font);
    POINT mouse{};
    GetCursorPos(&mouse);
    ScreenToClient(hwnd, &mouse);
    const bool focus = GetFocus() == hwnd;
    const bool hot = PtInRect(&area, mouse);
    const auto text = IsWindowEnabled(hwnd) ? kColText : kColSubtle;
    wchar_t label[512]{};
    if (kind == Surface::Tab || kind == Surface::Header) {
        const bool tab = kind == Surface::Tab;
        FillRect(dc, &area, theme_brush(kColBand));
        const int count = tab ? TabCtrl_GetItemCount(hwnd) : Header_GetItemCount(hwnd);
        for (int i = 0; i < count; ++i) {
            RECT box{};
            const bool active = tab && i == TabCtrl_GetCurSel(hwnd);
            if (tab) {
                if (!TabCtrl_GetItemRect(hwnd, i, &box)) continue;
                TCITEMW item{};
                item.mask = TCIF_TEXT;
                item.pszText = label;
                item.cchTextMax = int(std::size(label));
                TabCtrl_GetItem(hwnd, i, &item);
                box.top = 0;
                box.bottom = area.bottom;
            } else {
                if (!Header_GetItemRect(hwnd, i, &box)) continue;
                HDITEMW item{};
                item.mask = HDI_TEXT | HDI_FORMAT;
                item.pszText = label;
                item.cchTextMax = int(std::size(label))-4;
                Header_GetItem(hwnd, i, &item);
                if (item.fmt & (HDF_SORTUP | HDF_SORTDOWN))
                    lstrcatW(label, (item.fmt & HDF_SORTUP) ? L"  \u2191" : L"  \u2193");
            }
            const bool hover = PtInRect(&box, mouse);
            if (active || hover) FillRect(dc, &box, theme_brush(active ? kColPanel : kColHover));
            if (active) {
                RECT bar{box.left, box.bottom-3, box.right, box.bottom};
                FillRect(dc, &bar, theme_brush(kColAccent));
                if (focus) { RECT r = box; InflateRect(&r, -3, -4); DrawFocusRect(dc, &r); }
            }
            if (!tab) {
                RECT edge{box.right-1, box.top+3, box.right, box.bottom-3};
                FillRect(dc, &edge, theme_brush(kColBorder));
                InflateRect(&box, -6, 0);
            }
            drawLabel(dc, box, label, tab && !active && !hover ? kColSubtle : text, tab ? DT_CENTER : DT_LEFT);
        }
    } else if (kind == Surface::Cue) {
        if (GetWindowTextLengthW(hwnd) == 0 && !focus &&
            SendMessageW(hwnd, EM_GETCUEBANNER, reinterpret_cast<WPARAM>(label), std::size(label))) {
            FillRect(dc, &area, theme_brush(kColPanel));
            area.left += 5;
            drawLabel(dc, area, label, kColSubtle);
        }
    } else {
        const auto style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const bool combo = kind == Surface::Combo;
        const bool checked = !combo && SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
        const bool pressed = combo ? SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0)
                                   : (SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED);
        GetWindowTextW(hwnd, label, int(std::size(label)));
        if (!combo && (style & BS_TYPEMASK) == BS_AUTOCHECKBOX && !(style & BS_PUSHLIKE)) {
            FillRect(dc, &area, theme_brush(kColBg));
            const LONG y = (area.bottom-14)/2;
            RECT mark{1,y,15,y+14};
            FillRect(dc, &mark, theme_brush(checked ? kColAccent : kColPanel));
            FrameRect(dc, &mark, theme_brush(focus || hot ? kColAccent : kColSubtle));
            if (checked) drawLabel(dc, mark, L"\u2713", kColBand, DT_CENTER);
            area.left += 21;
            drawLabel(dc, area, label, text);
        } else {
            const auto fill = pressed || checked ? mix(kColPanel,kColAccent,.32) :
                              hot ? kColHover : combo ? kColPanel : kColCard;
            FillRect(dc, &area, theme_brush(fill));
            FrameRect(dc, &area, theme_brush(checked || focus || pressed ? kColAccent : hot ? kColSubtle : kColBorder));
            if (combo) {
                RECT arrow = area;
                arrow.left = area.right-22;
                drawLabel(dc, arrow, L"\u25be", kColSubtle, DT_CENTER);
                area.left += 7;
                area.right -= 22;
            }
            drawLabel(dc, area, label, text, combo ? DT_LEFT : DT_CENTER);
        }
    }
    RestoreDC(dc, saved);
}

LRESULT CALLBACK surfaceProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    const auto kind = Surface(data);
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, surfaceProc, id);
    if (g_theme_is_dark && (msg == WM_PAINT || msg == WM_PRINTCLIENT)) {
        if (kind == Surface::Cue && (GetFocus() == hwnd || GetWindowTextLengthW(hwnd)))
            return DefSubclassProc(hwnd, msg, wp, lp);
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(wp);
        if (kind == Surface::Cue) DefSubclassProc(hwnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        drawSurface(hwnd, dc, kind);
        if (msg == WM_PAINT) EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tracking);
    }
    auto result = DefSubclassProc(hwnd, msg, wp, lp);
    if (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE || msg == WM_SETFOCUS || msg == WM_KILLFOCUS ||
        msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_SETTEXT || msg == CB_SETCURSEL ||
        msg == BM_SETCHECK || msg == TCM_SETCURSEL) InvalidateRect(hwnd, nullptr, FALSE);
    return result;
}

/// @brief Push the palette into the controls that cache their own colours.
///        Static text and edits are recoloured per-paint through WM_CTLCOLOR*;
///        list and tree views are not -- they keep whatever they were last told.
BOOL CALLBACK retheme_cb(HWND child, LPARAM) {
    wchar_t cls[64] = {0};
    GetClassNameW(child, cls, 64);
    const auto style = GetWindowLongPtrW(child, GWL_STYLE);
    auto surface = [child](Surface kind) {
        if (g_theme_is_dark) SetWindowSubclass(child, surfaceProc, 1, DWORD_PTR(kind));
        else RemoveWindowSubclass(child, surfaceProc, 1);
    };
    if (!lstrcmpiW(cls, WC_TABCONTROLW)) surface(Surface::Tab);
    if (!lstrcmpiW(cls, WC_HEADERW)) surface(Surface::Header);
    if (!lstrcmpiW(cls, WC_COMBOBOXW) && (style & 3) == CBS_DROPDOWNLIST &&
        !(style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE))) surface(Surface::Combo);
    if (!lstrcmpiW(cls, WC_BUTTONW) && ((style & BS_TYPEMASK) == BS_PUSHBUTTON ||
        (style & BS_TYPEMASK) == BS_DEFPUSHBUTTON || (style & BS_TYPEMASK) == BS_AUTOCHECKBOX))
        surface(Surface::Button);
    if (g_app && (child == g_app->hwnd_search_edit || child == g_app->hwnd_report_query))
        surface(Surface::Cue);

    if (lstrcmpiW(cls, WC_LISTVIEWW) == 0) {
        if (g_app && child == g_app->hwnd_list)
            ListView_SetExtendedListViewStyleEx(child, LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER,
                LVS_EX_DOUBLEBUFFER | (g_theme_is_dark ? 0 : LVS_EX_GRIDLINES));
        ListView_SetBkColor(child, kColPanel);
        ListView_SetTextBkColor(child, kColPanel);
        ListView_SetTextColor(child, kColText);
    } else if (lstrcmpiW(cls, WC_TREEVIEWW) == 0) {
        TreeView_SetBkColor(child, kColPanel);
        TreeView_SetTextColor(child, kColText);
    }

    if (lstrcmpiW(cls, WC_EDITW) == 0) {
        // Edits are the awkward case. A themed edit paints its own white client
        // area and ignores the brush returned from WM_CTLCOLOREDIT, and
        // DarkMode_CFD -- which is supposed to fix that -- is unreliable: it
        // depends on an undocumented opt-in and does nothing on some builds.
        // Removing the visual style outright is not elegant, but it is the one
        // thing that works everywhere: an unthemed edit honours the brush.
        SetWindowTheme(child, g_theme_is_dark ? L"" : L"Explorer",
                       g_theme_is_dark ? L"" : nullptr);
    } else {
        // DarkMode_Explorer is what makes a common control's scroll bars and
        // header dark; plain Explorer puts the light ones back.
        SetWindowTheme(child, g_theme_is_dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    }
    InvalidateRect(child, nullptr, TRUE);
    return TRUE;
}

} // namespace

void refresh_theme(HWND hwnd) {
    apply_titlebar_theme(hwnd);
    if (g_app && hwnd == g_app->hwnd_main) {
        SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(theme_brush(kColBg)));
        if (auto menu = GetMenu(hwnd)) {
            MENUINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = MIM_BACKGROUND;
            info.hbrBack = g_theme_is_dark ? theme_brush(kColBand) : nullptr;
            SetMenuInfo(menu, &info);
            for (int i = 0; i < GetMenuItemCount(menu); ++i) {
                MENUITEMINFOW item{};
                item.cbSize = sizeof(item);
                item.fMask = MIIM_FTYPE | MIIM_DATA;
                item.fType = g_theme_is_dark ? MFT_OWNERDRAW : MFT_STRING;
                item.dwItemData = i;
                SetMenuItemInfoW(menu, i, TRUE, &item);
            }
            DrawMenuBar(hwnd);
        }
        if (g_app->character_dialog) refresh_theme(g_app->character_dialog);
    }
    EnumChildWindows(hwnd, retheme_cb, 0);
    RedrawWindow(hwnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_ERASE);
}

// ---- persistence -----------------------------------------------------------
//
// HKCU rather than a file beside the exe: the exe usually lives in a build tree
// that gets deleted, and a theme is a per-user preference, not a per-checkout one.

void save_theme_preference() {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        return;
    }
    DWORD mode = static_cast<DWORD>(g_theme_mode);
    DWORD accent = static_cast<DWORD>(g_theme_custom_accent);
    RegSetValueExW(key, L"ThemeMode", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&mode), sizeof(mode));
    RegSetValueExW(key, L"ThemeAccent", 0, REG_DWORD,
                   reinterpret_cast<const BYTE*>(&accent), sizeof(accent));
    RegCloseKey(key);
}

void load_theme_preference() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        apply_theme(ThemeMode::Dark);
        return;
    }
    DWORD mode = static_cast<DWORD>(ThemeMode::Dark);
    DWORD accent = static_cast<DWORD>(g_theme_custom_accent);
    DWORD size = sizeof(DWORD);
    DWORD type = 0;
    if (RegQueryValueExW(key, L"ThemeMode", nullptr, &type, reinterpret_cast<BYTE*>(&mode),
                         &size) != ERROR_SUCCESS ||
        type != REG_DWORD) {
        mode = static_cast<DWORD>(ThemeMode::Dark);
    }
    size = sizeof(DWORD);
    type = 0;
    if (RegQueryValueExW(key, L"ThemeAccent", nullptr, &type, reinterpret_cast<BYTE*>(&accent),
                         &size) != ERROR_SUCCESS ||
        type != REG_DWORD) {
        accent = static_cast<DWORD>(g_theme_custom_accent);
    }
    RegCloseKey(key);

    // A value written by a newer build must not leave the palette uninstalled.
    if (mode > static_cast<DWORD>(ThemeMode::Custom)) {
        mode = static_cast<DWORD>(ThemeMode::Dark);
    }
    apply_theme(static_cast<ThemeMode>(mode), static_cast<COLORREF>(accent));
}

} // namespace castlemist::ui

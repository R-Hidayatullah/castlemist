/// Display preferences for the browser chrome and the read-only text surface.
#include "detail/app_state.h"

#include <algorithm>
#include <commdlg.h>
#include <cwchar>
#include <uxtheme.h>
#include <windowsx.h>

namespace castlemist::ui {
namespace {

constexpr wchar_t uiKey[] = L"Software\\castlemist\\UI";
constexpr wchar_t previewKey[] = L"Software\\castlemist\\TextPreview";

struct Font {
    std::wstring family;
    int points;
    int weight = FW_NORMAL;
    bool italic = false;
};
struct TextSettings {
    Font font{L"Consolas", 10};
    bool wrap = false;
    UINT align = ES_LEFT;
    UINT palette = 0; // follow UI, light, dark
    int tabs = 4;
};

Font interfaceFont{L"Segoe UI", 11};
TextSettings preview;
bool autoload = true;
HFONT textFont = nullptr;
HMENU textMenu = nullptr, interfaceMenu = nullptr;
HMENU alignmentMenu = nullptr, paletteMenu = nullptr, tabsMenu = nullptr;

int readInt(const wchar_t* key, const wchar_t* name, int fallback, DWORD low, DWORD high) {
    DWORD value{}, bytes = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) != ERROR_SUCCESS ||
        value < low || value > high) return fallback;
    return int(value);
}

void readFont(const wchar_t* key, Font& font, int minPoints, int maxPoints) {
    wchar_t name[LF_FACESIZE]{};
    DWORD size = sizeof(name);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"Font", RRF_RT_REG_SZ, nullptr, name, &size) == ERROR_SUCCESS &&
        name[0] && name[0] != L'@') font.family = name;
    font.points = readInt(key, L"PointSize", font.points, minPoints, maxPoints);
    font.weight = readInt(key, L"Weight", FW_NORMAL, 100, 1000);
    font.italic = readInt(key, L"Italic", 0, 0, 1) != 0;
}

void save(bool ui) {
    HKEY key{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, ui ? uiKey : previewKey, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    const auto& font = ui ? interfaceFont : preview.font;
    auto put = [key](const wchar_t* name, DWORD value) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    };
    RegSetValueExW(key, L"Font", 0, REG_SZ, reinterpret_cast<const BYTE*>(font.family.c_str()),
                   DWORD((font.family.size() + 1) * sizeof(wchar_t)));
    put(L"PointSize", font.points);
    put(L"Weight", font.weight);
    put(L"Italic", font.italic);
    if (ui) {
        put(L"AutoOpenIndex", autoload);
        save_theme_preference(); // migrate the pre-existing theme when creating the UI key
    } else {
        put(L"Wrap", preview.wrap);
        put(L"Alignment", preview.align);
        put(L"Palette", preview.palette);
        put(L"TabWidth", preview.tabs);
    }
    RegCloseKey(key);
}

LOGFONTW fontDescription(const Font& font) {
    HDC screen = GetDC(nullptr);
    int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
    if (screen) ReleaseDC(nullptr, screen);
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(font.points, dpi, 72);
    lf.lfWeight = font.weight;
    lf.lfItalic = font.italic;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpynW(lf.lfFaceName, font.family.c_str(), LF_FACESIZE);
    return lf;
}

bool chooseFont(Font& font, int minPoints, int maxPoints) {
    LOGFONTW lf = fontDescription(font);
    CHOOSEFONTW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = g_app->hwnd_main;
    picker.lpLogFont = &lf;
    picker.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_LIMITSIZE | CF_NOVERTFONTS | CF_FORCEFONTEXIST;
    picker.nSizeMin = minPoints;
    picker.nSizeMax = maxPoints;
    if (!ChooseFontW(&picker)) return false;
    font = {lf.lfFaceName, std::clamp((picker.iPointSize + 5) / 10, minPoints, maxPoints),
            int(lf.lfWeight), lf.lfItalic != 0};
    return true;
}

void syncMenus() {
    CheckMenuItem(interfaceMenu, ID_UI_AUTOLOAD, autoload ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(textMenu, ID_TEXT_WRAP, preview.wrap ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuRadioItem(alignmentMenu, ID_TEXT_LEFT, ID_TEXT_RIGHT, ID_TEXT_LEFT + preview.align, MF_BYCOMMAND);
    CheckMenuRadioItem(paletteMenu, ID_TEXT_AUTO, ID_TEXT_DARK, ID_TEXT_AUTO + preview.palette, MF_BYCOMMAND);
    CheckMenuRadioItem(tabsMenu, ID_TEXT_TABS2, ID_TEXT_TABS8,
                       preview.tabs == 2 ? ID_TEXT_TABS2 : preview.tabs == 8 ? ID_TEXT_TABS8 : ID_TEXT_TABS4, MF_BYCOMMAND);
    if (!g_app || !g_app->hwnd_wrap) return;
    SendMessageW(g_app->hwnd_wrap, BM_SETCHECK, preview.wrap ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(g_app->hwnd_smaller, preview.font.points > 6);
    EnableWindow(g_app->hwnd_larger, preview.font.points < 72);
    auto label = L"Text " + std::to_wstring(preview.font.points) + L" pt \u25be";
    SetWindowTextW(g_app->hwnd_text_options, label.c_str());
}

// ES_AUTOHSCROLL fixes wrapping at creation. When changing paragraph
// styles, replace only the read-only edit and carry its text and anchor over.
bool applyText(bool recreate) {
    HWND old = g_app->hwnd_text_preview;
    const bool focused = old && GetFocus() == old;
    DWORD start = 0, end = 0;
    LRESULT anchor = 0;
    if (old) {
        SendMessageW(old, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
        anchor = SendMessageW(old, EM_LINEINDEX, SendMessageW(old, EM_GETFIRSTVISIBLELINE, 0, 0), 0);
    }
    HWND edit = old;
    if (!old || recreate) {
        DWORD style = WS_CHILD | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY |
                      ES_NOHIDESEL | ES_AUTOVSCROLL | preview.align;
        if (!preview.wrap) style |= WS_HSCROLL | ES_AUTOHSCROLL;
        RECT r{};
        if (old) {
            GetWindowRect(old, &r);
            MapWindowPoints(HWND_DESKTOP, g_app->hwnd_main, reinterpret_cast<POINT*>(&r), 2);
        }
        edit = CreateWindowExW(WS_EX_CLIENTEDGE, WC_EDITW, L"", style, r.left, r.top,
                               r.right - r.left, r.bottom - r.top, g_app->hwnd_main, nullptr, g_hinstance, nullptr);
        if (!edit) return false;
        SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
        SetWindowTheme(edit, L"", L""); // honour the preview palette even in a light UI
        g_app->hwnd_text_preview = edit;
    }
    auto lf = fontDescription(preview.font);
    HFONT font = CreateFontIndirectW(&lf);
    if (font) {
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    }
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
    const int stop = 4 * preview.tabs; // EDIT tab stops use quarter-character dialog units
    SendMessageW(edit, EM_SETTABSTOPS, 1, reinterpret_cast<LPARAM>(&stop));
    if (old && edit != old) {
        std::wstring text(size_t(GetWindowTextLengthW(old)) + 1, L'\0');
        GetWindowTextW(old, text.data(), int(text.size()));
        if (!SetWindowTextW(edit, text.c_str())) {
            g_app->hwnd_text_preview = old;
            DestroyWindow(edit);
            if (font) DeleteObject(font);
            return false;
        }
        SetWindowPos(edit, old, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (GetWindowLongPtrW(old, GWL_STYLE) & WS_VISIBLE) ShowWindow(edit, SW_SHOWNA);
        DestroyWindow(old);
    }
    if (font) {
        if (textFont) DeleteObject(textFont);
        textFont = font;
    }
    if (old) {
        SendMessageW(edit, EM_SETSEL, start, end);
        const auto line = SendMessageW(edit, EM_LINEFROMCHAR, std::max<LRESULT>(0, anchor), 0);
        SendMessageW(edit, EM_LINESCROLL, 0, line - SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0));
        if (focused) SetFocus(edit);
    }
    InvalidateRect(edit, nullptr, TRUE);
    syncMenus();
    return true;
}

} // namespace

bool auto_open_index() { return autoload; }

void load_display_settings() {
    readFont(uiKey, interfaceFont, 8, 16);
    autoload = readInt(uiKey, L"AutoOpenIndex", 1, 0, 1) != 0;
    readFont(previewKey, preview.font, 6, 72);
    preview.align = readInt(previewKey, L"Alignment", ES_LEFT, ES_LEFT, ES_RIGHT);
    preview.wrap = readInt(previewKey, L"Wrap", 0, 0, 1) || preview.align != ES_LEFT;
    preview.palette = readInt(previewKey, L"Palette", 0, 0, 2);
    int tabs = readInt(previewKey, L"TabWidth", 4, 2, 8);
    preview.tabs = tabs == 2 || tabs == 8 ? tabs : 4;
}

void ensure_ui_fonts() {
    if (g_ui_font) return;
    auto lf = fontDescription(interfaceFont);
    g_ui_font = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_SEMIBOLD;
    g_ui_font_bold = CreateFontIndirectW(&lf);
    int extra = std::max(0, -int(lf.lfHeight) - 15);
    kTabHeight = kStatusBarHeight = 26 + extra;
    kToolbarHeight = 28 + extra;
    kSearchBarHeight = 118 + 4 * extra;
}

void release_display_fonts() {
    for (auto font : {g_ui_font, g_ui_font_bold, textFont}) if (font) DeleteObject(font);
    g_ui_font = g_ui_font_bold = textFont = nullptr;
}

HBRUSH text_preview_colors(HDC dc) {
    const auto bg = preview.palette == 1 ? RGB(248,249,252) : preview.palette == 2 ? RGB(27,31,38) : kColBg;
    const auto fg = preview.palette == 1 ? RGB(26,31,40) : preview.palette == 2 ? RGB(230,234,240) : kColText;
    SetTextColor(dc, fg);
    SetBkColor(dc, bg);
    return theme_brush(bg);
}

void add_display_menus(HMENU view) {
    interfaceMenu = CreatePopupMenu();
    AppendMenuW(interfaceMenu, MF_STRING, ID_UI_FONT, L"&Font and size...");
    AppendMenuW(interfaceMenu, MF_STRING, ID_UI_RESET, L"Reset interface &font");
    AppendMenuW(interfaceMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(interfaceMenu, MF_STRING, ID_UI_AUTOLOAD, L"&Open default index at startup");
    AppendMenuW(view, MF_POPUP, reinterpret_cast<UINT_PTR>(interfaceMenu), L"&Interface");

    textMenu = CreatePopupMenu();
    AppendMenuW(textMenu, MF_STRING, ID_TEXT_FONT, L"&Font and size...");
    AppendMenuW(textMenu, MF_STRING, ID_TEXT_LARGER, L"Increase size\tCtrl++");
    AppendMenuW(textMenu, MF_STRING, ID_TEXT_SMALLER, L"Decrease size\tCtrl+-");
    AppendMenuW(textMenu, MF_STRING, ID_TEXT_NORMAL, L"Default size\tCtrl+0");
    AppendMenuW(textMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(textMenu, MF_STRING, ID_TEXT_WRAP, L"&Wrap lines");
    alignmentMenu = CreatePopupMenu();
    AppendMenuW(alignmentMenu, MF_STRING, ID_TEXT_LEFT, L"&Left");
    AppendMenuW(alignmentMenu, MF_STRING, ID_TEXT_CENTER, L"&Center");
    AppendMenuW(alignmentMenu, MF_STRING, ID_TEXT_RIGHT, L"&Right");
    AppendMenuW(textMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(alignmentMenu), L"&Alignment");
    tabsMenu = CreatePopupMenu();
    AppendMenuW(tabsMenu, MF_STRING, ID_TEXT_TABS2, L"2 characters");
    AppendMenuW(tabsMenu, MF_STRING, ID_TEXT_TABS4, L"4 characters");
    AppendMenuW(tabsMenu, MF_STRING, ID_TEXT_TABS8, L"8 characters");
    AppendMenuW(textMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(tabsMenu), L"&Tab width");
    paletteMenu = CreatePopupMenu();
    AppendMenuW(paletteMenu, MF_STRING, ID_TEXT_AUTO, L"&Follow interface");
    AppendMenuW(paletteMenu, MF_STRING, ID_TEXT_LIGHT, L"&Light");
    AppendMenuW(paletteMenu, MF_STRING, ID_TEXT_DARK, L"&Dark");
    AppendMenuW(textMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(paletteMenu), L"&Colors");
    AppendMenuW(textMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(textMenu, MF_STRING, ID_TEXT_RESET, L"&Reset text preview");
    AppendMenuW(view, MF_POPUP, reinterpret_cast<UINT_PTR>(textMenu), L"Text &preview");
    syncMenus();
}

void create_text_preview(HWND parent) {
    auto button = [parent](const wchar_t* name, UINT_PTR id, DWORD flags = 0) {
        return CreateWindowW(WC_BUTTONW, name, WS_CHILD | WS_TABSTOP | flags,
                             0, 0, 0, 0, parent, reinterpret_cast<HMENU>(id), g_hinstance, nullptr);
    };
    g_app->hwnd_wrap = button(L"Wrap", ID_TEXT_WRAP, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    g_app->hwnd_smaller = button(L"A\u2212", ID_TEXT_SMALLER);
    g_app->hwnd_larger = button(L"A+", ID_TEXT_LARGER);
    g_app->hwnd_text_options = button(L"Text", ID_TEXT_OPTIONS);
    applyText(true);
}

bool display_command(UINT id) {
    if (id == ID_TEXT_OPTIONS) {
        RECT box{};
        GetWindowRect(g_app->hwnd_text_options, &box);
        TrackPopupMenu(textMenu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
                       box.left, box.bottom, 0, g_app->hwnd_main, nullptr);
        return true;
    }
    if (id == ID_UI_FONT || id == ID_UI_RESET || id == ID_UI_AUTOLOAD) {
        if (id == ID_UI_AUTOLOAD) autoload = !autoload;
        else {
            if (id == ID_UI_FONT && !chooseFont(interfaceFont, 8, 16)) return true;
            if (id == ID_UI_RESET) interfaceFont = {L"Segoe UI", 11};
            auto old = g_ui_font, oldBold = g_ui_font_bold;
            g_ui_font = g_ui_font_bold = nullptr;
            ensure_ui_fonts();
            EnumChildWindows(g_app->hwnd_main, apply_font_cb, reinterpret_cast<LPARAM>(g_ui_font));
            if (old) DeleteObject(old);
            if (oldBold) DeleteObject(oldBold);
            DrawMenuBar(g_app->hwnd_main);
            relayout();
        }
        syncMenus();
        save(true);
        return true;
    }

    const auto old = preview;
    switch (id) {
    case ID_TEXT_FONT: if (!chooseFont(preview.font, 6, 72)) return true; break;
    case ID_TEXT_SMALLER: preview.font.points = std::max(6, preview.font.points - 1); break;
    case ID_TEXT_LARGER: preview.font.points = std::min(72, preview.font.points + 1); break;
    case ID_TEXT_NORMAL: preview.font.points = TextSettings{}.font.points; break;
    case ID_TEXT_RESET: preview = {}; break;
    case ID_TEXT_WRAP:
        preview.wrap = !preview.wrap;
        if (!preview.wrap) preview.align = ES_LEFT;
        break;
    case ID_TEXT_LEFT: case ID_TEXT_CENTER: case ID_TEXT_RIGHT:
        preview.align = id - ID_TEXT_LEFT;
        // The native multiline EDIT centers and right-aligns to a bounded line.
        if (preview.align != ES_LEFT) preview.wrap = true;
        break;
    case ID_TEXT_AUTO: case ID_TEXT_LIGHT: case ID_TEXT_DARK: preview.palette = id - ID_TEXT_AUTO; break;
    case ID_TEXT_TABS2: case ID_TEXT_TABS4: case ID_TEXT_TABS8: preview.tabs = 2 << (id - ID_TEXT_TABS2); break;
    default: return false;
    }
    if (old.palette != preview.palette && id != ID_TEXT_RESET) {
        InvalidateRect(g_app->hwnd_text_preview, nullptr, TRUE);
        syncMenus();
    } else if (!applyText(old.wrap != preview.wrap || old.align != preview.align)) {
        preview = old;
        syncMenus();
        return true;
    }
    save(false);
    return true;
}

bool display_shortcut(const MSG& msg) {
    if (msg.message != WM_KEYDOWN && msg.message != WM_MOUSEWHEEL) return false;
    if (!(GetKeyState(VK_CONTROL) & 0x8000) || !IsWindowVisible(g_app->hwnd_text_preview)) return false;
    if (msg.message == WM_MOUSEWHEEL) {
        if (WindowFromPoint(msg.pt) != g_app->hwnd_text_preview) return false;
        return display_command(GET_WHEEL_DELTA_WPARAM(msg.wParam) > 0 ? ID_TEXT_LARGER : ID_TEXT_SMALLER);
    }
    if (msg.wParam == 'F' && IsWindowVisible(g_app->hwnd_report_query) &&
        GetAncestor(msg.hwnd, GA_ROOT) == g_app->hwnd_main) {
        SetFocus(g_app->hwnd_report_query);
        SendMessageW(g_app->hwnd_report_query, EM_SETSEL, 0, -1);
        return true;
    }
    if (msg.hwnd != g_app->hwnd_text_preview && msg.hwnd != g_app->hwnd_report_query &&
        msg.hwnd != g_app->hwnd_larger && msg.hwnd != g_app->hwnd_smaller &&
        msg.hwnd != g_app->hwnd_wrap && msg.hwnd != g_app->hwnd_text_options) return false;
    switch (msg.wParam) {
    case 'A':
        if (msg.hwnd != g_app->hwnd_text_preview) return false;
        SendMessageW(msg.hwnd, EM_SETSEL, 0, -1);
        return true;
    case VK_OEM_PLUS: case VK_ADD: return display_command(ID_TEXT_LARGER);
    case VK_OEM_MINUS: case VK_SUBTRACT: return display_command(ID_TEXT_SMALLER);
    case '0': case VK_NUMPAD0: return display_command(ID_TEXT_NORMAL);
    default: return false;
    }
}

} // namespace castlemist::ui

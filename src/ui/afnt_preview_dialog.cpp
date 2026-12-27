/// @file Interactive, read-only AFNT atlas and sample text preview.
#include "detail/app_state.h"
#include "castlemist/core/bitmap_glyphs.h"
#include "castlemist/native/cmp_decompress_method0.hpp"

#include <algorithm>
#include <array>
#include <cwchar>
#include <exception>
#include <iterator>
#include <string>
#include <utility>

namespace castlemist::ui {
namespace {
using namespace castlemist::core;

enum : int { Font = 101, Range, Atlas, Previous, Next, Sample, Text, Status };
constexpr size_t range_limit = 64u * 1024 * 1024;
constexpr size_t cache_limit = 128u * 1024 * 1024;
constexpr int canvas_top = 144;

struct LoadedRange {
    std::vector<uint8_t> bytes;
    GlyphRangeIndex index;
    bool attempted = false;
    std::wstring error;
};

struct State {
    Gw2Dat& dat;
    const std::vector<BitmapFont> fonts; // independent of selection changes
    size_t font = 0, slot = 0, cached = 0;
    uint32_t page = 0;
    bool text_mode = false;
    std::array<LoadedRange, font_ranges.size()> ranges{};
    FontRaster raster;

    State(Gw2Dat& archive, const std::vector<BitmapFont>& variants)
        : dat(archive), fonts(variants) {}

    LoadedRange* load(size_t which) {
        auto& range = ranges[which];
        if (range.attempted) return range.index.count() ? &range : nullptr;
        range.attempted = true;
        const uint32_t fid = fonts[font].file_ids[which];
        const auto base = fid ? get_by_base_id(dat, fid) : 0;
        if (!base || base > dat.mft_data_list.size()) {
            range.error = L"No glyph file for this slot in the open DAT.";
            return nullptr;
        }
        const auto& entry = dat.mft_data_list[base - 1];
        if (entry.size > range_limit || entry.uncompressed_size > range_limit) {
            range.error = L"Glyph file exceeds the preview size limit.";
            return nullptr;
        }
        try {
            auto raw = read_entry_bytes(dat.file_info.file_path, entry);
            auto bytes = castlemist::cmp::decode_archive_payload_with_policy(raw, entry.extra_bytes(),
                std::min(range_limit, cache_limit - cached));
            if (bytes.size() > cache_limit - cached) {
                range.error = L"Glyph cache limit reached; switch font variants to clear it.";
                return nullptr;
            }
            if (!index_font_range(bytes, which, range.index)) {
                range.error = L"Malformed glyph stream or unexpected count for this AFNT slot.";
                return nullptr;
            }
            cached += bytes.size();
            range.bytes = std::move(bytes);
            return &range;
        } catch (const std::exception&) {
            range.error = L"Could not read or decompress referenced glyph file.";
            return nullptr;
        }
    }
};

HWND child(HWND dlg, int id) { return GetDlgItem(dlg, id); }
void status(HWND dlg, const std::wstring& message) {
    SetWindowTextW(child(dlg, Status), message.c_str());
}

void add(HWND dlg, const wchar_t* cls, const wchar_t* label, int id, DWORD style, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, cls, label, WS_CHILD | WS_VISIBLE | style,
        0, 0, 0, 0, dlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_hinstance, nullptr);
    if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
}

void move(HWND dlg, int id, int x, int y, int w, int h) {
    MoveWindow(child(dlg, id), x, y, std::max(0, w), h, TRUE);
}

void layout(HWND dlg) {
    RECT r{}; GetClientRect(dlg, &r);
    const int w = r.right;
    const int half = (w - 24) / 2;
    move(dlg, Font, 8, 8, half, 300);
    move(dlg, Range, half + 16, 8, half, 300);
    move(dlg, Atlas, 8, 39, 100, 26);
    move(dlg, Previous, 116, 39, 82, 26);
    move(dlg, Next, 206, 39, 82, 26);
    move(dlg, Text, w - 122, 39, 114, 26);
    move(dlg, Sample, 8, 72, w - 16, 42);
    move(dlg, Status, 8, 119, w - 16, 22);
    InvalidateRect(dlg, nullptr, TRUE);
}

void populate_ranges(HWND dlg, State& s) {
    HWND combo = child(dlg, Range);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    s.slot = 0;
    bool found = false;
    for (size_t i = 0; i < font_ranges.size(); ++i) {
        const auto fid = s.fonts[s.font].file_ids[i];
        const auto& range = font_ranges[i];
        wchar_t buf[192]{};
        std::swprintf(buf, std::size(buf), L"%ls (U+%04X - %04X)  %ls", range.name,
                      range.first, range.boundary, fid ? std::to_wstring(fid).c_str() : L"[missing]");
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(buf));
        if (fid && !found) { s.slot = i; found = true; }
    }
    SendMessageW(combo, CB_SETCURSEL, s.slot, 0);
}

std::u32string sample_text(HWND dlg) {
    wchar_t buf[257]{};
    GetWindowTextW(child(dlg, Sample), buf, int(std::size(buf)));
    std::u32string out;
    for (size_t i = 0; buf[i]; ++i) {
        uint32_t cp = static_cast<uint16_t>(buf[i]);
        if (cp >= 0xd800 && cp <= 0xdbff && buf[i + 1] >= 0xdc00 && buf[i + 1] <= 0xdfff) {
            cp = 0x10000 + ((cp - 0xd800) << 10) + (uint32_t(buf[++i]) - 0xdc00);
        }
        out.push_back(char32_t(cp));
    }
    return out;
}

void render(HWND dlg, State& s) {
    s.raster = {};
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    bool previous = false, next = false;
    try {
        if (s.text_mode) {
            const auto& font = s.fonts[s.font];
            const auto lookup = [&](uint32_t cp, GlyphBitmap& glyph) {
                const int slot = font_range_slot(cp);
                if (slot < 0) return false;
                auto* range = s.load(size_t(slot));
                return range && decode_indexed_glyph(range->bytes, range->index,
                    cp - font_ranges[size_t(slot)].first, glyph);
            };
            if (render_font_text(sample_text(dlg), font.width, font.height, lookup, s.raster)) {
                status(dlg, L"Bitmap text | missing glyphs: " + std::to_wstring(s.raster.missing) +
                            L" | spacing is approximate; no system-font fallback.");
            } else status(dlg, L"Text exceeds preview limits.");
        } else if (auto* range = s.load(s.slot)) {
            const uint32_t count = range->index.count();
            s.page = std::min(s.page, (count - 1) / font_page_size);
            const uint32_t first = s.page * font_page_size;
            if (render_glyph_page(range->bytes, range->index, first, s.raster)) {
                wchar_t buf[192]{};
                std::swprintf(buf, std::size(buf), L"U+%04X - U+%04X | page %u / %u | %u glyphs | %u columns",
                    font_ranges[s.slot].first + first,
                    font_ranges[s.slot].first + std::min(count, first + font_page_size) - 1,
                    s.page + 1, (count + font_page_size - 1) / font_page_size, count, s.raster.columns);
                status(dlg, buf);
            } else status(dlg, L"Glyph page exceeds preview limits.");
            previous = s.page > 0;
            next = first + font_page_size < count;
        } else status(dlg, s.ranges[s.slot].error);
    } catch (const std::exception&) {
        s.raster = {};
        status(dlg, L"Could not render this font preview.");
    }
    SetCursor(old);
    EnableWindow(child(dlg, Previous), previous);
    EnableWindow(child(dlg, Next), next);
    RECT r{}; GetClientRect(dlg, &r); r.top = canvas_top;
    InvalidateRect(dlg, &r, TRUE);
}

INT_PTR CALLBACK proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(dlg, DWLP_USER));
    switch (msg) {
    case WM_INITDIALOG: {
        s = reinterpret_cast<State*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, reinterpret_cast<LONG_PTR>(s));
        SetWindowTextW(dlg, L"AFNT bitmap font preview");
        add(dlg, L"COMBOBOX", L"", Font, CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL);
        add(dlg, L"COMBOBOX", L"", Range, CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL);
        add(dlg, L"BUTTON", L"Glyph atlas", Atlas, WS_TABSTOP);
        add(dlg, L"BUTTON", L"Previous", Previous, WS_TABSTOP);
        add(dlg, L"BUTTON", L"Next", Next, WS_TABSTOP);
        add(dlg, L"BUTTON", L"Render text", Text, WS_TABSTOP);
        add(dlg, L"EDIT", L"Guild Wars 2 - Castlemist\r\nABC abc 0123456789 !?", Sample,
            WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, WS_EX_CLIENTEDGE);
        add(dlg, L"STATIC", L"", Status, SS_LEFT);
        SendMessageW(child(dlg, Sample), EM_SETLIMITTEXT, 256, 0);
        for (size_t i = 0; i < s->fonts.size(); ++i) {
            const auto& f = s->fonts[i];
            const auto label = L"Font " + std::to_wstring(i) + L"  |  " +
                std::to_wstring(f.width) + L" x " + std::to_wstring(f.height);
            SendMessageW(child(dlg, Font), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(child(dlg, Font), CB_SETCURSEL, 0, 0);
        populate_ranges(dlg, *s);
        layout(dlg);
        render(dlg, *s);
        return TRUE;
    }
    case WM_SIZE:
        if (s) layout(dlg);
        return TRUE;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize = {600, 350};
        return TRUE;
    }
    case WM_COMMAND:
        if (!s) return FALSE;
        switch (LOWORD(wp)) {
        case IDCANCEL: EndDialog(dlg, 0); return TRUE;
        case Font:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                const auto i = SendMessageW(child(dlg, Font), CB_GETCURSEL, 0, 0);
                if (i == CB_ERR || size_t(i) >= s->fonts.size()) return TRUE;
                s->font = size_t(i); s->ranges = {}; s->cached = 0; s->page = 0;
                populate_ranges(dlg, *s); render(dlg, *s);
            }
            return TRUE;
        case Range:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                const auto i = SendMessageW(child(dlg, Range), CB_GETCURSEL, 0, 0);
                if (i == CB_ERR || size_t(i) >= font_ranges.size()) return TRUE;
                s->slot = size_t(i); s->page = 0; s->text_mode = false; render(dlg, *s);
            }
            return TRUE;
        case Atlas: s->text_mode = false; render(dlg, *s); return TRUE;
        case Previous: if (s->page) --s->page; s->text_mode = false; render(dlg, *s); return TRUE;
        case Next: ++s->page; s->text_mode = false; render(dlg, *s); return TRUE;
        case Text: s->text_mode = true; render(dlg, *s); return TRUE;
        default: return FALSE;
        }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(dlg, &ps);
        RECT r{}; GetClientRect(dlg, &r); r.top = canvas_top;
        if (r.bottom > r.top) {
            FillRect(dc, &r, reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            if (s && !s->raster.rgba.empty()) {
                const auto& img = s->raster;
                const double scale = std::min({4.0, double(r.right) / img.width,
                    double(r.bottom - r.top) / img.height});
                const int w = std::max(1, int(img.width * scale)), h = std::max(1, int(img.height * scale));
                BITMAPINFO bi{};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = LONG(img.width);
                bi.bmiHeader.biHeight = -LONG(img.height);
                bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                SetStretchBltMode(dc, COLORONCOLOR);
                // Grayscale RGBA and BGRA are identical for this opaque DIB.
                StretchDIBits(dc, (r.right - w) / 2, r.top + (r.bottom - r.top - h) / 2, w, h,
                    0, 0, int(img.width), int(img.height), img.rgba.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
            }
        }
        EndPaint(dlg, &ps);
        return TRUE;
    }
    case WM_CLOSE: EndDialog(dlg, 0); return TRUE;
    default: return FALSE;
    }
}
} // namespace

void open_afnt_preview(HWND owner) {
    const auto& e = g_app->current_entry.kind == PreviewKind::Content ? g_app->content_sub : g_app->current_entry;
    if (e.bitmap_fonts.empty()) return;
    if (!g_app->dat_loaded) {
        MessageBoxW(owner, L"Open Gw2.dat to resolve the AFNT glyph file IDs.", L"AFNT preview", MB_OK | MB_ICONINFORMATION);
        return;
    }
    State state(g_app->data_gw2, e.bitmap_fonts);
    // No resource file needed. Modal ownership prevents switching the open DAT
    // while the dialog holds a reference to it.
    struct alignas(DWORD) Template { DLGTEMPLATE dlg; WORD menu, cls, title; } tmpl{};
    tmpl.dlg.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN | DS_MODALFRAME | DS_CENTER;
    tmpl.dlg.cx = 540; tmpl.dlg.cy = 330;
    if (DialogBoxIndirectParamW(g_hinstance, &tmpl.dlg, owner, proc, reinterpret_cast<LPARAM>(&state)) == -1)
        MessageBoxW(owner, L"Could not create AFNT preview window.", L"AFNT preview", MB_OK | MB_ICONERROR);
}
} // namespace castlemist::ui

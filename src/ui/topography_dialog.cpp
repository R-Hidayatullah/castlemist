/// File > Export map topography. The archive reader runs independently of the preview.
#include "detail/app_state.h"
#include "castlemist/core/packfile.h"
#include "castlemist/core/text.h"
#include "castlemist/extract/topography.h"

#include <commdlg.h>
#include <shlobj.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>

namespace castlemist::ui {
namespace {
namespace fs = std::filesystem;
namespace topo = extract::topography;

enum { Source = 101, Input, Browse, Resolution, Layers, Gap, Lower, Upper, Interval,
       Folder, ChooseFolder, Status, Meshes, Product = 120 };
constexpr uint32_t sizes[]{0, 256, 512, 1024, 2048, 4096, 8192};
constexpr const wchar_t* labels[]{
    L"Height (16-bit PNG)", L"Color relief + contours", L"Contour lines",
    L"Hillshade", L"Slope", L"Elevation (float32)"
};
static_assert(std::size(labels) == std::size(topo::products));
using Job = std::future<std::wstring>;

std::wstring value(HWND dlg, int id) {
    wchar_t text[1024]{};
    GetDlgItemTextW(dlg, id, text, int(std::size(text)));
    return text;
}

int selection(HWND dlg, int id) {
    return int(SendDlgItemMessageW(dlg, id, CB_GETCURSEL, 0, 0));
}

void refresh(HWND dlg) {
    EnableWindow(GetDlgItem(dlg, Browse), selection(dlg, Source) == 2);
    EnableWindow(GetDlgItem(dlg, Gap), selection(dlg, Layers) > 1);
}

void set_busy(HWND dlg, bool busy) {
    for (HWND child = GetWindow(dlg,GW_CHILD); child; child = GetWindow(child,GW_HWNDNEXT)) {
        if (GetWindowLongPtrW(child,GWL_STYLE) & WS_TABSTOP) EnableWindow(child,!busy);
    }
    if (!busy) refresh(dlg);
}

void setup(HWND dlg) {
    SetWindowTextW(dlg, L"Export map topography");
    auto control = [&](int id, const wchar_t* cls, const wchar_t* text, DWORD flags,
                       int x, int y, int width, int height) {
        RECT rc{x,y,x+width,y+height};
        MapDialogRect(dlg, &rc);
        HWND w = CreateWindowExW(0, cls, text, WS_VISIBLE | WS_CHILD | flags,
            rc.left, rc.top, rc.right-rc.left, rc.bottom-rc.top, dlg,
            reinterpret_cast<HMENU>(INT_PTR(id)), g_hinstance, nullptr);
        SendMessageW(w, WM_SETFONT, WPARAM(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    };
    auto label = [&](const wchar_t* text, int x, int y, int width) {
        control(0,L"STATIC",text,SS_LEFT,x,y,width,12);
    };
    auto edit = [&](int id, const wchar_t* text, int x, int y, int width) {
        control(id,L"EDIT",text,WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL,x,y,width,14);
        SendDlgItemMessageW(dlg,id,EM_SETLIMITTEXT,1023,0);
    };
    auto combo = [&](int id, int x, int y, int width, std::initializer_list<const wchar_t*> choices) {
        control(id,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,x,y,width,130);
        for (auto choice : choices) SendDlgItemMessageW(dlg,id,CB_ADDSTRING,0,LPARAM(choice));
        SendDlgItemMessageW(dlg,id,CB_SETCURSEL,0,0);
    };
    label(L"Read map geometry directly, without opening a preview or loading textures.",10,9,340);
    combo(Source,10,25,92,{L"Archive base ID",L"Archive file ID",L"Map file on disk"});
    edit(Input,L"",108,25,184);
    control(Browse,L"BUTTON",L"Browse...",WS_TABSTOP,298,24,52,16);
    if (!g_app->dat_loaded) SendDlgItemMessageW(dlg,Source,CB_SETCURSEL,2,0);
    else if (g_app->has_loaded_entry && g_app->current_mft_index != UINT32_MAX &&
             (core::is_packfile(g_app->current_entry.decompressed,"mapc") ||
              core::is_packfile(g_app->current_entry.decompressed,"area")))
        SetDlgItemInt(dlg,Input,g_app->current_mft_index+1,FALSE);
    label(L"Long edge",10,50,87);
    label(L"Surfaces at each point",108,50,179);
    label(L"Min. gap",298,50,52);
    combo(Resolution,10,63,92,{L"Native grid",L"256 px",L"512 px",L"1024 px",L"2048 px",L"4096 px",L"8192 px"});
    combo(Layers,108,63,184,{L"Terrain only",L"Highest surface",L"Up to 2, highest first",
        L"Up to 3, highest first",L"Up to 4, highest first",L"Up to 5, highest first",
        L"Up to 6, highest first",L"Up to 7, highest first",L"Up to 8, highest first"});
    edit(Gap,L"64",298,63,52);
    control(Meshes,L"BUTTON",L"Include prop and foliage meshes (requires open .dat and data pack)",
            WS_TABSTOP|BS_AUTOCHECKBOX,10,82,340,14);
    label(L"Min. elevation",10,101,90);
    label(L"Max. elevation",108,101,92);
    label(L"Contour interval (0 = auto)",206,101,144);
    edit(Lower,L"",10,114,92);
    edit(Upper,L"",108,114,92);
    edit(Interval,L"0",206,114,144);
    label(L"Use world units. Elevation is negative map Z. Leave limits blank for the full range.",10,134,340);
    const auto defaults = topo::Options{}.types;
    for (int i = 0; i < int(std::size(labels)); ++i) {
        control(Product+i,L"BUTTON",labels[i],WS_TABSTOP|BS_AUTOCHECKBOX,10+116*(i%3),154+16*(i/3),110,14);
        if (std::find(defaults.begin(),defaults.end(),topo::products[i]) != defaults.end())
            CheckDlgButton(dlg,Product+i,BST_CHECKED);
    }
    label(L"Save in a new subfolder under",10,194,340);
    edit(Folder,L"",10,207,282);
    control(ChooseFolder,L"BUTTON",L"Browse...",WS_TABSTOP,298,206,52,16);
    control(Status,L"STATIC",L"Surfaces include terrain and collision. Meshes add decorative objects and tree canopies. Layer order can change across the map.",
            SS_LEFT|SS_NOPREFIX,10,231,340,30);
    control(IDOK,L"BUTTON",L"Export",WS_TABSTOP|BS_DEFPUSHBUTTON,226,264,60,17);
    control(IDCANCEL,L"BUTTON",L"Close",WS_TABSTOP,292,264,58,17);
    refresh(dlg);
}

Job start(HWND dlg) {
    topo::Options o;
    const auto preset = selection(dlg,Resolution);
    if (preset < 0 || size_t(preset) >= std::size(sizes))
        throw std::runtime_error("Choose a resolution.");
    o.resolution = sizes[preset];
    o.layers = selection(dlg,Layers);
    if (IsDlgButtonChecked(dlg,Meshes) == BST_CHECKED) {
        if (!g_app->dat_loaded) throw std::runtime_error("Open Gw2.dat to resolve prop and foliage meshes.");
        o.modelArchive = g_app->data_gw2.file_info.file_path;
    }
    auto number = [&](int id, auto& dest) {
        const auto text = core::to_ansi(value(dlg,id));
        const auto end = text.data()+text.size();
        const auto result = std::from_chars(text.data(),end,dest);
        if (result.ec != std::errc{} || result.ptr != end)
            throw std::runtime_error("Enter numeric values. Use a period for decimals.");
    };
    if (o.layers > 1) number(Gap,o.gap);
    if (!value(dlg,Lower).empty()) number(Lower,o.lower.emplace());
    if (!value(dlg,Upper).empty()) number(Upper,o.upper.emplace());
    number(Interval,o.interval);
    o.types.clear();
    for (int i = 0; i < int(std::size(labels)); ++i)
        if (IsDlgButtonChecked(dlg,Product+i) == BST_CHECKED) o.types.push_back(topo::products[i]);
    if (o.types.empty()) throw std::runtime_error("Select at least one map type.");
    std::string archive;
    MftData entry{};
    const fs::path source = value(dlg,Input), parent = value(dlg,Folder);
    if (selection(dlg,Source) != 2) {
        if (!g_app->dat_loaded) throw std::runtime_error("Open a .dat first or select Map file on disk.");
        auto& dat = g_app->data_gw2;
        number(Input,o.baseId);
        if (selection(dlg,Source) == 1) o.baseId = get_by_base_id(dat,o.baseId);
        if (!o.baseId || o.baseId > dat.mft_data_list.size())
            throw std::runtime_error("This ID is missing from the open archive.");
        archive = dat.file_info.file_path;
        entry = dat.mft_data_list[o.baseId-1];
    } else if (source.empty()) throw std::runtime_error("Choose a decompressed map file.");
    if (parent.empty()) throw std::runtime_error("Choose an output folder.");

    return std::async(std::launch::async, [=] {
        std::vector<uint8_t> bytes;
        if (!archive.empty()) bytes = read_archive_entry(archive,entry);
        else {
            std::ifstream file(source,std::ios::binary|std::ios::ate);
            const auto size = file.tellg();
            if (size < 12 || size > 512*1024*1024) throw std::runtime_error("Invalid or unreadable map file.");
            bytes.resize(size_t(size));
            if (!file.seekg(0).read(reinterpret_cast<char*>(bytes.data()),size))
                throw std::runtime_error("Could not read map file.");
        }
        const auto stem = L"topography-" + (o.baseId ? std::to_wstring(o.baseId) : source.stem().wstring());
        auto output = parent/stem;
        for (unsigned n = 2; fs::exists(output); ++n) output = parent/(stem+L"-"+std::to_wstring(n));
        const auto result = topo::export_map(bytes,o,output);
        std::wstring message = L"Saved " + std::to_wstring(result.at("layers").size()) +
            L" layer(s) in " + output.wstring();
        if (result.contains("warning")) message += L"\r\n" + core::from_ascii(result.at("warning").get<std::string>());
        return message;
    });
}

INT_PTR CALLBACK dialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* job = reinterpret_cast<Job*>(GetWindowLongPtrW(dlg,DWLP_USER));
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(dlg,DWLP_USER,lp);
        setup(dlg);
        return TRUE;
    }
    if (!job) return FALSE;
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        if (!job->valid()) EndDialog(dlg,0);
        return TRUE;
    }
    try {
        if (msg == WM_TIMER && wp == 1 && job->valid()) {
            if (job->wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                KillTimer(dlg,1);
                set_busy(dlg,false);
                SetDlgItemTextW(dlg,Status,job->get().c_str());
            }
            return TRUE;
        }
        if (msg != WM_COMMAND || job->valid()) return FALSE;
        switch (LOWORD(wp)) {
        case Meshes:
            if (IsDlgButtonChecked(dlg,Meshes) == BST_CHECKED && selection(dlg,Layers) == 0)
                SendDlgItemMessageW(dlg,Layers,CB_SETCURSEL,1,0);
            refresh(dlg);
            return TRUE;
        case Source:
        case Layers:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                if (LOWORD(wp) == Source) SetDlgItemTextW(dlg,Input,L"");
                if (LOWORD(wp) == Layers && selection(dlg,Layers) == 0)
                    CheckDlgButton(dlg,Meshes,BST_UNCHECKED);
                refresh(dlg);
            }
            return TRUE;
        case Browse: {
            wchar_t path[MAX_PATH]{};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = dlg;
            ofn.lpstrFilter = L"Decompressed GW2 map\0*.mapc;*.area;*.bin\0All files\0*.*\0";
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) SetDlgItemTextW(dlg,Input,path);
            return TRUE;
        }
        case ChooseFolder: {
            BROWSEINFOW picker{};
            picker.hwndOwner = dlg;
            picker.lpszTitle = L"Choose a parent folder for this export";
            picker.ulFlags = BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
            if (auto* dir = SHBrowseForFolderW(&picker)) {
                wchar_t path[MAX_PATH]{};
                if (SHGetPathFromIDListW(dir,path)) SetDlgItemTextW(dlg,Folder,path);
                CoTaskMemFree(dir);
            }
            return TRUE;
        }
        case IDOK:
            *job = start(dlg);
            set_busy(dlg,true);
            SetDlgItemTextW(dlg,Status,L"Exporting map geometry...");
            SetTimer(dlg,1,150,nullptr);
            return TRUE;
        }
    } catch (const std::exception& e) {
        SetDlgItemTextW(dlg,Status,core::from_ascii(e.what()).c_str());
        return TRUE;
    }
    return FALSE;
}
} // namespace

void open_topography(HWND owner) {
    Job job;
    struct alignas(DWORD) Template { DLGTEMPLATE dlg; WORD menu, cls, title; } t{};
    t.dlg.style = WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_CENTER;
    t.dlg.cx = 360;
    t.dlg.cy = 291;
    if (DialogBoxIndirectParamW(g_hinstance,&t.dlg,owner,dialog,LPARAM(&job)) == -1)
        MessageBoxW(owner,L"Could not open topography export.",L"castlemist",MB_ICONERROR);
}

} // namespace castlemist::ui

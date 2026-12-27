/// @file The MFST browser occupies the archive list column. A record selection
/// goes through the normal asynchronous preview, including CNTC and map tools.
#include "detail/manifest_browser.h"
#include "detail/manifest_lookup.h"
#include "detail/app_state.h"

#include "castlemist/core/text.h"
#include "castlemist/db/manifest_import.h"

#include <algorithm>
#include <commdlg.h>
#include <cwchar>
#include <filesystem>
#include <map>
#include <stdexcept>

namespace castlemist::ui {
namespace {

using std::to_wstring;
using core::AssetManifest;

enum { Back = 2210, Local, GroupSearch, Groups, Type, Search, Records, Links };
struct Row {
    uint32_t base;
    int kind;
};
struct Browser {
    HWND back{}, local{}, group_search{}, groups{}, type{}, search{}, count{}, records{}, links{};
    bool active = false;
    std::unique_ptr<Gw2Dat> source; // separate Local.dat directory, never used for asset previews
    std::shared_ptr<AssetManifest> root, child;
    LanguageGroups languages;
    uint32_t group_id = 0;
    std::vector<Row> rows;
    std::vector<std::wstring> kinds;
    std::wstring breakdown;
    std::vector<size_t> visible;
    int sort = -1;
    bool ascending = true;
};
Browser browser;

std::optional<AssetManifest> load_group(const core::ManifestGroup& group) {
    auto& b = browser;
    if (b.source) return db::read_manifest_group(*b.source, b.root->build, group);
    return db::manifest_group(b.root->build, group);
}

// Compare the small set of language groups with the active DAT. A copied
// index or a different Local.dat can have a different set of installed files.
void check_languages() {
    auto& b = browser;
    b.languages.clear();
    if (!b.root || !g_app->dat_loaded) return;
    auto& dat = g_app->data_gw2;
    for (const auto& group : b.root->groups) {
        if (!(group.flags & 8)) continue;
        std::optional<AssetManifest> child;
        try {
            child = load_group(group);
        } catch (const std::runtime_error&) {
            continue; // selecting the group shows the specific read error
        }
        if (!child || child->records.empty()) continue;
        LanguageCoverage coverage{group.flags, child->records.size(), 0, false};
        for (const auto& record : child->records) {
            if (get_by_base_id(dat, record.file_id)) ++coverage.found;
            else if (!coverage.has_other_version && get_by_base_id(dat, record.asset_id))
                coverage.has_other_version = true;
        }
        b.languages.emplace(group.id, coverage);
    }
}

std::wstring language_summary() {
    auto& b = browser;
    std::wstring result;
    if (b.languages.empty()) return result;
    result += L"\r\n\r\nLanguage groups in the open archive\r\n";
    for (const auto& g : b.root->groups) {
        auto it = b.languages.find(g.id);
        if (it == b.languages.end()) continue;
        result += g.name + L"   " + to_wstring(it->second.found) + L" / " + to_wstring(it->second.total);
        if (language_pack_absent(b.languages, g.id)) result += L"   Language pack not installed";
        result += L"\r\n";
    }
    return result;
}

void toggle(bool active) {
    auto& b = browser;
    b.active = active;
    for (auto h : {g_app->hwnd_list, g_app->hwnd_search_edit, g_app->hwnd_search_fileid_check,
                   g_app->hwnd_search_button, g_app->hwnd_clear_button})
        ShowWindow(h, active ? SW_HIDE : SW_SHOW);
    for (auto h : {g_app->hwnd_filter_type, g_app->hwnd_filter_container, g_app->hwnd_filter_content})
        ShowWindow(h, active || !g_app->index_loaded ? SW_HIDE : SW_SHOW);
    for (auto h : {b.back, b.local, b.type, b.search, b.count, b.records, b.links})
        ShowWindow(h, active ? SW_SHOW : SW_HIDE);
    for (auto h : {b.groups, b.group_search})
        ShowWindow(h, active && b.root ? SW_SHOW : SW_HIDE);
    relayout();
}

void fill_groups() {
    auto& b = browser;
    ListView_DeleteAllItems(b.groups);
    if (!b.root) return;
    wchar_t filter[128]{};
    GetWindowTextW(b.group_search, filter, 128);
    for (size_t i = 0; i < b.root->groups.size(); ++i) {
        const auto& g = b.root->groups[i];
        if (*filter && std::wstring::npos == to_wstring(g.id).find(filter) &&
            std::wstring::npos == to_wstring(g.file_id).find(filter) &&
            FindStringOrdinal(FIND_FROMSTART, g.name.c_str(), -1, filter, -1, TRUE) < 0) continue;
        auto label = g.name;
        if (language_pack_absent(b.languages, g.id)) label += L" (not installed)";
        lv_add_row(b.groups, i, label.c_str(), to_wstring(g.id).c_str(), to_wstring(g.file_id).c_str(),
                   to_wstring(g.size).c_str(), to_wstring(g.flags).c_str());
    }
}

std::wstring kind_for(uint32_t base, bool indexed) {
    if (!base) {
        if (!g_app->dat_loaded) return L"No archive";
        return language_pack_absent(browser.languages, browser.group_id) ? L"Not installed" : L"Missing";
    }
    if (indexed) {
        auto it = g_app->index_meta.find(base);
        if (it != g_app->index_meta.end()) {
            const auto type = it->second >> 16, container = it->second & 0xffff;
            if (container < g_app->idx_cont_names.size()) return core::from_ascii(g_app->idx_cont_names[container]);
            if (type < g_app->idx_type_names.size()) return core::from_ascii(g_app->idx_type_names[type]);
        }
    }
    return L"Unindexed";
}

void filter_records() {
    auto& b = browser;
    ListView_SetItemCount(b.records, 0);
    ListView_DeleteAllItems(b.links);
    b.visible.clear();
    if (!b.child) {
        SetWindowTextW(b.count, L"Choose a manifest");
        return;
    }
    const auto& records = b.child->records;
    const int kind = int(SendMessageW(b.type, CB_GETCURSEL, 0, 0)) - 1;
    wchar_t search[64]{};
    GetWindowTextW(b.search, search, 64);
    const auto id = parse_manifest_id(search);
    if (*search && !id.value) {
        SetWindowTextW(b.count, L"Use a positive ID, asset:ID, file:ID or base:ID");
        return;
    }
    for (size_t i = 0; i < records.size(); ++i) {
        const auto& r = records[i];
        if (kind >= 0 && b.rows[i].kind != kind) continue;
        if (*search && !id.matches(r.asset_id, r.file_id, b.rows[i].base)) continue;
        b.visible.push_back(i);
    }
    auto key = [&](size_t i) -> uint32_t {
        const auto& r = records[i];
        switch (b.sort) {
        case 0: return b.rows[i].kind;
        case 1: return r.asset_id;
        case 2: return r.file_id;
        case 3: return b.rows[i].base;
        case 4: return r.size;
        default: return r.flags;
        }
    };
    if (b.sort >= 0) {
        std::sort(b.visible.begin(), b.visible.end(), [&](size_t i, size_t j) {
            const auto a = key(i), c = key(j);
            return a == c ? i < j : (b.ascending ? a < c : a > c);
        });
    }
    ListView_SetItemCount(b.records, int(b.visible.size()));
    auto text = L"Build " + to_wstring(b.child->build) + L"    " + to_wstring(b.visible.size()) +
                L" / " + to_wstring(records.size()) + L" records";
    if (*search && id.field == IdField::Any && b.visible.size() > 1)
        text = to_wstring(b.visible.size()) + L" matches. Narrow by asset:, file: or base:";
    SetWindowTextW(b.count, text.c_str());
}

// Resolve once per group against the open archive. No per-cell SQL or disk reads.
void set_child(std::shared_ptr<AssetManifest> child, uint32_t group_id = 0) {
    auto& b = browser;
    ListView_SetItemCount(b.records, 0);
    b.visible.clear();
    b.rows.clear();
    b.kinds.clear();
    b.breakdown.clear();
    b.child = std::move(child);
    b.group_id = group_id;
    b.sort = -1;
    SendMessageW(b.type, CB_RESETCONTENT, 0, 0);
    SendMessageW(b.type, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"All file types"));
    if (b.child) {
        auto& dat = g_app->data_gw2;
        std::error_code ec;
        const bool indexed = g_app->index_loaded && g_app->dat_loaded &&
                             std::filesystem::equivalent(dat.file_info.file_path, db::dat_path(), ec);
        std::map<std::wstring, int> types;
        std::vector<unsigned> counts;
        b.rows.reserve(b.child->records.size());
        for (const auto& r : b.child->records) {
            uint32_t base = get_by_base_id(dat, r.file_id);
            auto [it, added] = types.try_emplace(kind_for(base, indexed), int(types.size()));
            if (added) counts.push_back(0);
            ++counts[it->second];
            b.rows.push_back({base, it->second});
        }
        std::vector<int> order(counts.size());
        for (const auto& [kind, i] : types) {
            order[i] = int(b.kinds.size());
            b.kinds.push_back(kind);
            auto label = kind + L"  (" + to_wstring(counts[i]) + L")";
            b.breakdown += label + L"\r\n";
            SendMessageW(b.type, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        for (auto& row : b.rows) row.kind = order[row.kind];
    }
    SendMessageW(b.type, CB_SETCURSEL, 0, 0);
    SetWindowTextW(b.search, L"");
    filter_records();
}

void select_group(size_t index) {
    auto& b = browser;
    if (!b.root || index >= b.root->groups.size()) return;
    const auto& group = b.root->groups[index];
    try {
        auto data = load_group(group);
        if (!data) throw std::runtime_error("No matching MFST in the index. Open the corresponding Local.dat.");
        set_child(std::make_shared<AssetManifest>(std::move(*data)), group.id);
        const auto& m = *b.child;
        std::wstring text = group.name + L"   /   MFST v6\r\nBuild " + to_wstring(m.build) +
            L"   Manifest ID " + to_wstring(group.id) + L"   File ID " + to_wstring(group.file_id) +
            L"\r\n\r\n" + to_wstring(m.records.size()) + L" records, " + to_wstring(m.streams.size()) +
            L" stream links\r\nReported totalRecordSize   " + to_wstring(m.total_size) + L" bytes\r\n";
        if (b.source) text += to_wstring(m.property_count) + L" properties, " + to_wstring(m.property_refs) + L" references\r\n";
        if (language_pack_absent(b.languages, group.id))
            text += L"\r\nLanguage pack not installed in this archive. The manifest still lists its file IDs.\r\n";
        else
            text += L"\r\nChoose a record to preview it. Linked textures appear below the records.\r\n"
                    L"Use File > Open .dat to load Gw2.dat and File > Open Index DB for file types.\r\n";
        text += L"Search by number or use asset:ID, file:ID or base:ID to match one column.\r\n\r\n";
        show_manifest_note(text + b.breakdown);
    } catch (const std::exception& e) {
        set_child({});
        show_manifest_note(group.name + L"\r\n\r\n" + core::from_ascii(e.what()));
    }
}

void display_cell(NMLVDISPINFOW& info) {
    auto& b = browser;
    auto& cell = info.item;
    if (!(cell.mask & LVIF_TEXT) || !b.child || size_t(cell.iItem) >= b.visible.size()) return;
    const auto i = b.visible[cell.iItem];
    const auto& r = b.child->records[i];
    const auto& row = b.rows[i];
    std::wstring value;
    switch (cell.iSubItem) {
    case 0: value = b.kinds[row.kind]; break;
    case 1: value = to_wstring(r.asset_id); break;
    case 2: value = to_wstring(r.file_id); break;
    case 3: if (row.base) value = to_wstring(row.base); break;
    case 4: value = to_wstring(r.size); break;
    case 5: value = to_wstring(r.flags); break;
    }
    lstrcpynW(cell.pszText, value.c_str(), cell.cchTextMax);
}

void show_asset(size_t i) {
    auto& b = browser;
    if (!b.child || i >= b.rows.size()) return;
    const auto& r = b.child->records[i];
    const auto base = get_by_base_id(g_app->data_gw2, r.file_id);
    if (!base || base != b.rows[i].base || base > g_app->data_gw2.mft_data_list.size()) {
        const auto reason = language_pack_absent(b.languages, b.group_id)
            ? L"Language pack not installed in this archive. Only the manifest metadata is available."
            : L"This file is unavailable in the open archive.\r\nOpen the matching Gw2.dat to preview it.";
        show_manifest_note(L"MFST asset " + to_wstring(r.asset_id) + L"   File ID " + to_wstring(r.file_id) +
            L"\r\nSize " + to_wstring(r.size) + L" bytes   Flags " + to_wstring(r.flags) +
            L"\r\n\r\n" + reason);
        return;
    }
    TabCtrl_SetCurSel(g_app->hwnd_tab, int(MiddleTab::Preview));
    on_entry_selected(base - 1);
}

void select_record(size_t visible) {
    auto& b = browser;
    if (!b.child || visible >= b.visible.size()) return;
    const size_t i = b.visible[visible];
    const auto& records = b.child->records;
    ListView_DeleteAllItems(b.links);
    auto add = [&](const wchar_t* role, size_t index) {
        const auto& r = records[index];
        lv_add_row(b.links, index, role, to_wstring(r.asset_id).c_str(),
                   to_wstring(r.file_id).c_str(), b.kinds[b.rows[index].kind].c_str());
    };
    add(L"Selected", i);
    for (const auto& link : b.child->streams) {
        const auto id = records[i].asset_id;
        if (link.parent != id && link.stream != id) continue;
        const auto other = link.parent == id ? link.stream : link.parent;
        const auto* role = link.parent == id ? L"Stream" : L"Parent";
        auto it = std::find_if(records.begin(), records.end(), [&](auto& r) { return r.asset_id == other; });
        if (it != records.end()) add(role, size_t(it - records.begin()));
        else lv_add_row(b.links, -1, role, to_wstring(other).c_str(), L"Missing");
    }
    show_asset(i);
}

void display_manifest(std::shared_ptr<AssetManifest> data, std::unique_ptr<Gw2Dat> source) {
    auto& b = browser;
    b.source = std::move(source);
    b.root = data->directory ? data : nullptr;
    check_languages();
    SetWindowTextW(b.group_search, L"");
    fill_groups();
    set_child(b.root ? nullptr : data);
    toggle(true);
}

void pick_local() {
    wchar_t path[MAX_PATH]{};
    OPENFILENAMEW file{};
    file.lStructSize = sizeof(file);
    file.hwndOwner = g_app->hwnd_main;
    file.lpstrTitle = L"Browse manifests in Local.dat";
    file.lpstrFilter = L"Local.dat\0Local.dat\0DAT archives\0*.dat\0\0";
    file.lpstrFile = path;
    file.nMaxFile = MAX_PATH;
    file.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&file)) return;
    try {
        auto source = std::make_unique<Gw2Dat>();
        load_dat_file(*source, core::to_ansi(path));
        auto root = std::make_shared<AssetManifest>(db::read_manifest_root(*source));
        display_manifest(root, std::move(source));
        show_manifest_note(core::manifest_summary(*root) + language_summary());
    } catch (const std::exception& e) {
        MessageBoxA(file.hwndOwner, e.what(), "Cannot open manifests", MB_ICONWARNING);
    }
}

} // namespace

void create_manifest_browser(HWND owner) {
    auto& b = browser;
    auto make = [&](int id, const wchar_t* cls, const wchar_t* text, DWORD style) {
        return CreateWindowExW(0, cls, text, WS_CHILD | WS_TABSTOP | style, 0, 0, 0, 0,
                               owner, reinterpret_cast<HMENU>(INT_PTR(id)), g_hinstance, nullptr);
    };
    b.back = make(Back, L"BUTTON", L"Archive list", 0);
    b.local = make(Local, L"BUTTON", L"Open Local.dat...", 0);
    b.group_search = make(GroupSearch, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL);
    SendMessageW(b.group_search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Manifest name or ID"));
    b.search = make(Search, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL);
    SendMessageW(b.search, EM_SETLIMITTEXT, 63, 0);
    SendMessageW(b.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"ID, asset:, file:, base:"));
    b.type = make(Type, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL);
    b.count = make(0, L"STATIC", L"", SS_LEFTNOWORDWRAP);
    constexpr DWORD style = LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS;
    b.groups = make(Groups, WC_LISTVIEWW, L"", style | LVS_NOSORTHEADER);
    b.records = make(Records, WC_LISTVIEWW, L"", style | LVS_OWNERDATA);
    b.links = make(Links, WC_LISTVIEWW, L"", style | LVS_NOSORTHEADER);
    for (auto h : {b.groups, b.records, b.links})
        ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    lv_add_col(b.groups, 0, L"Manifest", 212);
    lv_add_col(b.groups, 1, L"ID", 78);
    lv_add_col(b.groups, 2, L"File ID", 80);
    lv_add_col(b.groups, 3, L"Bytes", 85);
    lv_add_col(b.groups, 4, L"Flags", 56);
    lv_add_col(b.records, 0, L"Type", 86);
    lv_add_col(b.records, 1, L"Asset ID", 78);
    lv_add_col(b.records, 2, L"File ID", 78);
    lv_add_col(b.records, 3, L"Base ID", 74);
    lv_add_col(b.records, 4, L"Bytes", 90);
    lv_add_col(b.records, 5, L"Flags", 56);
    lv_add_col(b.links, 0, L"Relation", 80);
    lv_add_col(b.links, 1, L"Asset ID", 78);
    lv_add_col(b.links, 2, L"File ID", 78);
    lv_add_col(b.links, 3, L"Type", 80);
}

void layout_manifest_browser(int width, int height) {
    auto& b = browser;
    if (!b.active) return;
    const int w = std::max(0, width - 12), half = std::max(0, (w - 6) / 2);
    MoveWindow(b.back, 6, 6, half, 24, TRUE);
    MoveWindow(b.local, 12 + half, 6, half, 24, TRUE);
    int y = 36;
    if (b.root) {
        const int groups = std::max(56, (height - 200) / 3);
        MoveWindow(b.group_search, 6, y, w, 23, TRUE);
        MoveWindow(b.groups, 0, y + 28, width, groups, TRUE);
        y += groups + 34;
    }
    MoveWindow(b.type, 6, y, half, 300, TRUE);
    MoveWindow(b.search, 12 + half, y, half, 23, TRUE);
    MoveWindow(b.count, 6, y + 28, w, 20, TRUE);
    y += 51;
    const int links = std::clamp(height / 6, 70, 114);
    MoveWindow(b.records, 0, y, width, std::max(0, height - y - links - 6), TRUE);
    MoveWindow(b.links, 0, std::max(y, height - links), width, links, TRUE);
}

bool manifest_browser_active() { return browser.active; }

void preview_manifest(std::shared_ptr<AssetManifest> data, bool from_archive) {
    std::unique_ptr<Gw2Dat> source;
    if (data->directory && from_archive) {
        try {
            source = std::make_unique<Gw2Dat>();
            load_dat_file(*source, g_app->data_gw2.file_info.file_path);
        } catch (const std::exception&) {
            // The same build may still be available through the index.
            source.reset();
        }
    }
    display_manifest(std::move(data), std::move(source));
}

void open_manifest_browser() {
    auto root = std::make_shared<AssetManifest>(db::manifest_directory());
    if (root->groups.empty()) {
        pick_local();
        return;
    }
    preview_manifest(root, false);
    show_manifest_note(L"MFST   /   Build " + to_wstring(root->build) + L"\r\n\r\n" +
        to_wstring(root->groups.size()) + L" indexed manifests\r\n\r\nChoose a group on the left to browse its files.\r\n"
        L"Open Local.dat to browse a different build without changing the index." + language_summary());
}

void refresh_manifest_archive() {
    if (!browser.active) return;
    check_languages();
    fill_groups();
    set_child(browser.child, browser.group_id);
    toggle(true);
}

bool manifest_command(WPARAM command) {
    if (!browser.active) return false;
    switch (LOWORD(command)) {
    case Back:
        toggle(false);
        browser.source.reset();
        browser.root.reset();
        browser.languages.clear();
        set_child({});
        return true;
    case Local: pick_local(); return true;
    case GroupSearch:
        if (HIWORD(command) == EN_CHANGE) {
            if (browser.child) set_child({});
            fill_groups();
        }
        return true;
    case ID_SEARCH_BUTTON: { // Enter accelerator, even though the archive search is hidden
        HWND list = GetFocus() == browser.group_search ? browser.groups : browser.records;
        if (ListView_GetItemCount(list)) {
            SetFocus(list);
            ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, 0, FALSE);
        }
        return true;
    }
    case Type:
        if (HIWORD(command) == CBN_SELCHANGE) filter_records();
        return true;
    case Search:
        if (HIWORD(command) == EN_CHANGE) filter_records();
        return true;
    default: return false;
    }
}

bool manifest_notify(NMHDR* header) {
    auto& b = browser;
    const auto h = header->hwndFrom;
    if (!b.active || (h != b.groups && h != b.records && h != b.links)) return false;
    if (h == b.records && header->code == LVN_GETDISPINFOW) {
        display_cell(*reinterpret_cast<NMLVDISPINFOW*>(header));
    } else if (h == b.records && header->code == LVN_COLUMNCLICK) {
        int col = reinterpret_cast<NMLISTVIEW*>(header)->iSubItem;
        b.ascending = col != b.sort || !b.ascending;
        b.sort = col;
        filter_records();
    } else if (header->code == LVN_ITEMCHANGED) {
        const auto& n = *reinterpret_cast<NMLISTVIEW*>(header);
        if (n.iItem >= 0 && (n.uChanged & LVIF_STATE) && (n.uNewState & LVIS_SELECTED) &&
            !(n.uOldState & LVIS_SELECTED)) {
            if (h == b.groups) select_group(size_t(n.lParam));
            else if (h == b.records) select_record(size_t(n.iItem));
            else if (n.lParam >= 0) show_asset(size_t(n.lParam));
        }
    }
    return true;
}

} // namespace castlemist::ui

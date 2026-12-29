/// @file
/// @brief Opening a gw2index SQLite and wiring its type/container filters.

#include "detail/app_state.h"
#include "detail/manifest_browser.h"

#include "castlemist/core/text.h"

#include <algorithm>
#include <cwchar>
#include <chrono>
#include <filesystem>
#include <future>
#include <commdlg.h>

namespace castlemist::ui {

static void install_names(db::ApiCatalog catalog) {
    g_app->api = std::move(catalog);
    if (g_app->api.labels.empty()) {
        mft::set_name_provider(g_app->hwnd_list, {});
        return;
    }
    mft::set_name_provider(g_app->hwnd_list, [](uint32_t base) {
        auto it = g_app->api.labels.find(base);
        return it == g_app->api.labels.end() ? L"" : it->second.c_str();
    });
}

void refresh_api_catalog() {
    install_names(db::load_api_catalog());
}

static void install_index(db::BrowserData data) {
    g_app->index = std::move(data.index);
    mft::set_size_provider(g_app->hwnd_list, [](uint32_t base, uint64_t& size) {
        const auto row = g_app->index.lookup(base);
        if (!row.size) return false;
        size = row.size;
        return true;
    });
    mft::set_metadata_provider(g_app->hwnd_list, [](uint32_t base, std::wstring& type, std::wstring& cont) {
        const auto& index = g_app->index;
        const auto row = index.lookup(base);
        if (row.type < index.types.size()) type = core::from_ascii(index.types[row.type]);
        if (row.container < index.containers.size()) cont = core::from_ascii(index.containers[row.container]);
        return row.type != UINT16_MAX || row.container != UINT16_MAX;
    });

    // Populate the filter combos (sorted distinct values; item 0 = "(all)").
    auto fill = [](HWND combo, std::vector<std::string> vals) {
        std::sort(vals.begin(), vals.end());
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"(all)"));
        for (const std::string& v : vals) {
            std::wstring w(v.begin(), v.end());
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(w.c_str()));
        }
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
    };
    fill(g_app->hwnd_filter_type, g_app->index.types);
    fill(g_app->hwnd_filter_container, g_app->index.containers);
    // Content choices are a fixed table, not distinct values off the DB -- they
    // are predicates over the chunk list, which has no single column to enumerate.
    SendMessageW(g_app->hwnd_filter_content, CB_RESETCONTENT, 0, 0);
    for (const ContentFilterChoice& c : kContentFilters)
        SendMessageW(g_app->hwnd_filter_content, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(c.label));
    SendMessageW(g_app->hwnd_filter_content, CB_SETCURSEL, 0, 0);
    ShowWindow(g_app->hwnd_filter_type, SW_SHOW);
    ShowWindow(g_app->hwnd_filter_container, SW_SHOW);
    ShowWindow(g_app->hwnd_filter_content, SW_SHOW);

    g_app->index_loaded = true;
    install_names(std::move(data.api));
    refresh_manifest_archive();
    if (g_app->has_loaded_entry && g_app->current_mft_index != UINT32_MAX)
        castlemist::info::show_entry_info(g_app->hwnd_info, g_app->data_gw2,
                                          g_app->current_mft_index, g_app->current_entry);
    InvalidateRect(g_app->hwnd_list, nullptr, TRUE);

    relayout();
    wchar_t st[128];
    swprintf(st, 128, L"Index loaded: %zu entries, %zu types, %zu containers",
             g_app->index.count, g_app->index.types.size(), g_app->index.containers.size());
    SetWindowTextW(g_app->hwnd_status_label, st);
}

void finish_open_index(HWND hwnd, bool silent) {
    // Previews still come from the .dat -> auto-open the one this index was built
    // from, unless an archive is already loaded.
    if (!g_app->dat_loaded) {
        std::wstring datp = castlemist::db::dat_path();
        if (datp.empty() || GetFileAttributesW(datp.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (!silent)
                MessageBoxW(hwnd,
                            L"Index opened, but its .dat was not found on disk.\n"
                            L"Open the archive via File > Open .dat for previews; filtering still works.",
                            L"castlemist", MB_ICONWARNING);
        } else {
            load_dat_path(hwnd, datp.c_str());
        }
    }

    HCURSOR oc = SetCursor(LoadCursorW(nullptr, IDC_WAIT));

    try {
        install_index(db::read_browser_data(db::index_path()));
    } catch (const std::exception& ex) {
        if (!silent) MessageBoxA(hwnd, ex.what(), "Index read failed", MB_ICONWARNING);
    }
    SetCursor(oc);
}

// The workers own their file handles and return values. Only the main
// thread publishes them. An explicit open always takes precedence.
namespace {
struct Startup {
    std::wstring path, archive;
    std::wstring pending_search;
    std::future<Gw2Dat> dat;
    std::future<db::BrowserData> index;
};
Startup startup;

void start_background_load(HWND hwnd) {
    if (!SetTimer(hwnd, TIMER_STARTUP, 30, nullptr)) {
        finish_open_index(hwnd, true);
        return;
    }
    startup.path = db::index_path();
    startup.archive = db::dat_path();
    SetWindowTextW(g_app->hwnd_status_label, L"Opening archive and loading index...");
    startup.index = std::async(std::launch::async, db::read_browser_data, startup.path);
    if (!g_app->dat_loaded && !startup.archive.empty()) {
        startup.dat = std::async(std::launch::async, [path = startup.archive] {
            Gw2Dat dat;
            load_dat_file(dat, core::to_ansi(path));
            return dat;
        });
    }
}

std::wstring search_text() {
    wchar_t text[256]{};
    GetWindowTextW(g_app->hwnd_search_edit, text, int(std::size(text)));
    return text;
}
} // namespace

void do_search() {
    // A search submitted before the list exists, or one that needs the
    // names catalog, should take effect once the index is ready.
    if (startup.index.valid() && !g_app->index_loaded && db::index_path() == startup.path) {
        auto text = search_text();
        if (!text.empty() && (!g_app->dat_loaded || text.find_first_not_of(L"0123456789") != std::wstring::npos)) {
            startup.pending_search = std::move(text);
            SetWindowTextW(g_app->hwnd_status_label, L"Search queued until the index is ready...");
            return;
        }
        startup.pending_search.clear();
    }
    apply_filters();
}

void poll_startup(HWND hwnd) {
    const auto ready = [](auto& task) {
        return task.valid() && task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    };
    const bool current = !g_app->index_loaded && db::index_path() == startup.path;
    if (ready(startup.dat)) {
        try {
            auto dat = startup.dat.get();
            if (current && !g_app->dat_loaded && !g_app->has_loaded_entry) {
                install_archive(hwnd, startup.archive.c_str(), std::move(dat));
                SetWindowTextW(g_app->hwnd_status_label, L"Archive ready. Loading names and filters...");
            }
        } catch (const std::exception&) {
            if (current) SetWindowTextW(g_app->hwnd_status_label, L"Archive unavailable. Use File > Open .dat.");
        }
    }
    if (!startup.dat.valid() && ready(startup.index)) {
        try {
            auto index = startup.index.get();
            if (current) {
                std::error_code ec;
                if (g_app->dat_loaded && !startup.archive.empty() &&
                    !std::filesystem::equivalent(g_app->data_gw2.file_info.file_path, startup.archive, ec)) {
                    db::close();
                    SetWindowTextW(g_app->hwnd_status_label, L"Archive ready. The default index belongs to a different archive.");
                } else {
                    install_index(std::move(index));
                    if (!startup.pending_search.empty() && startup.pending_search == search_text())
                        apply_filters();
                }
            }
        } catch (const std::exception&) {
            if (current) SetWindowTextW(g_app->hwnd_status_label, L"Could not load index. Use File > Open Index DB.");
        }
    }
    if (!startup.dat.valid() && !startup.index.valid()) KillTimer(hwnd, TIMER_STARTUP);
}

// File -> Open Index DB: pick a gw2index/gw2local SQLite, then finish_open_index.
// Open an index whose path is already known -- used after building one, where
// making the user re-pick the file they just named would be silly.
bool load_index_path(HWND hwnd, const wchar_t* path) {
    std::string err;
    if (!castlemist::db::open(path, err)) {
        MessageBoxA(hwnd, err.c_str(), "Failed to open index DB", MB_ICONERROR);
        return false;
    }
    finish_open_index(hwnd, /*silent=*/false);
    return true;
}

void do_open_index(HWND hwnd) {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"gw2index database (*.db)\0*.db\0All Files\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    std::string err;
    if (!castlemist::db::open(path, err)) {
        MessageBoxA(hwnd, err.c_str(), "Failed to open index DB", MB_ICONERROR);
        return;
    }
    finish_open_index(hwnd, /*silent=*/false);
}

// Startup: best-effort auto-open the index that tools/gw2index writes, so the
// browser comes up already indexed. The exe runs from build/<preset>/bin/, so
// the search climbs towards the repository root and dumps/index/. Silent on
// absence -- File > Open Index DB still works.
void try_autoload_index(HWND hwnd, bool background) {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe, n);
    size_t slash = dir.find_last_of(L"\\/");
    dir = (slash == std::wstring::npos) ? std::wstring() : dir.substr(0, slash + 1);
    const std::wstring candidates[] = {
        dir + L"gw2_index.db",
        dir + L"..\\..\\..\\dumps\\index\\gw2_index.db",
        dir + L"..\\..\\dumps\\index\\gw2_index.db",
        dir + L"..\\dumps\\index\\gw2_index.db",
        L"dumps\\index\\gw2_index.db",
    };
    std::string err;
    for (const std::wstring& p : candidates) {
        if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        if (!db::open(p, err)) continue;
        if (background) start_background_load(hwnd);
        else finish_open_index(hwnd, true);
        return;
    }
}


} // namespace castlemist::ui

/// Tools > Game Update Tracker. All archive/SQLite work takes place on an
/// owned worker; no global content-map mutation, and no UI calls from workers.
#include "detail/app_state.h"
#include "castlemist/core/text.h"
#include "castlemist/db/update_tracker.h"

#include <algorithm>
#include <commdlg.h>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <mutex>
#include <thread>

namespace castlemist::ui {
namespace {
namespace up = castlemist::updates;
constexpr wchar_t kClass[] = L"CastlemistUpdateTracker";
enum : int { ChooseBaseline = 1, Capture = 2, Save = 3, Mode = 4, Status = 5,
             Search = 6, Copy = 7, Open = 8, Cancel = 9, MainList = 10, DetailList = 11 };
constexpr UINT_PTR kPoll = 1;

struct Result {
    up::Snapshot current, baseline;
    up::Delta delta;
    bool compared = false;
    std::string dat_path;
};
struct Job {
    std::atomic<bool> cancel{false}, done{false};
    std::mutex mutex;
    std::wstring progress;
    std::string error;
    std::shared_ptr<Result> result;
    std::thread thread;
    bool saving = false;
    ~Job() { cancel = true; if (thread.joinable()) thread.join(); }
};
struct Detail {
    uint32_t file = 0;
    uint64_t key = 0;
};
struct Dialog {
    HWND hwnd = nullptr, baseline = nullptr, label = nullptr, mode = nullptr, status = nullptr,
         search = nullptr, main = nullptr, detail = nullptr, message = nullptr, details_label = nullptr;
    std::shared_ptr<Result> result;
    std::unique_ptr<Job> job;
    std::vector<size_t> visible;
    std::vector<Detail> details;
    bool assets = false, updating = false, closing = false;
};
std::unique_ptr<Dialog> dialog;

std::wstring wide(const std::string& text) { return core::from_ascii(text); }
std::wstring get_text(HWND hwnd) {
    std::wstring result(size_t(GetWindowTextLengthW(hwnd)) + 1, L'\0');
    const auto n = GetWindowTextW(hwnd, result.data(), int(result.size()));
    result.resize(size_t(n)); return result;
}
void message(const std::wstring& s) { SetWindowTextW(dialog->message, s.c_str()); }
int selection(HWND list) { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }
int choice(HWND combo) { return int(SendMessageW(combo, CB_GETCURSEL, 0, 0)); }
std::wstring link_for(uint64_t key) { return wide(chat::encode_basic(up::chat_header(key), uint32_t(key))); }
std::wstring type_for(uint64_t key) { return content_type_label(uint32_t(key >> 32)); }
std::wstring asset_kind(const up::Asset* a) { return a && !a->kind.empty() ? wide(a->kind) : L"Unknown"; }
const up::Asset* asset_at(uint32_t id) {
    auto& r = *dialog->result;
    auto a = up::find_asset(r.current, id);
    return a ? a : up::find_asset(r.baseline, id);
}
std::wstring reason(const up::ObjectChange& c) {
    std::wstring result;
    auto add = [&](const wchar_t* s) { if (!result.empty()) result += L", "; result += s; };
    if (c.status == up::Status::Added) add(L"New record");
    if (c.status == up::Status::Removed) add(L"Missing record");
    if (c.data_changed) add(L"Record");
    if (c.references_changed) add(L"References");
    if (c.asset_changed) add(L"Asset metadata");
    return result;
}
std::wstring owner_link(const up::AssetChange& c) {
    for (auto key : c.owners) if (auto link = link_for(key); !link.empty()) return link;
    return L"";
}
std::wstring current_name(uint64_t key) {
    if (!g_app || !g_app->index_loaded || !dialog->result ||
        g_app->data_gw2.file_info.file_path != dialog->result->dat_path) return {};
    const auto it = g_app->api.names.find(key);
    return it == g_app->api.names.end() ? L"" : it->second;
}
std::wstring cell(size_t row, int col) {
    const auto& d = *dialog;
    if (!d.result || row >= d.visible.size()) return {};
    const size_t i = d.visible[row];
    if (d.assets) {
        const auto& c = d.result->delta.assets[i];
        const auto a = asset_at(c.file_id);
        switch (col) {
        case 0: return wide(up::status_name(c.status));
        case 1: return asset_kind(a);
        case 2: return std::to_wstring(c.file_id);
        case 3: return a ? L"Base " + std::to_wstring(a->base_id) : L"";
        case 4: return std::to_wstring(c.owners.size()) + L" direct owner(s)";
        case 5: return owner_link(c);
        }
    } else {
        const auto& c = d.result->delta.objects[i];
        switch (col) {
        case 0: return wide(up::status_name(c.status));
        case 1: return type_for(c.key);
        case 2: return std::to_wstring(uint32_t(c.key));
        case 3: return current_name(c.key);
        case 4: return reason(c);
        case 5: return link_for(c.key);
        }
    }
    return {};
}
std::wstring snapshot_title(const up::Snapshot& s) {
    std::wstring text = s.label.empty() ? L"Unlabelled build" : wide(s.label);
    const auto t = static_cast<time_t>(s.captured);
    // gmtime is only used here on the UI thread; the worker stores epoch seconds.
    if (auto tm = std::gmtime(&t)) {
        wchar_t b[48]{};
        if (std::wcsftime(b, std::size(b), L"%Y-%m-%d %H:%M UTC", tm)) text += L" (" + std::wstring(b) + L")";
    }
    return text;
}
void show_details() {
    auto& d = *dialog;
    ListView_DeleteAllItems(d.detail);
    d.details.clear();
    if (!d.result || d.updating) return;
    const int row = selection(d.main);
    if (row < 0 || size_t(row) >= d.visible.size()) {
        SetWindowTextW(d.details_label, L"Select a change to see direct references / chat links.");
        return;
    }
    auto& r = *d.result;
    const auto i = d.visible[size_t(row)];
    auto add = [&](Detail det, const std::wstring& role, const std::wstring& kind,
                   uint32_t id, const std::wstring& info, const std::wstring& link) {
        const auto idx = d.details.size(); d.details.push_back(det);
        lv_add_row(d.detail, LPARAM(idx), role.c_str(), kind.c_str(), std::to_wstring(id).c_str(), info.c_str(), link.c_str());
    };
    if (d.assets) {
        const auto& c = r.delta.assets[i];
        SetWindowTextW(d.details_label, L"Direct cntc owners (old or current; not all transitive dependencies):");
        // A heavily shared placeholder texture can have hundreds of thousands
        // of owners. Keep the nonvirtual detail control responsive. The full
        // owner list remains searchable and copyable from the main row.
        constexpr size_t detail_limit = 10000;
        for (uint64_t key : c.owners) {
            if (d.details.size() == detail_limit) {
                SetWindowTextW(d.details_label, L"First 10,000 direct owners shown; Copy with no detail selected copies all links.");
                break;
            }
            auto has = [&](const up::Snapshot& s) {
                const auto o = up::find_object(s, key);
                return o && std::binary_search(o->files.begin(), o->files.end(), c.file_id);
            };
            const bool old = has(r.baseline), now = has(r.current);
            add({0,key}, old && now ? L"Both" : now ? L"Current" : L"Previous", type_for(key),
                uint32_t(key), current_name(key), link_for(key));
        }
    } else {
        const auto& c = r.delta.objects[i];
        SetWindowTextW(d.details_label, L"Direct asset references (select one to open in the main browser):");
        const auto old = up::find_object(r.baseline, c.key), now = up::find_object(r.current, c.key);
        std::vector<uint32_t> ids;
        if (old) ids = old->files;
        if (now) ids.insert(ids.end(), now->files.begin(), now->files.end());
        std::sort(ids.begin(), ids.end()); ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        for (auto id : ids) {
            if (d.details.size() == 10000) {
                SetWindowTextW(d.details_label, L"First 10,000 direct asset references shown.");
                break;
            }
            bool was = old && std::binary_search(old->files.begin(), old->files.end(), id);
            bool is = now && std::binary_search(now->files.begin(), now->files.end(), id);
            auto a = up::find_asset(r.baseline, id), b = up::find_asset(r.current, id);
            std::wstring change = !b ? L"Not in current DAT" : !a ? L"New asset" :
                a->fingerprint != b->fingerprint ? L"Metadata changed" : L"Unchanged asset";
            add({id,0}, was && is ? L"Both" : is ? L"Current" : L"Previous", asset_kind(b ? b : a), id, change, L"");
        }
    }
}
void refresh_rows() {
    auto& d = *dialog;
    d.updating = true;
    ListView_SetItemState(d.main, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    d.visible.clear(); d.assets = choice(d.mode) == 2;
    const int filter = choice(d.status), mode = choice(d.mode);
    auto search = get_text(d.search);
    uint64_t wanted = 0;
    if (search.rfind(L"[&", 0) == 0) {
        auto decoded = chat::decode(core::to_ansi(search));
        auto type = cmap::content_type_for_header(decoded.header);
        if (decoded.ok && type && decoded.primary_id) wanted = (uint64_t(type) << 32) | decoded.primary_id;
    }
    const bool numeric = !search.empty() && search.find_first_not_of(L"0123456789") == std::wstring::npos;
    auto lower = [](std::wstring s) {
        for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
        return s;
    };
    search = lower(search);
    const auto text_match = [&](uint32_t id, const std::wstring& type, const std::wstring& name) {
        return search.empty() || std::to_wstring(id).find(search) != std::wstring::npos ||
            (!numeric && (lower(type).find(search) != std::wstring::npos || lower(name).find(search) != std::wstring::npos));
    };
    const auto status_match = [&](up::Status s) { return !filter || filter == 1 + int(s); };
    if (d.result && d.result->compared) {
        const auto& delta = d.result->delta;
        for (auto status : {up::Status::Added, up::Status::Modified, up::Status::Removed}) {
            if (d.assets) {
                for (size_t i = 0; i < delta.assets.size(); ++i) {
                    const auto& c = delta.assets[i];
                    if (c.status == status && status_match(c.status) &&
                        (wanted ? std::binary_search(c.owners.begin(), c.owners.end(), wanted) :
                         text_match(c.file_id, search.empty() || numeric ? L"" : asset_kind(asset_at(c.file_id)), L"")))
                        d.visible.push_back(i);
                }
            } else {
                for (size_t i = 0; i < delta.objects.size(); ++i) {
                    const auto& c = delta.objects[i];
                    if (c.status == status && status_match(c.status) &&
                        (mode == 1 || (up::chat_header(c.key) && uint32_t(c.key) <= 0xFFFFFFu)) &&
                        (wanted ? c.key == wanted : text_match(uint32_t(c.key),
                          search.empty() || numeric ? L"" : type_for(c.key),
                          search.empty() || numeric ? L"" : current_name(c.key)))) d.visible.push_back(i);
                }
            }
        }
    }
    ListView_SetItemCountEx(d.main, int(d.visible.size()), 0);
    InvalidateRect(d.main, nullptr, TRUE);
    d.updating = false;
    show_details();
    if (d.result && d.result->compared) {
        const auto& r = *d.result;
        size_t added = 0, changed = 0, removed = 0;
        auto count = [&](up::Status s) { if (s == up::Status::Added) ++added; else if (s == up::Status::Modified) ++changed; else ++removed; };
        if (d.assets) for (auto i : d.visible) count(r.delta.assets[i].status);
        else for (auto i : d.visible) count(r.delta.objects[i].status);
        message(L"Showing " + std::to_wstring(d.visible.size()) + L" changes: +" + std::to_wstring(added) +
                L" / ~" + std::to_wstring(changed) + L" / -" + std::to_wstring(removed) +
                L". Metadata/record comparison, not release dates.");
    }
}
void copy_links() {
    auto& d = *dialog;
    const int row = selection(d.main);
    if (!d.result || row < 0 || size_t(row) >= d.visible.size()) return;
    std::wstring links;
    const auto i = d.visible[size_t(row)];
    if (!d.assets) links = link_for(d.result->delta.objects[i].key);
    else {
        const int j = selection(d.detail);
        if (j >= 0 && size_t(j) < d.details.size()) links = link_for(d.details[size_t(j)].key);
        else for (auto key : d.result->delta.assets[i].owners) {
            auto link = link_for(key);
            if (!link.empty()) { if (!links.empty()) links += L"\r\n"; links += link; }
        }
    }
    if (links.empty()) { message(L"No verified item/skin/outfit chat link for this selection."); return; }
    if (!OpenClipboard(d.hwnd)) { message(L"Clipboard is busy."); return; }
    const size_t bytes = (links.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (mem) {
        if (auto p = GlobalLock(mem)) {
            std::memcpy(p, links.c_str(), bytes); GlobalUnlock(mem);
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem)) { ok = true; mem = nullptr; }
        }
        if (mem) GlobalFree(mem);
    }
    CloseClipboard();
    message(ok ? L"Copied chat link(s). Historical or unpublished IDs may not resolve in game." : L"Clipboard copy failed.");
}
void open_file() {
    auto& d = *dialog;
    const int row = selection(d.main);
    if (!d.result || row < 0 || size_t(row) >= d.visible.size() || !g_app || !g_app->dat_loaded) return;
    uint32_t id = 0;
    if (d.assets) id = d.result->delta.assets[d.visible[size_t(row)]].file_id;
    else {
        const int j = selection(d.detail);
        if (j >= 0 && size_t(j) < d.details.size()) id = d.details[size_t(j)].file;
    }
    if (!id) { message(L"Select an asset reference first."); return; }
    const auto a = up::find_asset(d.result->current, id);
    if (!a || g_app->data_gw2.file_info.file_path != d.result->dat_path ||
        !up::matches_asset(g_app->data_gw2, *a)) {
        message(L"Asset is removed or the main browser is not on the captured DAT. Reopen the correct DAT/index."); return;
    }
    cl_open_fid(id);
    // Resolve against the open archive, never the historical Base ID or a
    // suffix match. Filter/select the exact row so preview and list agree.
    const auto base = get_by_base_id(g_app->data_gw2, id);
    if (base) {
        mft::set_filter(g_app->hwnd_list, {base});
        mft::select_row(g_app->hwnd_list, 0);
    }
}
std::filesystem::path choose_path(bool save) {
    wchar_t path[4096]{};
    OPENFILENAMEW ofn{}; ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = dialog->hwnd;
    ofn.lpstrFilter = L"Castlemist update snapshot (*.cmupd)\0*.cmupd\0All files\0*.*\0";
    ofn.lpstrFile = path; ofn.nMaxFile = DWORD(std::size(path)); ofn.lpstrDefExt = L"cmupd";
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? 0 : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return {};
    return path;
}
void enable_controls(bool busy) {
    auto& d = *dialog;
    for (int id : {ChooseBaseline, Capture, Mode, Status, Search, Copy, Open}) EnableWindow(GetDlgItem(d.hwnd, id), !busy);
    EnableWindow(d.baseline, !busy); EnableWindow(d.label, !busy);
    EnableWindow(GetDlgItem(d.hwnd, Save), !busy && d.result != nullptr);
    EnableWindow(GetDlgItem(d.hwnd, Cancel), busy);
}
void capture() {
    auto& d = *dialog;
    if (d.job) return;
    if (!g_app || !g_app->dat_loaded || !g_app->index_loaded) {
        message(L"Open Gw2.dat and its completed current index first (File > Open Index DB). Keep GW2 closed."); return;
    }
    auto dat = g_app->data_gw2.file_info.file_path;
    auto index = std::filesystem::path(db::index_path());
    auto baseline = std::filesystem::path(get_text(d.baseline));
    auto label = core::to_ansi(get_text(d.label));
    d.job = std::make_unique<Job>(); auto* job = d.job.get();
    enable_controls(true); message(L"Capturing current DAT and cntc metadata...");
    try {
        job->thread = std::thread([job, dat, index, baseline, label] {
            try {
                auto r = std::make_shared<Result>(); r->dat_path = dat;
                auto progress = [job](const char* stage, size_t n, size_t total) {
                    std::lock_guard lock(job->mutex);
                    job->progress = wide(stage) + (total ? L" " + std::to_wstring(n) + L" / " + std::to_wstring(total) : L"...");
                };
                if (!baseline.empty()) {
                    progress("Loading baseline", 0, 0);
                    r->baseline = up::load(baseline, &job->cancel);
                    r->compared = true;
                }
                r->current = up::capture(dat, index, label, progress, &job->cancel);
                if (r->compared) {
                    progress("Comparing snapshots", 0, 0);
                    r->delta = up::compare(r->baseline, r->current, &job->cancel);
                }
                job->result = std::move(r);
            } catch (const std::exception& e) { job->error = e.what(); }
            job->done = true;
        });
    } catch (const std::exception& e) { d.job.reset(); enable_controls(false); message(wide(e.what())); }
}
void save() {
    auto& d = *dialog;
    if (d.job || !d.result) return;
    const auto path = choose_path(true);
    if (path.empty()) return;
    auto r = d.result;
    d.job = std::make_unique<Job>(); auto* job = d.job.get(); job->saving = true;
    enable_controls(true); message(L"Saving current snapshot...");
    try {
        job->thread = std::thread([job, path, r] {
            try { up::save(path, r->current, &job->cancel); }
            catch (const std::exception& e) { job->error = e.what(); }
            job->done = true;
        });
    } catch (const std::exception& e) { d.job.reset(); enable_controls(false); message(wide(e.what())); }
}
void poll() {
    auto& d = *dialog;
    if (!d.job) return;
    auto& j = *d.job;
    if (!j.done) {
        std::lock_guard lock(j.mutex);
        if (!j.cancel && !j.progress.empty()) message(j.progress);
        return;
    }
    if (j.thread.joinable()) j.thread.join();
    if (d.closing) { DestroyWindow(d.hwnd); return; }
    std::wstring coverage;
    if (!j.error.empty()) message(L"Tracker: " + wide(j.error));
    else if (j.saving) message(L"Snapshot saved. Select it as baseline after the next GW2 update.");
    else if (j.result) {
        d.result = std::move(j.result);
        refresh_rows();
        const auto& s = d.result->current;
        std::wstring title = L"Game Update Tracker - " + snapshot_title(s);
        if (d.result->compared) title += L" vs " + snapshot_title(d.result->baseline);
        SetWindowTextW(d.hwnd, title.c_str());
        if (!d.result->compared) message(L"Captured " + std::to_wstring(s.assets.size()) + L" File IDs and " +
            std::to_wstring(s.objects.size()) + L" objects. Save current to establish a baseline.");
        const auto& old = d.result->baseline;
        if (s.skipped_records || s.unresolved_refs || s.unclassified_rows || old.skipped_records || old.unresolved_refs || old.unclassified_rows) {
            coverage = L"Capture coverage: current skipped records " + std::to_wstring(s.skipped_records) +
                L", unresolved references " + std::to_wstring(s.unresolved_refs) +
                L", unclassified archive rows " + std::to_wstring(s.unclassified_rows) + L"; baseline skipped " +
                std::to_wstring(old.skipped_records) + L", unresolved " + std::to_wstring(old.unresolved_refs) +
                L", unclassified rows " + std::to_wstring(old.unclassified_rows) +
                L". Some records or links may be missing; apparent removals can be coverage changes.";

        }
    }
    d.job.reset(); enable_controls(false);
    if (!coverage.empty()) MessageBoxW(d.hwnd, coverage.c_str(), L"Tracker coverage", MB_OK | MB_ICONINFORMATION);
}
void layout(int w, int h) {
    auto& d = *dialog;
    auto move = [&](HWND c, int x, int y, int width, int height) { if (c) MoveWindow(c, x,y,width,height,TRUE); };
    auto byid = [&](int id, int x, int y, int width, int height) { move(GetDlgItem(d.hwnd,id),x,y,width,height); };
    move(d.baseline, 100, 10, w-230, 24); byid(ChooseBaseline,w-120,10,110,24);
    move(d.label,100,42,200,24); byid(Capture,310,42,145,24); byid(Save,465,42,130,24); byid(Cancel,605,42,85,24);
    move(d.mode,10,77,220,180); move(d.status,240,77,130,180); move(d.search,380,77,w-390,24);
    const int main_h = std::max(145, (h-165)*3/5);
    move(d.main,10,110,w-20,main_h);
    move(d.details_label,10,117+main_h,w-20,22);
    move(d.detail,10,141+main_h,w-20,std::max(60,h-main_h-207));
    byid(Copy,10,h-59,140,26); byid(Open,160,h-59,140,26);
    move(d.message,10,h-28,w-20,22);
}
LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE: if (dialog) layout(LOWORD(lp),HIWORD(lp)); return 0;
    case WM_GETMINMAXINFO: {
        auto p = reinterpret_cast<MINMAXINFO*>(lp); p->ptMinTrackSize = {800, 560}; return 0;
    }
    case WM_COMMAND:
        if (!dialog) break;
        switch (LOWORD(wp)) {
        case ChooseBaseline: { auto p = choose_path(false); if (!p.empty()) SetWindowTextW(dialog->baseline,p.c_str()); return 0; }
        case Capture: capture(); return 0;
        case Save: save(); return 0;
        case Mode: case Status: if (HIWORD(wp)==CBN_SELCHANGE && !dialog->job) refresh_rows(); return 0;
        case Search: if (HIWORD(wp)==EN_CHANGE && !dialog->job) refresh_rows(); return 0;
        case Copy: copy_links(); return 0;
        case Open: open_file(); return 0;
        case Cancel: if (dialog->job) { dialog->job->cancel=true; message(L"Cancelling after the current read..."); } return 0;
        }
        break;
    case WM_NOTIFY: if (dialog) {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr->hwndFrom == dialog->main) {
            if (hdr->code == LVN_GETDISPINFOW) {
                auto* disp = reinterpret_cast<NMLVDISPINFOW*>(lp);
                if ((disp->item.mask & LVIF_TEXT) && disp->item.pszText && disp->item.cchTextMax > 0) {
                    auto s = cell(size_t(disp->item.iItem), disp->item.iSubItem);
                    lstrcpynW(disp->item.pszText,s.c_str(),disp->item.cchTextMax);
                }
                return 0;
            }
            if ((hdr->code == LVN_ITEMCHANGED || hdr->code == LVN_ODSTATECHANGED) && !dialog->updating) { show_details(); return 0; }
            if (hdr->code == NM_DBLCLK && dialog->assets && !dialog->job) { open_file(); return 0; }
        } else if (hdr->hwndFrom == dialog->detail && hdr->code == NM_DBLCLK && !dialog->job) {
            if (dialog->assets) copy_links(); else open_file(); return 0;
        }
        break;
    }
    case WM_TIMER: if (wp == kPoll && dialog) { poll(); return 0; } break;
    case WM_CLOSE:
        if (dialog && dialog->job) { dialog->closing=true; dialog->job->cancel=true; message(L"Cancelling before close..."); return 0; }
        DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        KillTimer(hwnd,kPoll);
        dialog.reset(); // joins worker before destruction; no posted messages to stale HWND
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
} // namespace

void open_update_tracker(HWND owner) {
    if (dialog) { SetForegroundWindow(dialog->hwnd); return; }
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{}; wc.lpfnWndProc=proc; wc.hInstance=g_hinstance;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1);
        wc.lpszClassName=kClass;
        if (!RegisterClassW(&wc)) return;
        registered=true;
    }
    HWND wnd=CreateWindowExW(WS_EX_TOOLWINDOW,kClass,L"Game Update Tracker",WS_OVERLAPPEDWINDOW,
                          CW_USEDEFAULT,CW_USEDEFAULT,1060,740,owner,nullptr,g_hinstance,nullptr);
    if (!wnd) return;
    dialog = std::make_unique<Dialog>(); auto& d=*dialog; d.hwnd=wnd;
    auto mk = [&](const wchar_t* cls,const wchar_t* text,DWORD style,int x,int y,int w,int h,int id=0) {
        HWND c=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,x,y,w,h,d.hwnd,
                             reinterpret_cast<HMENU>(INT_PTR(id)),g_hinstance,nullptr);
        SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        return c;
    };
    mk(L"STATIC",L"Baseline file:",0,10,14,88,20);
    d.baseline=mk(L"EDIT",L"",WS_BORDER|ES_AUTOHSCROLL,100,10,700,24);
    mk(L"BUTTON",L"Browse...",BS_PUSHBUTTON,810,10,100,24,ChooseBaseline);
    mk(L"STATIC",L"Build label:",0,10,46,88,20);
    d.label=mk(L"EDIT",L"",WS_BORDER|ES_AUTOHSCROLL,100,42,200,24);
    SendMessageW(d.label,EM_SETLIMITTEXT,80,0);
    mk(L"BUTTON",L"Capture / Compare",BS_PUSHBUTTON,310,42,145,24,Capture);
    mk(L"BUTTON",L"Save current...",BS_PUSHBUTTON,465,42,130,24,Save);
    mk(L"BUTTON",L"Cancel",BS_PUSHBUTTON,605,42,85,24,Cancel);
    d.mode=mk(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL,10,77,220,180,Mode);
    for (auto s : {L"Content: chat-link types", L"Content: all types", L"Assets: File IDs"}) SendMessageW(d.mode,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
    SendMessageW(d.mode,CB_SETCURSEL,0,0);
    d.status=mk(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL,240,77,130,180,Status);
    for (auto s : {L"All changes", L"Added", L"Modified", L"Removed"}) SendMessageW(d.status,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
    SendMessageW(d.status,CB_SETCURSEL,0,0);
    d.search=mk(L"EDIT",L"",WS_BORDER|ES_AUTOHSCROLL,380,77,190,24,Search);
    SendMessageW(d.search,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Filter ID, type, cached name or paste a chat link"));
    d.main=mk(WC_LISTVIEWW,L"",WS_BORDER|LVS_REPORT|LVS_SINGLESEL|LVS_OWNERDATA|LVS_SHOWSELALWAYS,10,110,900,350,MainList);
    ListView_SetExtendedListViewStyle(d.main,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_GRIDLINES);
    lv_add_col(d.main,0,L"Change",90); lv_add_col(d.main,1,L"Type",120); lv_add_col(d.main,2,L"ID",100);
    lv_add_col(d.main,3,L"Cached name / Base ID",230); lv_add_col(d.main,4,L"Reason / Owners",230); lv_add_col(d.main,5,L"Chat link (first)",180);
    d.details_label=mk(L"STATIC",L"Select a change to see direct references / chat links.",0,10,467,900,22);
    d.detail=mk(WC_LISTVIEWW,L"",WS_BORDER|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,10,491,900,125,DetailList);
    ListView_SetExtendedListViewStyle(d.detail,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_GRIDLINES);
    lv_add_col(d.detail,0,L"Referenced",95); lv_add_col(d.detail,1,L"Type",120); lv_add_col(d.detail,2,L"ID",100);
    lv_add_col(d.detail,3,L"Details",400); lv_add_col(d.detail,4,L"Chat link",180);
    mk(L"BUTTON",L"Copy chat link(s)",BS_PUSHBUTTON,10,625,140,26,Copy);
    mk(L"BUTTON",L"Open asset",BS_PUSHBUTTON,160,625,140,26,Open);
    d.message=mk(L"STATIC",L"First capture: leave baseline blank, label build (optional), capture and save. Close GW2 before capture.",SS_LEFT,10,660,900,22);
    RECT rc{}; GetClientRect(d.hwnd,&rc); layout(rc.right,rc.bottom);
    enable_controls(false);
    if (!SetTimer(d.hwnd,kPoll,200,nullptr)) { DestroyWindow(d.hwnd); return; }
    ShowWindow(d.hwnd,SW_SHOW);
}
void close_update_tracker() { if (dialog && dialog->hwnd) DestroyWindow(dialog->hwnd); }
} // namespace castlemist::ui

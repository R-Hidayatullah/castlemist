/// A separate process owns this window and bgfx's single device. The browser
/// keeps its own archive selection, camera, animation and rendering device.
#include "detail/app_state.h"
#include "detail/model_renderer_window.h"
#include "castlemist/core/text.h"
#include "castlemist/format/wic_image.h"
#include "castlemist/render/gw2bgfx_view.h"
#include "castlemist/render/path_trace.h"

#include <algorithm>
#include <cmath>
#include <commdlg.h>
#include <cwchar>
#include <mutex>
#include <thread>
#include <windowsx.h>

namespace castlemist::ui {
namespace {
namespace view = gw2bgfxview;
using std::to_wstring;
constexpr wchar_t windowClass[] = L"CastlemistModelRenderer";
constexpr wchar_t surfaceClass[] = L"CastlemistModelSurface";
enum Control { Kind = 100, Input, Load, Trace, Samples, Reset, Save, Status };
enum Timer { Start = 1, Progress, Effects };
constexpr int sampleCounts[] = {8, 32, 128};

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), result.data(), size);
    return result;
}

// A job owns one frozen frame. Only the latest complete pass waits for the UI.
// Destroying worker first requests cancellation and joins before releasing data.
struct Job {
    std::mutex lock;
    std::vector<uint32_t> ready;
    std::string error;
    int pass = 0;
    std::jthread worker;

    Job(const pathtrace::Mesh& mesh, pathtrace::Frame frame, int samples)
        : worker([this, &mesh, frame = std::move(frame), samples](std::stop_token stop) {
            std::string failure;
            try {
                failure = pathtrace::render(mesh, frame, samples, stop, [&](int n, const auto& image) {
                    std::lock_guard guard(lock);
                    ready = image;
                    pass = n;
                });
            } catch (const std::exception& ex) {
                failure = ex.what();
            }
            if (!failure.empty()) {
                std::lock_guard guard(lock);
                error = std::move(failure);
            }
        }) {}
};

struct Renderer {
    Gw2Dat dat;
    HWND window{}, surface{}, kind{}, input{}, load{}, trace{}, samples{}, reset{}, save{}, status{};
    RECT viewport{};
    POINT last{};
    uint32_t base = 0;
    std::wstring label;
    pathtrace::Mesh mesh;
    std::vector<uint32_t> image;
    std::unique_ptr<Job> job;

    bool tracing() const { return SendMessageW(trace, BM_GETCHECK, 0, 0) == BST_CHECKED; }
    int quality() const { return sampleCounts[std::clamp<int>(SendMessageW(samples, CB_GETCURSEL, 0, 0), 0, 2)]; }
    void message(const std::wstring& text) { SetWindowTextW(status, text.c_str()); }
    int width() const { return viewport.right - viewport.left; }
    int height() const { return viewport.bottom - viewport.top; }

    void createControls() {
        auto control = [&](const wchar_t* cls, const wchar_t* text, int id, DWORD flags) {
            auto h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | flags,
                0, 0, 0, 0, window, reinterpret_cast<HMENU>(INT_PTR(id)), g_hinstance, nullptr);
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), FALSE);
            return h;
        };
        kind = control(L"COMBOBOX", L"", Kind, CBS_DROPDOWNLIST);
        for (auto text : {L"Base ID", L"File ID"}) SendMessageW(kind, CB_ADDSTRING, 0, LPARAM(text));
        SendMessageW(kind, CB_SETCURSEL, 0, 0);
        input = control(L"EDIT", L"", Input, WS_BORDER | ES_AUTOHSCROLL);
        SendMessageW(input, EM_SETLIMITTEXT, 64, 0);
        SendMessageW(input, EM_SETCUEBANNER, TRUE, LPARAM(L"Model ID"));
        load = control(L"BUTTON", L"Render", Load, BS_DEFPUSHBUTTON);
        trace = control(L"BUTTON", L"Path tracing", Trace, BS_AUTOCHECKBOX | BS_PUSHLIKE);
        SendMessageW(trace, BM_SETCHECK, BST_CHECKED, 0);
        samples = control(L"COMBOBOX", L"", Samples, CBS_DROPDOWNLIST);
        for (int n : sampleCounts)
            SendMessageW(samples, CB_ADDSTRING, 0, LPARAM((to_wstring(n) + L" samples").c_str()));
        SendMessageW(samples, CB_SETCURSEL, 1, 0);
        reset = control(L"BUTTON", L"Reset view", Reset, 0);
        save = control(L"BUTTON", L"Save PNG...", Save, 0);
        EnableWindow(save, FALSE);
        EnableWindow(reset, FALSE);
        status = control(L"STATIC", L"", Status, SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX);
        surface = CreateWindowW(surfaceClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0,
                                window, nullptr, g_hinstance, nullptr);
    }

    void stop() {
        for (auto timer : {Start, Progress, Effects}) KillTimer(window, timer);
        job.reset();
        image.clear();
        ShowWindow(surface, SW_SHOWNA);
    }

    void refresh() {
        stop();
        InvalidateRect(surface, nullptr, FALSE);
        EnableWindow(samples, tracing());
        EnableWindow(save, base && (!tracing() || mesh.empty()));
        EnableWindow(reset, base != 0);
        if (!base || IsIconic(window)) return;
        if (tracing() && !mesh.empty()) {
            message(label + L"    |    Game 1:1    |    Waiting for camera");
            if (GetCapture() != window) SetTimer(window, Start, 200, nullptr);
        } else {
            message(label + (tracing() ? L"    |    Game 1:1 only. No opaque triangles to trace."
                                       : L"    |    Game 1:1    |    Drag to orbit, scroll to zoom"));
            if (view::uses_shader_time()) SetTimer(window, Effects, 33, nullptr);
        }
    }

    // Wrap the toolbar on smaller screens and at large interface font sizes.
    void layout() {
        RECT client{};
        GetClientRect(window, &client);
        int x = 10, y = 8;
        const int h = kToolbarHeight;
        auto place = [&](HWND control, int units, bool combo = false) {
            const int w = MulDiv(units, h, 28);
            if (x > 10 && x + w + 10 > client.right) { x = 10; y += h + 6; }
            MoveWindow(control, x, y, w, combo ? 6*h : h, TRUE);
            x += w + 8;
        };
        place(kind, 100, true);
        place(input, 152);
        place(load, 82);
        place(trace, 120);
        place(samples, 130, true);
        place(reset, 104);
        place(save, 112);
        viewport = {0, y + h + 8, client.right, client.bottom - kStatusBarHeight - 4};
        MoveWindow(status, 10, viewport.bottom, client.right - 20, kStatusBarHeight, TRUE);
        if (width() > 0 && height() > 0) {
            MoveWindow(surface, 0, viewport.top, width(), height(), TRUE);
            refresh();
        }
    }

    void loadModel() {
        wchar_t text[65]{};
        GetWindowTextW(input, text, int(std::size(text)));
        const auto id = parse_manifest_id(text);
        const bool file = SendMessageW(kind, CB_GETCURSEL, 0, 0) == 1;
        const auto requested = resolve_model_base(dat, id, file);
        if (!requested) {
            MessageBoxW(window, L"Enter a positive File ID or Base ID present in this archive.",
                        L"Model not found", MB_ICONWARNING);
            SetFocus(input);
            return;
        }
        if (id.field != IdField::Any) {
            SendMessageW(kind, CB_SETCURSEL, id.field == IdField::File, 0);
            SetWindowTextW(input, to_wstring(id.value).c_str());
        }
        stop();
        base = 0;
        message(L"Loading Game 1:1 shaders...");
        UpdateWindow(status);
        auto old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        std::string error;
        try {
            if (view::set_trace_model(dat, requested - 1, mesh, error)) {
                base = requested;
                label = L"Base ID " + to_wstring(base);
                const auto aliases = get_by_file_id(dat, base);
                if (!aliases.empty()) label += L"    |    File ID " + to_wstring(aliases.front());
                if (aliases.size() > 1) label += L", " + to_wstring(aliases[1]);
            }
        } catch (const std::exception& ex) {
            view::clear_model();
            error = ex.what();
        }
        SetCursor(old);
        if (!base) message(L"Cannot render base " + to_wstring(requested) + L". " + wide(error));
        refresh();
    }

    void failed(const std::wstring& reason) {
        SendMessageW(trace, BM_SETCHECK, BST_UNCHECKED, 0);
        refresh();
        message(L"Showing Game 1:1. " + reason);
    }

    void start() {
        KillTimer(window, Start);
        if (!base || !tracing() || IsIconic(window) || GetCapture() == window) return;
        pathtrace::Frame frame;
        if (!view::capture_trace_frame(frame) || frame.width != width() || frame.height != height())
            return failed(L"Could not capture the shader frame for tracing.");
        message(label + L"    |    Tracing " + to_wstring(mesh.size()) + L" triangles...");
        try {
            job = std::make_unique<Job>(mesh, std::move(frame), quality());
            SetTimer(window, Progress, 60, nullptr);
        } catch (const std::exception& ex) {
            failed(wide(ex.what()));
        }
    }

    void poll() {
        if (!job) return;
        int pass;
        std::string error;
        {
            std::lock_guard guard(job->lock);
            error = job->error;
            if (error.empty() && job->ready.empty()) return;
            pass = job->pass;
            image.swap(job->ready);
            job->ready.clear();
        }
        if (!error.empty()) return failed(wide(error));
        ShowWindow(surface, SW_HIDE);
        InvalidateRect(window, &viewport, FALSE);
        EnableWindow(save, TRUE);
        message(label + L"    |    Game 1:1 + CPU path tracing    |    " +
                to_wstring(pass) + L" / " + to_wstring(quality()) + L" samples");
        if (pass == quality()) {
            KillTimer(window, Progress);
            job.reset();
        }
    }

    void saveImage() {
        wchar_t path[MAX_PATH]{};
        std::swprintf(path, MAX_PATH, L"model-%u.png", base);
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = window;
        dialog.lpstrFile = path;
        dialog.nMaxFile = MAX_PATH;
        dialog.lpstrFilter = L"PNG image\0*.png\0";
        dialog.lpstrDefExt = L"png";
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&dialog)) return;
        pathtrace::Frame raster;
        bool ok = !image.empty() ? wic::save_opaque_png(path, width(), height(), image)
            : view::capture_trace_frame(raster) &&
              wic::save_opaque_png(path, raster.width, raster.height, std::move(raster.bgra));
        if (!ok) MessageBoxW(window, L"Could not save the image.", L"Save PNG", MB_ICONERROR);
    }
};

LRESULT CALLBACK surfaceProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: return HTTRANSPARENT; // parent handles both views identically
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(hwnd, &paint);
        view::render();
        EndPaint(hwnd, &paint);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK rendererProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto state = reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(state));
    }
    auto* state = reinterpret_cast<Renderer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!state) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& r = *state;
    switch (msg) {
    case WM_CREATE:
        r.window = hwnd;
        r.createControls();
        return r.surface ? 0 : -1;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {540, 420};
        return 0;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) r.stop();
        else r.layout();
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN: {
        const auto dc = reinterpret_cast<HDC>(wp);
        auto color = (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) ? kColPanel : kColBg;
        SetBkColor(dc, color);
        SetTextColor(dc, kColText);
        return LRESULT(theme_brush(color));
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case Load: r.loadModel(); return 0;
        case Trace: r.refresh(); return 0;
        case Samples:
            if (HIWORD(wp) == CBN_SELCHANGE) r.refresh();
            return 0;
        case Reset: view::reset_trace_view(r.mesh); r.refresh(); return 0;
        case Save: r.saveImage(); return 0;
        }
        break;
    case WM_TIMER:
        if (wp == Start) r.start();
        if (wp == Progress) r.poll();
        if (wp == Effects) InvalidateRect(r.surface, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        const POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (r.base && PtInRect(&r.viewport, point)) {
            SetFocus(hwnd);
            SetCapture(hwnd);
            r.last = point;
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (GetCapture() == hwnd) {
            const POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            view::orbit((point.x - r.last.x) * .01f, (point.y - r.last.y) * .01f);
            r.last = point;
            r.refresh();
        }
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        if (r.base) r.refresh();
        return 0;
    case WM_MOUSEWHEEL:
        if (r.base) {
            view::zoom(std::pow(.9f, float(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA));
            r.refresh();
        }
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        auto dc = BeginPaint(hwnd, &paint);
        FillRect(dc, &paint.rcPaint, theme_brush(kColBg));
        if (!r.image.empty() && r.image.size() == size_t(r.width()) * r.height()) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = r.width();
            info.bmiHeader.biHeight = -r.height();
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            SetDIBitsToDevice(dc, 0, r.viewport.top, r.width(), r.height(), 0, 0, 0, r.height(),
                              r.image.data(), &info, DIB_RGB_COLORS);
        }
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_DESTROY:
        r.job.reset();
        view::shutdown();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

void launch_model_renderer(HWND owner) {
    if (!g_app->dat_loaded) do_open_file(owner);
    if (!g_app->dat_loaded) return;
    std::wstring selection;
    if (g_app->has_loaded_entry && g_app->current_entry.kind == PreviewKind::Model &&
        g_app->current_mft_index < g_app->data_gw2.mft_data_list.size())
        selection = L"base:" + to_wstring(g_app->current_mft_index + 1);

    wchar_t exe[32768]{};
    const auto length = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    const auto archive = wide(g_app->data_gw2.file_info.file_path);
    const auto schema = wide(tpl::source_path());
    auto command = L"\"" + std::wstring(exe) + L"\" --model-renderer \"" + archive +
                   L"\" \"" + selection + L"\" \"" + schema + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!length || length >= std::size(exe) ||
        !CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        MessageBoxW(owner, L"Could not open a separate renderer window.", L"Model Renderer", MB_ICONERROR);
        return;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

int run_model_renderer(int show, int argc, wchar_t** argv) {
    if (!view::available() || argc < 3) {
        MessageBoxW(nullptr, L"Model Renderer requires a Game 1:1 build and a path to Gw2.dat.",
                    L"Model Renderer", MB_ICONERROR);
        return 1;
    }
    Renderer r;
    WNDCLASSW wc{};
    wc.lpszClassName = surfaceClass;
    wc.hInstance = g_hinstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = surfaceProc;
    if (!RegisterClassW(&wc)) return 1;
    wc.lpszClassName = windowClass;
    wc.hIcon = LoadIconW(g_hinstance, MAKEINTRESOURCEW(1));
    wc.lpfnWndProc = rendererProc;
    if (!RegisterClassW(&wc)) return 1;
    HWND hwnd = CreateWindowW(windowClass, L"Model Renderer  |  Game 1:1  |  castlemist",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1040, 780,
        nullptr, nullptr, g_hinstance, &r);
    if (!hwnd) return 1;
    r.message(L"Opening archive...");
    refresh_theme(hwnd);
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    try {
        load_dat_file(r.dat, core::to_ansi(argv[2]));
        std::string error;
        if (argc > 4 && *argv[4] && !tpl::load_from_file(core::to_ansi(argv[4]), error))
            throw std::runtime_error(error);
        if (!tpl::get_or_auto_load())
            throw std::runtime_error("Load gw2_packfile.json in the browser before opening Model Renderer.");
        if (!view::initialize(r.surface)) throw std::runtime_error(view::last_status());
    } catch (const std::exception& ex) {
        MessageBoxA(hwnd, ex.what(), "Model Renderer", MB_ICONERROR);
        DestroyWindow(hwnd);
        return 1;
    }
    r.message(L"Enter a model ID and press Enter. Drag to orbit, scroll to zoom.");
    InvalidateRect(r.surface, nullptr, FALSE);
    if (argc > 3 && *argv[3]) {
        SetWindowTextW(r.input, argv[3]);
        r.loadModel();
    }
    SetFocus(r.input);
    SendMessageW(r.input, EM_SETSEL, 0, -1);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd == r.input) {
            r.loadModel();
            continue;
        }
        if (IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return int(msg.wParam);
}
} // namespace castlemist::ui

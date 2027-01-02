/// Startup and embedded assets for castlemist.exe --web.
#include "browser.h"
#include "resource.h"
#include "castlemist/core/text.h"
#include "castlemist/format/struct_template.h"

#include <windows.h>
#include <shellapi.h>
#include <cstdio>

namespace castlemist::web {
namespace {
constexpr char usage[] = "Usage: castlemist.exe --web [Gw2.dat] [--index index.db] [--template gw2_packfile.json] "
                         "[--port 8080] [--open] [--bind private-ipv4] [--wiki] "
                         "[--local-dat Local.dat | --no-local-dat] [--wiki-api]";

std::string_view resource(LPCWSTR name, LPCWSTR type = RT_RCDATA) {
    const auto info = FindResourceW(nullptr, name, type);
    if (!info) throw std::runtime_error("Web resources missing. Rebuild with windres.");
    auto data = LockResource(LoadResource(nullptr, info));
    return {static_cast<const char*>(data), SizeofResource(nullptr, info)};
}

Response route(Browser& browser, const std::string& path, Query query) {
    if (path == "/") return Response::text("text/html; charset=utf-8", resource(L"WEB_HTML"));
    if (path == "/wiki") return Response::text("text/html; charset=utf-8", resource(L"WIKI_HTML"));
    if (path == "/wiki.css") return Response::text("text/css", resource(L"WIKI_CSS"));
    if (path == "/wiki.js") return Response::text("text/javascript", resource(L"WIKI_JS"));
    if (path == "/media.js") return Response::text("text/javascript", resource(L"WEB_MEDIA_JS"));
    if (path == "/peaks.svg") return Response::text("image/svg+xml", resource(L"WIKI_PEAKS"));
    if (path == "/browser.css") return Response::text("text/css", resource(L"WEB_CSS"));
    if (path == "/browser.js") return Response::text("text/javascript", resource(L"WEB_JS"));
    if (path == "/model.js") return Response::text("text/javascript", resource(L"WEB_MODEL_JS"));
    if (path == "/pimg.js") return Response::text("text/javascript", resource(L"WEB_PIMG_JS"));
    if (path == "/bootstrap.min.css") return Response::text("text/css", resource(L"WEB_BOOTSTRAP"));
    if (path == "/icons.svg") return Response::text("image/svg+xml", resource(L"WEB_ICONS"));
    if (path == "/logo.png") {
        // The app icon already contains a 64-pixel PNG.
        auto group = resource(MAKEINTRESOURCEW(IDI_APPICON), RT_GROUP_ICON);
        auto directory = reinterpret_cast<PBYTE>(const_cast<char*>(group.data()));
        auto id = LookupIconIdFromDirectoryEx(directory, TRUE, 64, 64, LR_DEFAULTCOLOR);
        return Response::text("image/png", resource(MAKEINTRESOURCEW(id), RT_ICON));
    }
    return browser.handle(path, std::move(query));
}

} // namespace

int run(int argc, wchar_t** argv) {
    // WinMain normally has no terminal. Leave redirected pipes intact for
    // scripts, and give interactive launches their own closeable console.
    const auto output = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    if (output != FILE_TYPE_PIPE && output != FILE_TYPE_DISK && AllocConsole()) {
        SetConsoleTitleW(L"Castlemist web server");
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
    bool launch = false;
    try {
        std::wstring archive, index, bind_ip, schema;
        WikiOptions wiki;
        bool open_wiki = false;
        uint16_t port = 8080;
        for (int i = 2; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (arg == L"--open") launch = true;
            else if (arg == L"--wiki") open_wiki = true;
            else if (arg == L"--wiki-api") wiki.supplement = true;
            else if (arg == L"--local-dat" && i + 1 < argc && wiki.use_local) wiki.local = argv[++i];
            else if (arg == L"--no-local-dat" && wiki.local.empty()) wiki.use_local = false;
            else if (arg == L"--bind" && i + 1 < argc) bind_ip = argv[++i];
            else if (arg == L"--index" && i + 1 < argc) index = argv[++i];
            else if (arg == L"--template" && i + 1 < argc) schema = argv[++i];
            else if (arg == L"--port" && i + 1 < argc) {
                std::wstring value = argv[++i];
                if (value.empty() || value.size() > 5 ||
                    value.find_first_not_of(L"0123456789") != value.npos || std::stoul(value) > 65535)
                    throw std::runtime_error("Port must be between 0 and 65535.");
                port = uint16_t(std::stoul(value));
            } else if (arg == L"--help") {
                std::puts(usage);
                return 0;
            } else if (!arg.starts_with(L"-") && archive.empty()) archive = arg;
            else throw std::runtime_error(usage);
        }
        resource(L"WEB_HTML");
        if (!schema.empty()) {
            std::string error;
            if (!tpl::load_from_file(core::to_ansi(schema), error)) throw std::runtime_error(error);
        }
        std::fprintf(stderr, "Loading the archive and available index...\n");
        Browser browser(archive, index, std::move(wiki));
        serve(bind_ip, port, [&](const auto& path, Query query) {
            return route(browser, path, std::move(query));
        }, [&](const std::string& url) {
            const auto start = open_wiki ? url + "wiki" : url;
            std::printf("%s\n", start.c_str());
            std::fflush(stdout);
            if (!bind_ip.empty())
                std::fprintf(stderr, "Keep this link private. Use HTTP only on a trusted network.\n");
            std::fprintf(stderr, "Read-only. Close this window or press Ctrl+C to stop.\n");
            if (launch) ShellExecuteA(nullptr, "open", start.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
        return 0;
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        if (launch) MessageBoxA(nullptr, ex.what(), "Castlemist web server", MB_ICONERROR);
        return 1;
    }
}

} // namespace castlemist::web

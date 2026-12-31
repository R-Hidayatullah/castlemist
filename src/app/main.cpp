/// @file
/// @brief Process entry point.
///
/// Web mode skips the desktop shell. Only a model request starts a graphics device.

#include <windows.h>
#include <shellapi.h>
#include <cwchar>

#include "castlemist/ui/application.h"
#include "web/http.h"

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show_command) {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 2 && std::wcscmp(argv[1], L"--web") == 0) {
        int result = castlemist::web::run(argc, argv);
        LocalFree(argv);
        return result;
    }
    LocalFree(argv);
    return castlemist::ui::run(instance, show_command);
}

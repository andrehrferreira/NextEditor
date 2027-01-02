#include "browser/browser.h"
#include "app/app.h"
#include "platform/host.h"
#include "platform/process.h"
#include "update/update.h"
#include <cwctype>
#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#else
#include <cstdlib>
#include <unistd.h>
#endif

namespace next::browser {
namespace {

namespace fs = std::filesystem;

/// The program goes on when this editor closes.
bool Start(const fs::path& program, const wchar_t* arguments) {
#ifdef _WIN32
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", program.c_str(), arguments, nullptr, SW_SHOWNORMAL)) > 32;
#else
    (void)arguments;
    return OpenProgram(program, {});
#endif
}

fs::path OwnBridge() { return OwnProgram().parent_path() / kProgram; }

} // namespace

bool IsConnected() {
#ifdef _WIN32
    WIN32_FIND_DATAW pipe{};
    const HANDLE search = FindFirstFileW(L"\\\\.\\pipe\\*", &pipe);
    if (search == INVALID_HANDLE_VALUE) return false;
    const std::wstring wanted = fs::path(kPipe).wstring();
    bool isThere = false;
    do {
        const std::wstring_view name = pipe.cFileName;
        isThere = name.starts_with(wanted) && name.size() > wanted.size() && iswdigit(name[wanted.size()]);
    } while (!isThere && FindNextFileW(search, &pipe));
    FindClose(search);
    return isThere;
#else
    fs::path dir;
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) dir = fs::path(xdg) / "nexteditor";
    else dir = fs::path("/tmp") / ("nexteditor-" + std::to_string(::getuid()));
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.starts_with(kPipe) && name.ends_with(".sock")) return true;
    }
    return false;
#endif
}

void Connect(App& app) {
    if (IsConnected()) return app.Notify(LogLevel::Info, "Browser", "Chrome is connected. Its extension has the settings and the log");
    if (app.host.IsHidden()) return app.Notify(LogLevel::Warning, "Browser", "Chrome is not connected");
    if (!Start(OwnBridge(), L"")) app.Notify(LogLevel::Error, "Browser", "nextbrowser.exe did not start. It is beside the editor");
}

void Refresh(const App& app) {
    std::error_code problem;
    const fs::path kept = Folder() / kProgram, own = OwnBridge();
    if (app.host.IsHidden() || AppFolder().empty() || !fs::exists(kept, problem) || !fs::exists(own, problem)) return;
    if (LastChange(own.parent_path()) > LastChange(Folder())) Start(own, L"--refresh");
}

} // namespace next::browser

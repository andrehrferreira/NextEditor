#include "nexthost/keep/keeper.h"
#include "nexthost/models/address.h"
#include "nexthost/places.h"
#include "nexthost/server.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/web_send.h"
#include "settings/settings.h"
#include <cstdlib>
#include <cwchar>
#include <optional>
#include <thread>
#include <windows.h>

#include <shellapi.h>

/// nexthost.exe: the one program of the editor that is alive while no window is. A window starts it.
///
///   --store <folder>       folder of what the editor remembers; without it, the one of the person
///   --editor <program>     the editor whose windows it serves; without it, the one beside this program
///   --set <name>=<value>   a setting for this time
///   --models <port>        is only the address of nexthost/models/address.h, on this port if it is free, 0 for any
///   --keep <name>          keeps one program for the windows instead (nexthost/keep/keeper.h), for --idle seconds without one
///
/// For checks:
///   --owner <process>      ends with this process, and takes the windows that nobody sees
///   --hidden               nothing that it starts shows itself
///   --idle <seconds>       how long it stays when nothing needs it
///   --break <file>         breaks for real when this file is there, for the report of it
///   --openrouter <address> stands for OpenRouter, on this computer
///   --late <seconds>       the address for the models of others opens that much later
///   --sign-in <key>        writes the start with Windows in this key of the registry, one under kChecksKey
///   --router <address>     stands for the router of the person. A check without it has none
///   --claude <file>        stands for Claude Code, for the assistant. A check without it has none
namespace {

namespace fs = std::filesystem;

constexpr int kWrongUse = 2, kIsNotFirst = 3;
constexpr std::wstring_view kChecksKey = L"Software\\NextEditor checks\\";
constexpr DWORD kLooksForBreak = 50; // milliseconds

struct Arguments {
    next::HostServer::Options host;
    std::vector<std::string> forced;
    std::string crashReport, keeps;
    fs::path log, breaksAt;
    std::string openRouter = next::models::kOpenRouter;
    std::optional<std::string> router;
    int modelsPort = -1;
    double late = 0;
    bool isUnderstood = true;
};

Arguments Parse() {
    Arguments arguments;
    int count = 0;
    wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i < count && arguments.isUnderstood; ++i) {
        const std::wstring_view name = values[i];
        if (name == L"--hidden") {
            arguments.host.isHidden = true;
            continue;
        }
        if (name.empty()) continue; // a report of a crash has the folder that was open at its end, and the host has none
        if (++i >= count) {
            arguments.isUnderstood = false;
            break;
        }
        const fs::path value = values[i];
        const std::u8string letters = value.u8string();
        const std::string text(letters.begin(), letters.end());
        if (name == L"--store") arguments.host.store = fs::absolute(value);
        else if (name == L"--editor") arguments.host.editor = fs::absolute(value);
        else if (name == L"--owner") arguments.host.owner = std::wcstoul(values[i], nullptr, 10);
        else if (name == L"--idle") arguments.host.idle = std::wcstod(values[i], nullptr);
        else if (name == L"--keep") arguments.keeps = text;
        else if (name == L"--set") arguments.forced.push_back(text);
        else if (name == L"--crash-report") arguments.crashReport = text;
        else if (name == L"--log") arguments.log = value;
        else if (name == L"--break") arguments.breaksAt = fs::absolute(value);
        else if (name == L"--models") arguments.modelsPort = static_cast<int>(std::wcstoul(values[i], nullptr, 10) & 0xFFFF);
        else if (name == L"--openrouter") arguments.openRouter = text;
        else if (name == L"--late") arguments.late = std::wcstod(values[i], nullptr);
        else if (name == L"--sign-in") arguments.host.signIn = values[i];
        else if (name == L"--router") arguments.router = text;
        else if (name == L"--claude") arguments.host.claude = fs::absolute(value);
        else arguments.isUnderstood = false;
    }
    LocalFree(values);
    return arguments;
}

/// The settings are read as the editor does, without the shortcuts, which only the editor knows.
bool PrepareSettings(const Arguments& arguments) {
    next::Settings& settings = next::GetSettings();
    if (!settings.Declare(next::OwnProgram().parent_path() / next::nexthost::kDefaults).empty()) return false;
    settings.Open(arguments.host.store / "settings.json", {});
    for (const std::string& assignment : arguments.forced) settings.Force(assignment);
    return true;
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    Arguments arguments = Parse();
    if (!arguments.crashReport.empty()) return next::WriteCrashReport(arguments.crashReport, arguments.log, {}, {});
    const wchar_t* data = _wgetenv(L"APPDATA");
    const fs::path ofPerson = data ? fs::path(data) / "NextEditor" : fs::path();
    next::HostServer::Options& host = arguments.host;
    const bool isCheck = host.isHidden || host.owner;
    if (host.store.empty() && !isCheck) host.store = ofPerson;
    // A check never has to do with what the person has, not even by mistake.
    if (!arguments.isUnderstood || host.store.empty() || (isCheck && next::HostIdOf(host.store) == next::HostIdOf(ofPerson))) return kWrongUse;
    if (!host.signIn.empty() && (!isCheck || !host.signIn.starts_with(kChecksKey))) return kWrongUse;
    // The key goes to another address only in a check, and there it is not the one of the person.
    if (arguments.openRouter != next::models::kOpenRouter && (!isCheck || !next::IsOwnComputer(arguments.openRouter))) return kWrongUse;
    if (arguments.router && (!isCheck || !next::IsOwnComputer(*arguments.router))) return kWrongUse;
    if (!host.claude.empty() && !isCheck) return kWrongUse;
    // Without a stand-in a check would ask the plans of the person.
    const std::string router = arguments.router.value_or(isCheck ? "" : next::models::kRouter);
    if (arguments.modelsPort >= 0 && isCheck && arguments.late > 0) Sleep(static_cast<DWORD>(arguments.late * 1000));
    if (arguments.modelsPort >= 0) return next::models::RunAddress({host.store / "host/services/keys.dat", arguments.openRouter, router, static_cast<unsigned short>(arguments.modelsPort)});
    if (host.editor.empty()) host.editor = next::OwnProgram().parent_path() / "nexteditor.exe";
    if (!arguments.keeps.empty()) return next::keep::RunKeeper({arguments.keeps, host.store, host.editor, host.owner, host.idle});

    // They are of the window that started it, and what the host starts is not of that window.
    for (const wchar_t* name : {L"NEXTEDITOR", L"NEXTEDITOR_SESSION", L"NEXTEDITOR_CONVERSATION", L"SSH_ASKPASS", L"SSH_ASKPASS_REQUIRE"}) SetEnvironmentVariableW(name, nullptr);
    next::StartCrashReports(host.store / "reports", true);
    if (!PrepareSettings(arguments)) return kWrongUse;
    if (isCheck && !arguments.breaksAt.empty())
        std::thread([file = arguments.breaksAt] {
            for (std::error_code problem; !fs::exists(file, problem);) Sleep(kLooksForBreak);
            next::CrashOnPurpose("memory");
        }).detach();
    host.forced = arguments.forced;
    // Never destroyed: threads that wait for a program may still use it while the process ends.
    auto* server = new next::HostServer(host, next::nexthost::BuildOf(next::OwnProgram()));
    return server->Run() ? EXIT_SUCCESS : kIsNotFirst;
}

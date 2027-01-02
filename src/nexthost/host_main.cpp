#include "nexthost/keep/keeper.h"
#include "nexthost/models/address.h"
#include "nexthost/places.h"
#include "nexthost/server.h"
#include "nexthost/services/own_keeper.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/web_send.h"
#include "settings/settings.h"
#include <cstdlib>
#include <cwchar>
#include <optional>
#include <thread>
#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#else
#include <chrono>
#include <unistd.h>
#endif

/// nexthost.exe: the one program of the editor that is alive while no window is. A window starts it.
///
///   --store <folder>       folder of what the editor remembers; without it, the one of the person
///   --editor <program>     the editor whose windows it serves; without it, the one beside this program
///   --set <name>=<value>   a setting for this time
///   --models <port>        is only the address of nexthost/models/address.h, on this port if it is free, 0 for any
///   --keep <name>          keeps one program for the windows instead (nexthost/keep/keeper.h), for --idle seconds without one
///
/// For checks:
///   --run <folder>         keeps one run of the 3D script of the person instead (nexthost/services/own_keeper.h)
///   --owner <process>      ends with this process, and takes the windows that nobody sees
///   --hidden               nothing that it starts shows itself
///   --idle <seconds>       how long it stays when nothing needs it
///   --break <file>         breaks for real when this file is there, for the report of it
///   --openrouter <address> stands for OpenRouter, on this computer
///   --late <seconds>       the address for the models of others opens that much later
///   --sign-in <key>        writes the start with Windows in this key of the registry, one under kChecksKey
///   --router <address>     stands for the router of the person. A check without it has none
///   --claude <file>        stands for Claude Code, for the assistant. A check without it has none
///   --forge <script>       a script in Python that stands for gh. A check without it has none
///   --nextlink <program>   connects this computer with those of a team, or a script in Python that stands for it. A check
///                          without it has none
///   --nextvoice <program>  hears and speaks for the assistant, or a script in Python that stands for it. A check without it has
///                          none, so it never opens the microphone
///   --voice-sound <file>   what the microphone of it hears, a WAV file, in a check. What it says goes beside that file. Without
///                          this a check takes only a script as --nextvoice
///   --voice-language <id>  the language of the voice, such as pt, in a check
///   --voice-files <file>   the table of what the voice downloads, with addresses on this computer, in a check
///   --voice-room <bytes>   what the disk has left for it, in a check
///   --screen-taken <file>  another program has the whole screen while this file is there, in a check
///   --team-relay <address> the relay of a team whose door is on this computer
///   --team-rest <seconds>  how long nobody may have changed a shared file before it counts, in a check
///   --team-bin <folder>    stands for the Recycle Bin in a check, where nothing goes to the true one
///   --team-room <bytes>    what the disk has left, in a check
///   --team-dies <step>     where a download ends the host, in a check
namespace {

namespace fs = std::filesystem;

constexpr int kWrongUse = 2, kIsNotFirst = 3;
constexpr std::wstring_view kChecksKey = L"Software\\NextEditor checks\\";
constexpr std::uint32_t kLooksForBreak = 50; // milliseconds

struct Arguments {
    next::HostServer::Options host;
    std::vector<std::string> forced;
    std::string crashReport, keeps;
    fs::path log, breaksAt, runs;
    std::string openRouter = next::models::kOpenRouter;
    std::optional<std::string> router;
    int modelsPort = -1;
    double late = 0;
    bool isUnderstood = true;
};

Arguments Parse([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    Arguments arguments;
#ifdef _WIN32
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
        else if (name == L"--run") arguments.runs = fs::absolute(value);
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
        else if (name == L"--forge") arguments.host.forge = fs::absolute(value);
        else if (name == L"--nextlink") arguments.host.team.link = fs::absolute(value);
        else if (name == L"--nextvoice") arguments.host.voice.program = fs::absolute(value);
        else if (name == L"--voice-sound") arguments.host.voice.sound = fs::absolute(value);
        else if (name == L"--voice-language") arguments.host.voice.language = text;
        else if (name == L"--voice-files") arguments.host.voice.table = fs::absolute(value);
        else if (name == L"--voice-room") arguments.host.voice.room = std::wcstoull(values[i], nullptr, 10);
        else if (name == L"--screen-taken") arguments.host.voice.screen = fs::absolute(value);
        else if (name == L"--team-relay") arguments.host.team.relay = text;
        else if (name == L"--team-rest") arguments.host.team.rest = std::wcstod(values[i], nullptr);
        else if (name == L"--team-bin") arguments.host.team.bin = fs::absolute(value);
        else if (name == L"--team-room") arguments.host.team.room = std::wcstoull(values[i], nullptr, 10);
        else if (name == L"--team-input") arguments.host.team.input = fs::absolute(value);
        else if (name == L"--team-dies") arguments.host.team.diesAt = text;
        else arguments.isUnderstood = false;
    }
    LocalFree(values);
#else
    for (int i = 1; i < argc && arguments.isUnderstood; ++i) {
        const std::string name = argv[i];
        if (name == "--hidden") {
            arguments.host.isHidden = true;
            continue;
        }
        if (name.empty()) continue;
        if (++i >= argc) {
            arguments.isUnderstood = false;
            break;
        }
        const std::string text = argv[i];
        const fs::path value = next::PathFrom(text);
        if (name == "--store") arguments.host.store = fs::absolute(value);
        else if (name == "--editor") arguments.host.editor = fs::absolute(value);
        else if (name == "--owner") arguments.host.owner = std::strtoul(text.c_str(), nullptr, 10);
        else if (name == "--idle") arguments.host.idle = std::strtod(text.c_str(), nullptr);
        else if (name == "--keep") arguments.keeps = text;
        else if (name == "--run") arguments.runs = fs::absolute(value);
        else if (name == "--set") arguments.forced.push_back(text);
        else if (name == "--crash-report") arguments.crashReport = text;
        else if (name == "--log") arguments.log = value;
        else if (name == "--break") arguments.breaksAt = fs::absolute(value);
        else if (name == "--models") arguments.modelsPort = static_cast<int>(std::strtoul(text.c_str(), nullptr, 10) & 0xFFFF);
        else if (name == "--openrouter") arguments.openRouter = text;
        else if (name == "--late") arguments.late = std::strtod(text.c_str(), nullptr);
        else if (name == "--sign-in") arguments.host.signIn = value.wstring();
        else if (name == "--router") arguments.router = text;
        else if (name == "--claude") arguments.host.claude = fs::absolute(value);
        else if (name == "--forge") arguments.host.forge = fs::absolute(value);
        else if (name == "--nextlink") arguments.host.team.link = fs::absolute(value);
        else if (name == "--nextvoice") arguments.host.voice.program = fs::absolute(value);
        else if (name == "--voice-sound") arguments.host.voice.sound = fs::absolute(value);
        else if (name == "--voice-language") arguments.host.voice.language = text;
        else if (name == "--voice-files") arguments.host.voice.table = fs::absolute(value);
        else if (name == "--voice-room") arguments.host.voice.room = std::strtoull(text.c_str(), nullptr, 10);
        else if (name == "--screen-taken") arguments.host.voice.screen = fs::absolute(value);
        else if (name == "--team-relay") arguments.host.team.relay = text;
        else if (name == "--team-rest") arguments.host.team.rest = std::strtod(text.c_str(), nullptr);
        else if (name == "--team-bin") arguments.host.team.bin = fs::absolute(value);
        else if (name == "--team-room") arguments.host.team.room = std::strtoull(text.c_str(), nullptr, 10);
        else if (name == "--team-input") arguments.host.team.input = fs::absolute(value);
        else if (name == "--team-dies") arguments.host.team.diesAt = text;
        else arguments.isUnderstood = false;
    }
#endif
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

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    Arguments arguments = Parse(0, nullptr);
#else
int main(int argc, char** argv) {
    Arguments arguments = Parse(argc, argv);
#endif
    if (!arguments.crashReport.empty()) return next::WriteCrashReport(arguments.crashReport, arguments.log, {}, {});
    if (arguments.isUnderstood && !arguments.runs.empty()) return next::services::own::RunKeeper(arguments.runs);
#ifdef _WIN32
    const wchar_t* data = _wgetenv(L"APPDATA");
    const fs::path ofPerson = data ? fs::path(data) / "NextEditor" : fs::path();
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    const fs::path ofPerson = (xdg && *xdg) ? fs::path(xdg) / "NextEditor" : ((home && *home) ? fs::path(home) / ".config/NextEditor" : fs::path());
#endif
    next::HostServer::Options& host = arguments.host;
    const bool isCheck = host.isHidden || host.owner;
    if (host.store.empty() && !isCheck) host.store = ofPerson;
    // A check never has to do with what the person has, not even by mistake.
    if (!arguments.isUnderstood || host.store.empty() || (isCheck && next::HostIdOf(host.store) == next::HostIdOf(ofPerson))) return kWrongUse;
    if (!host.signIn.empty() && (!isCheck || !host.signIn.starts_with(kChecksKey))) return kWrongUse;
    // The key goes to another address only in a check, and there it is not the one of the person.
    if (arguments.openRouter != next::models::kOpenRouter && (!isCheck || !next::IsOwnComputer(arguments.openRouter))) return kWrongUse;
    if (arguments.router && (!isCheck || !next::IsOwnComputer(*arguments.router))) return kWrongUse;
    if ((!host.claude.empty() || !host.forge.empty() || !host.team.link.empty() || !host.voice.program.empty() || !host.voice.language.empty() || !host.voice.screen.empty() || !host.voice.table.empty() || !host.voice.sound.empty() || host.voice.room) && !isCheck) return kWrongUse;
    if (!host.voice.program.empty() && host.voice.program.extension() != L".py" && host.voice.sound.empty()) return kWrongUse; // it would open the microphone
    if (!host.team.relay.empty() && (!isCheck || !next::IsOwnComputer(host.team.relay))) return kWrongUse;
    if (!(host.team.rest > 0) || (!isCheck && host.team.rest != next::TeamPrograms().rest)) return kWrongUse;
    // Without a stand-in a check would ask the plans of the person.
    const std::string router = arguments.router.value_or(isCheck ? "" : next::models::kRouter);
#ifdef _WIN32
    if (arguments.modelsPort >= 0 && isCheck && arguments.late > 0) Sleep(static_cast<DWORD>(arguments.late * 1000));
#else
    if (arguments.modelsPort >= 0 && isCheck && arguments.late > 0) std::this_thread::sleep_for(std::chrono::duration<double>(arguments.late));
#endif
    if (arguments.modelsPort >= 0) return next::models::RunAddress({host.store / "host/services/keys.dat", arguments.openRouter, router, static_cast<unsigned short>(arguments.modelsPort)});
#ifdef _WIN32
    if (host.editor.empty()) host.editor = next::OwnProgram().parent_path() / "nexteditor.exe";
#else
    if (host.editor.empty()) host.editor = next::OwnProgram().parent_path() / "nexteditor";
#endif
    if (!arguments.keeps.empty()) return next::keep::RunKeeper({arguments.keeps, host.store, host.editor, host.owner, host.idle});

    // They are of the window that started it, and what the host starts is not of that window.
#ifdef _WIN32
    for (const wchar_t* name : {L"NEXTEDITOR", L"NEXTEDITOR_SESSION", L"NEXTEDITOR_CONVERSATION", L"SSH_ASKPASS", L"SSH_ASKPASS_REQUIRE"}) SetEnvironmentVariableW(name, nullptr);
#else
    for (const char* name : {"NEXTEDITOR", "NEXTEDITOR_SESSION", "NEXTEDITOR_CONVERSATION", "SSH_ASKPASS", "SSH_ASKPASS_REQUIRE"}) ::unsetenv(name);
#endif
    next::StartCrashReports(host.store / "reports", true);
    if (!PrepareSettings(arguments)) return kWrongUse;
    if (isCheck && !arguments.breaksAt.empty())
        std::thread([file = arguments.breaksAt] {
            for (std::error_code problem; !fs::exists(file, problem);) std::this_thread::sleep_for(std::chrono::milliseconds(kLooksForBreak));
            next::CrashOnPurpose("memory");
        }).detach();
    host.forced = arguments.forced;
    // Never destroyed: threads that wait for a program may still use it while the process ends.
    auto* server = new next::HostServer(host, next::nexthost::BuildOf(next::OwnProgram()));
    return server->Run() ? EXIT_SUCCESS : kIsNotFirst;
}

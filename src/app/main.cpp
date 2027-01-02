#include "app/app.h"
#include "app/commands.h"
#include "app/driver.h"
#include "app/panels.h"
#include "app/session.h"
#include "bar/run_bar.h"
#include "platform/agent_ceiling.h"
#include "platform/crash_report.h"
#include "platform/file_types.h"
#include "platform/files.h"
#include "platform/guard.h"
#include "platform/host.h"
#include "platform/later.h"
#include "platform/look_back.h"
#include "platform/process.h"
#include "platform/recorder.h"
#include "platform/shortcut.h"
#include "platform/watch.h"
#include "remote/channel.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include "settings/workspace_file.h"
#include "terminal/terminal.h"
#include "ui/item_names.h"
#include "ui/theme.h"
#include "update/update.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <imgui.h>
#include <iterator>
#include <optional>
#include <sstream>
#include <thread>
#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#endif

namespace {

namespace fs = std::filesystem;
using next::App;
using next::Host;

constexpr int kWrongUse = 2;
/// A build that draws this many frames works well enough to replace the one of before.
constexpr int kFramesToReady = 10;
[[maybe_unused]] constexpr const wchar_t* kTitle = L"NextEditor";
constexpr const char* kDefaults = "settings/editor-default.json";
constexpr const char* kHelp = R"(NextEditor

  nexteditor                           open what the last window had, a folder or none
  nexteditor <folder or file>...       open a folder, and files in tabs. A .next-workspace or .code-workspace opens its folder
  nexteditor --empty                   open without a folder. --empty=2 is the second of such windows, with what it had
  nexteditor --new-window              open one more window without a folder
  nexteditor --register                put "Open with NextEditor" in the menu of the Explorer, and the command "next" in
                                       new terminals, and open .next-workspace with a double click, for your user
  nexteditor --unregister              take that back
  nexteditor --operations              what scripts and agents can ask of an open editor, as JSON
  nexteditor --help                    this text

Options
  --set <setting>=<value>              use a value only this time; Settings shows the names
  --settings <folder>                  keep the settings and the sessions in another folder
  --root <folder>                      folder with the files that come with the editor

For checks
  --hidden                             do not show the window, and remember nothing without --settings
  --step "<step>"                      play a step, as in src/app/driver.h; can be repeated. It stands for the person, so it needs
                                       --hidden or --settings
  --claude <program>                   what the agent uses in the place of Claude Code; "off" for none
  --agy <program>                      what the agent uses in the place of Antigravity CLI; "off" for none
  --acp <program>                      what the agent uses in the place of OpenCode ACP CLI; "off" for none
  --codex <program>                    what the agent uses in the place of Codex CLI; "off" for none
  --kimi <program>                     what the agent uses in the place of Kimi Code; "off" for none
  --grok <program>                     what the agent uses in the place of Grok; "off" for none
  --npm <program>                      what installs those two in the place of npm; "off" for none
  --accounts <folder>                  stands for the folder of the person, with the accounts of the agents
  --apart                              with --hidden: do what a window of the person does when it opens. It leaves the program
                                       that started it, and brings back the windows that were cut off
  --windows                            with --hidden: a tab that leaves the window gets a real one, which nobody sees
  --forge <script>                     stands for gh and glab, for a check; "off" for none. A window that is hidden or has
                                       a --step has none without it
  --github <address>                   stands for GitHub; "off" for none
  --size <width>x<height>              size of the window
  --start-menu <folder>                stands for the Start menu of the person. A hidden window, or one with --settings, writes no
                                       shortcut without it
  --host "<arguments>"                 more arguments for the host that it starts, as in src/nexthost/host_main.cpp
  --windows-log <file>                 stands for the log of Windows, one event in each line: time, source, number and text, with a
                                       tab between them. A hidden window without it reads none
  --guard <file>                       numbers in the place of what the guard of the agents measures, as in tests/test_guard.py. A
                                       hidden window without it has no guard
  --try-every <seconds>                between two tries of Windows and of Git Bash while agents work
  --scale <number>                     scale instead of the one of the monitor
  --bar                                be the bar of the assistant and not a window. The host starts it
  --bar-state <file>                   the bar, drawn from this file of JSON in the place of the host, as in src/bar/bar_state.h
)";

struct Arguments {
    Host::Options window;
    fs::path root;
    std::vector<std::string> steps;
    /// The size of the window was given, so it does not go to where it was the last time.
    bool hasSize = false;
    /// Without a folder, and not the one of the last time.
    bool isEmpty = false;
    /// Which of the windows without a folder, or one more of them.
    int number = 1;
    bool isNew = false;
    /// The window goes on when the editor ends whose agent or terminal opened it.
    bool isApart = false;
    /// The bar of the assistant, and what it shows in a check.
    bool isBar = false;
    fs::path barState;
    /// What the person asked to open.
    std::vector<fs::path> targets;
    /// More arguments for the host that a check starts.
    std::vector<std::string> host;
    /// Server that stands for GitHub in the checks, or "off".
    std::string forge;
    std::string github;
    /// Program that stands for Claude Code in the checks, or "off".
    std::string claude;
    std::string agy;
    std::string acp;
    std::string codex;
    std::string kimi;
    std::string grok;
    std::string npm;
    /// Stands for the folder of the person in the checks. A check without it has no accounts.
    fs::path accounts;
    /// Set when an editor that broke started this program to write its report.
    std::string crashReport;
    /// The same, of one whose window does not answer.
    std::string hangReport;
    fs::path log;
    /// Stands for the log of Windows in the checks.
    fs::path windowsLog;
    /// Stands for what the guard measures in the checks.
    fs::path guard;
    next::Recorder::Pace pace;
    /// Folder of the report of the crash that closed the editor before.
    fs::path afterCrash;
    /// Folder of the settings and the sessions, instead of the one of the person.
    fs::path settings;
    /// Stands for the Start menu of the person in the checks.
    fs::path startMenu;
    /// Values given with --set id=value, only for this time.
    std::vector<std::string> forced;
    /// "help", "operations", "register" or "unregister", for what ends without opening the window.
    std::string action;
    /// Key of the registry for a check, instead of the one that Windows reads.
    std::wstring classes = next::kUserClasses;
    /// All of them, as they came.
    std::vector<std::string> given;
    /// Every window that this one opens gets them too, so that a check stays a check.
    std::vector<std::string> carried;
    /// The updater waits until this window says that it opened.
    std::string ready;
    /// Why the updater went back to the build of before.
    std::string updateProblem;
    /// What cannot be understood, empty when everything can.
    std::string wrong;
};

std::string Utf8(std::wstring_view text) { return next::PathText(fs::path(text)); }

/// Options without a value. Returns false when the name is not one of them.
bool TakeSwitch(Arguments& arguments, std::wstring_view name) {
    if (name == L"--hidden") return arguments.window.hidden = true;
    if (const int number = next::EmptyNumber(Utf8(name))) return arguments.number = number, arguments.isEmpty = true;
    if (name == L"--new-window") return arguments.isNew = arguments.isEmpty = true;
    if (name == L"--windows") return arguments.window.hasWindows = true;
    if (name == L"--apart") return arguments.isApart = true;
    if (name == L"--bar") return arguments.isBar = true;
    for (const wchar_t* action : {L"--help", L"--register", L"--unregister", L"--operations"})
        if (name == action) return arguments.action = Utf8(action + 2), true;
    return false;
}

/// Text with its backslashes, which a path would turn around.
std::string PlainText(const wchar_t* text) {
    const std::u8string letters = fs::path(text).u8string();
    return {letters.begin(), letters.end()};
}

std::vector<std::string> Words(const std::string& text) {
    std::istringstream stream(text);
    return {std::istream_iterator<std::string>(stream), {}};
}

/// Options followed by a value.
bool TakeValue(Arguments& arguments, std::wstring_view name, const wchar_t* value) {
    if (name == L"--classes") arguments.classes = value;
    else if (name == L"--bar-state") arguments.barState = fs::absolute(value), arguments.isBar = true;
    else if (name == L"--forge") arguments.forge = PlainText(value);
    else if (name == L"--github") arguments.github = PlainText(value);
    else if (name == L"--host") arguments.host = Words(PlainText(value));
    else if (name == L"--claude") arguments.claude = PlainText(value);
    else if (name == L"--agy") arguments.agy = PlainText(value);
    else if (name == L"--acp") arguments.acp = PlainText(value);
    else if (name == L"--codex") arguments.codex = PlainText(value);
    else if (name == L"--kimi") arguments.kimi = PlainText(value);
    else if (name == L"--grok") arguments.grok = PlainText(value);
    else if (name == L"--npm") arguments.npm = PlainText(value);
    else if (name == L"--accounts") arguments.accounts = value;
    else if (name == L"--crash-report") arguments.crashReport = PlainText(value);
    else if (name == L"--hang-report") arguments.hangReport = PlainText(value);
    else if (name == L"--windows-log") arguments.windowsLog = value;
    else if (name == L"--guard") arguments.guard = value;
#ifdef _WIN32
    else if (name == L"--try-every") arguments.pace.probe = _wtof(value);
#else
    else if (name == L"--try-every") arguments.pace.probe = std::wcstod(value, nullptr);
#endif
    else if (name == L"--log") arguments.log = value;
    else if (name == L"--after-crash") arguments.afterCrash = value;
    else if (name == L"--settings") arguments.settings = value;
    else if (name == L"--start-menu") arguments.startMenu = value;
    else if (name == L"--ready") arguments.ready = PlainText(value);
    else if (name == L"--update-problem") arguments.updateProblem = PlainText(value);
    else if (name == L"--set") arguments.forced.push_back(PlainText(value));
    else if (name == L"--root") arguments.root = value;
    else if (name == L"--step") arguments.steps.push_back(PlainText(value));
#ifdef _WIN32
    else if (name == L"--scale") arguments.window.scale = static_cast<float>(_wtof(value));
#else
    else if (name == L"--scale") arguments.window.scale = static_cast<float>(std::wcstod(value, nullptr));
#endif
    else if (name == L"--size") return arguments.hasSize = swscanf(value, L"%dx%d", &arguments.window.width, &arguments.window.height) == 2;
    else return false;
    return true;
}

/// What belongs to this window alone, and not to the ones that it opens.
bool IsOnlyHere(std::wstring_view name) {
    constexpr std::wstring_view kNames[] = {L"--new-window", L"--apart", L"--step", L"--ready", L"--update-problem", L"--after-crash", L"--crash-report", L"--hang-report", L"--log"};
    return std::ranges::contains(kNames, name) || next::EmptyNumber(Utf8(name));
}

Arguments Parse([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    Arguments arguments;
#ifdef _WIN32
    int count = 0;
    wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i < count; ++i) arguments.given.push_back(PlainText(values[i]));
    for (int i = 1; i < count && arguments.wrong.empty(); ++i) {
        const std::wstring_view name = values[i];
        const int first = i;
        if (name.empty()) continue;
        if (!name.starts_with(L"--")) {
            arguments.targets.emplace_back(name);
            continue;
        }
        if (!TakeSwitch(arguments, name)) {
            if (i + 1 < count && TakeValue(arguments, name, values[i + 1])) ++i;
            else arguments.wrong = PlainText(values[i]);
        }
        if (!IsOnlyHere(name))
            for (int each = first; each <= i; ++each) arguments.carried.push_back(PlainText(values[each]));
    }
    LocalFree(values);
#else
    std::vector<std::wstring> wideArgs;
    wideArgs.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) wideArgs.push_back(next::PathFrom(argv[i]).wstring());
    for (int i = 1; i < argc; ++i) arguments.given.emplace_back(argv[i]);
    for (int i = 1; i < argc && arguments.wrong.empty(); ++i) {
        const std::wstring_view name = wideArgs[static_cast<size_t>(i)];
        const int first = i;
        if (name.empty()) continue;
        if (!name.starts_with(L"--")) {
            arguments.targets.emplace_back(argv[i]);
            continue;
        }
        if (!TakeSwitch(arguments, name)) {
            if (i + 1 < argc && TakeValue(arguments, name, wideArgs[static_cast<size_t>(i + 1)].c_str())) ++i;
            else arguments.wrong = argv[i];
        }
        if (!IsOnlyHere(name))
            for (int each = first; each <= i; ++each) arguments.carried.emplace_back(argv[each]);
    }
#endif
    return arguments;
}

/// Writes for who called from a terminal. A program with a window starts without one, so it takes the one of its parent.
/// Returns false when there is none, as after a double click.
bool Print(const std::string& text) {
#ifdef _WIN32
    const HANDLE given = GetStdHandle(STD_OUTPUT_HANDLE);
    const bool isRedirected = given && given != INVALID_HANDLE_VALUE && GetFileType(given) != FILE_TYPE_UNKNOWN;
    if (!isRedirected && (!AttachConsole(ATTACH_PARENT_PROCESS) || !freopen("CONOUT$", "w", stdout))) return false;
    std::printf("%s%s\n", isRedirected ? "" : "\n", text.c_str());
    std::fflush(stdout);
#else
    std::printf("%s\n", text.c_str());
    std::fflush(stdout);
#endif
    return true;
}

/// Says why the editor does not open, in the terminal or in a message.
int Refuse(const Arguments& arguments, const std::string& text) {
#ifdef _WIN32
    if (!Print(text) && !arguments.window.hidden) MessageBoxW(nullptr, next::PathFrom(text).c_str(), kTitle, MB_ICONERROR);
#else
    (void)arguments;
    std::fprintf(stderr, "%s\n", text.c_str());
#endif
    return kWrongUse;
}

/// Walks up from the program until it finds the files that come with the editor. They are beside it, except in a build.
fs::path FindRoot() {
    fs::path folder = next::OwnProgram().parent_path();
    for (; folder.has_relative_path(); folder = folder.parent_path())
        if (fs::exists(folder / kDefaults)) return folder;
    return {};
}

/// Folder of what the editor remembers on this computer. Empty in a check, which starts from the defaults and writes nothing.
fs::path StoreOf(const Arguments& arguments) {
    if (!arguments.settings.empty()) return fs::absolute(arguments.settings);
    if (arguments.window.hidden) return {};
#ifdef _WIN32
    const wchar_t* data = _wgetenv(L"APPDATA");
    return data ? fs::path(data) / "NextEditor" : fs::path();
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) return fs::path(xdg) / "NextEditor";
    if (const char* home = std::getenv("HOME"); home && *home) return fs::path(home) / ".config" / "NextEditor";
    return {};
#endif
}

/// Checks keep their reports apart, so that they never push out the logs of the person.
fs::path ReportsOf(const fs::path& store) { return store.empty() ? next::OwnProgram().parent_path() / "reports-of-checks" : store / "reports"; }

/// What --register does. A check has its own place for it.
next::Registration RegistrationOf(const Arguments& arguments) {
    const std::wstring variables = arguments.classes == next::kUserClasses ? next::kUserVariables : arguments.classes + L"\\" + next::kUserVariables;
    return {arguments.root / "assets/icon.ico", arguments.root / "bin", arguments.classes, variables};
}

/// What ends without a window.
int RunAction(const Arguments& arguments) {
    if (arguments.action == "help") {
#ifdef _WIN32
        if (!Print(kHelp)) MessageBoxA(nullptr, kHelp, "NextEditor", MB_OK);
#else
        Print(kHelp);
#endif
        return EXIT_SUCCESS;
    }
    if (arguments.action == "operations") return Print(next::DescribeOperations().dump()) ? EXIT_SUCCESS : EXIT_FAILURE;
    const bool registers = arguments.action == "register";
    const std::string problem = registers ? next::Register(RegistrationOf(arguments)) : next::Unregister(RegistrationOf(arguments));
    if (!problem.empty()) return Refuse(arguments, "Windows did not accept it: " + problem);
    Print(registers ? "The menu of the Explorer has \"Open with NextEditor\" now, and new terminals have the command \"next\"" : "The menu of the Explorer and the command \"next\" are gone");
    return EXIT_SUCCESS;
}

/// The folder to open, the workspace file that named it, and the files for its tabs. Returns what is wrong with them.
std::string ChooseTargets(Arguments& arguments, const next::SessionStore& sessions, fs::path& folder, next::WorkspaceFile& workspace, std::vector<fs::path>& files) {
    std::error_code problem;
    for (const fs::path& target : arguments.targets) {
        fs::path whole = fs::weakly_canonical(fs::absolute(target), problem);
        if (next::IsWorkspaceFile(whole) && !fs::is_directory(whole, problem)) {
            workspace = next::ReadWorkspace(whole);
            if (!workspace.problem.empty()) return workspace.problem;
            whole = workspace.folder;
        }
        if (fs::is_directory(whole, problem)) {
            if (!folder.empty()) return "Only one folder can be opened in a window";
            folder = whole;
        } else if (fs::is_regular_file(whole, problem)) {
            files.push_back(whole);
        } else {
            return "There is no file or folder at " + next::PathText(target);
        }
    }
    if (arguments.targets.empty() && !arguments.isEmpty) {
        const next::LastWindow last = sessions.Last();
        folder = last.folder, arguments.number = last.number;
    }
    return "";
}

/// The workspace file that the project had the last time, when none was given and it still names this folder.
next::WorkspaceFile WorkspaceOfBefore(const next::SessionStore& sessions, const fs::path& folder) {
    if (sessions.Workspace().empty()) return {};
    next::WorkspaceFile workspace = next::ReadWorkspace(sessions.Workspace());
    std::error_code problem;
    if (workspace.problem.empty() && !fs::equivalent(workspace.folder, folder, problem)) workspace.problem = next::PathText(workspace.path.filename()) + " names another folder now";
    if (!workspace.problem.empty()) return next::WriteLog("warning", "Workspace", workspace.problem + ". The project goes on without it"), next::WorkspaceFile();
    workspace.others.clear(); // the person was told when the file was opened
    return workspace;
}

/// Declares and reads the settings.
std::string PrepareSettings(const Arguments& arguments, const fs::path& store, const fs::path& folder, const next::WorkspaceFile& workspace) {
    next::Settings& settings = next::GetSettings();
    if (const std::string problem = settings.Declare(arguments.root / kDefaults); !problem.empty()) return std::string(kDefaults) + " cannot be used: " + problem;
    settings.Declare(next::ShortcutSettings());
    if (!workspace.path.empty()) settings.TakeWorkspace(next::PathText(workspace.path.filename()), workspace.settings);
    settings.Open(store.empty() ? fs::path() : store / "settings.json", folder.empty() ? fs::path() : folder / ".nexteditor/settings.json");
    for (const std::string& assignment : arguments.forced)
        if (!settings.Force(assignment)) next::WriteLog("warning", "Settings", "--set " + assignment + " was not understood");
    return "";
}

/// An editor that nobody sees works for a check or for an agent, and never with the accounts of the person.
next::AssistantPlaces AgentPlaces(const Arguments& arguments, const fs::path& store, const next::WindowEntry& entry) {
    next::AssistantPlaces places;
#ifdef _WIN32
    const wchar_t* home = _wgetenv(L"USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    places.isOwnHome = !arguments.window.hidden && arguments.accounts.empty();
    places.home = places.isOwnHome && home ? fs::path(home) : arguments.accounts;
    places.hasNoClaude = arguments.claude == "off" || (arguments.window.hidden && arguments.claude.empty());
    places.hasNoAgy = arguments.agy == "off" || (arguments.window.hidden && arguments.agy.empty());
    places.hasNoAcp = arguments.acp == "off" || (arguments.window.hidden && arguments.acp.empty());
    places.hasNoCodex = arguments.codex == "off" || (arguments.window.hidden && arguments.codex.empty());
    places.hasNoKimi = arguments.kimi == "off" || (arguments.window.hidden && arguments.kimi.empty());
    places.hasNoGrok = arguments.grok == "off" || (arguments.window.hidden && arguments.grok.empty());
    places.hasNoNpm = arguments.npm == "off" || (arguments.window.hidden && arguments.npm.empty());
    places.hasNone = places.hasNoClaude && places.hasNoAgy && places.hasNoAcp && places.hasNoCodex && places.hasNoKimi && places.hasNoGrok;
    if (!places.hasNoClaude) places.program = next::PathFrom(arguments.claude);
    if (!places.hasNoAgy) places.agyProgram = next::PathFrom(arguments.agy);
    if (!places.hasNoAcp) places.acpProgram = next::PathFrom(arguments.acp);
    if (!places.hasNoCodex) places.codexProgram = next::PathFrom(arguments.codex);
    if (!places.hasNoKimi) places.kimiProgram = next::PathFrom(arguments.kimi);
    if (!places.hasNoGrok) places.grokProgram = next::PathFrom(arguments.grok);
    if (!places.hasNoNpm) places.npmProgram = next::PathFrom(arguments.npm);
    places.store = store;
    places.number = entry.Number(), places.isNew = entry.IsNew();
    if (arguments.window.hidden) {
        const auto given = [&](const char* name) { // by the check, whose windows come and go
            const auto found = std::ranges::find(arguments.host, name);
            return found == arguments.host.end() || found + 1 == arguments.host.end() ? "" : (found + 1)->c_str();
        };
        places.keepersOwner = *given("--owner") ? std::strtoul(given("--owner"), nullptr, 10) : next::OwnId();
        places.keepersIdle = std::strtod(given("--idle"), nullptr);
    }
    places.goesOn = entry.WasCutOff() || !arguments.afterCrash.empty() || !arguments.ready.empty();
    return places;
}

/// The accounts are those of the person, by default or by name.
bool IsHomeOfPerson(const fs::path& accounts) {
#ifdef _WIN32
    const wchar_t* home = _wgetenv(L"USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    std::error_code failed;
    return accounts.empty() || (home && fs::equivalent(accounts, home, failed));
}

/// Steps stand for the person, and never where something of the person is at stake: their accounts, or what their editor remembers.
bool IsDrivenAsPerson(const Arguments& arguments, const fs::path& store) {
    if (arguments.steps.empty()) return false;
#ifdef _WIN32
    const wchar_t* data = _wgetenv(L"APPDATA");
    const fs::path defaultStore = data ? fs::path(data) / "NextEditor" : fs::path();
#else
    const fs::path defaultStore = StoreOf({});
#endif
    std::error_code failed;
    return IsHomeOfPerson(arguments.accounts) || (!defaultStore.empty() && fs::equivalent(store, defaultStore, failed));
}

next::AgentLimits LimitsOfAgents() {
    const next::Settings& settings = next::GetSettings();
    return {settings.Number("agent.cpu-limit"), settings.Number("agent.memory-limit"), settings.Number("agent.program-limit"), settings.Number("agent.cpu-away")};
}

next::GuardLimits LimitsOfGuard() {
    const next::Settings& settings = next::GetSettings();
    return {settings.On("agent.guard"), settings.Number("agent.guard-memory"), settings.Number("agent.guard-start"), settings.Number("agent.guard-late")};
}

/// An editor that nobody sees watches nothing by itself: the one of an agent would judge the computer of the person.
void OpenGuard(const Arguments& arguments, const fs::path& store, next::Recorder& recorder) {
    if (store.empty() || (arguments.window.hidden && arguments.guard.empty())) return;
    next::GetGuard().Open(next::HostIdOf(store), LimitsOfGuard(), arguments.guard.empty() ? next::SensesOfComputer() : next::SensesFromFile(arguments.guard), [&recorder](std::string_view text) { recorder.Write("guard", text); });
}

void ShowGuard(App& app) {
    next::GetGuard().Update(LimitsOfGuard());
    for (next::GuardNotice& each : next::GetGuard().TakeNew()) each.stays ? app.Log(next::LogLevel::Warning, "Guard", std::move(each.text)) : app.Notify(next::LogLevel::Warning, "Guard", std::move(each.text));
}

/// Writes the report of an editor that broke, and asks the person if it opens again.
int ReportCrash(const Arguments& arguments) {
    const int code = next::WriteCrashReport(arguments.crashReport, arguments.log, arguments.targets.empty() ? fs::path() : arguments.targets.front(), arguments.carried);
    // The log is in <store>/reports/logs, and the request begins with the process.
    if (code == next::kStaysClosed) next::ForgetWindow(arguments.log.parent_path().parent_path().parent_path(), std::strtoul(arguments.crashReport.c_str(), nullptr, 10));
    return code;
}

/// The search of Windows finds the installed editor by its shortcut in the Start menu. Only that one writes it: a build is written
/// again and again in the same place, and a check never touches the menu of the person.
std::jthread KeepInStartMenu(const Arguments& arguments) {
    const fs::path app = next::AppFolder();
    const bool isOfCheck = arguments.window.hidden || !arguments.settings.empty();
    if (app.empty() || (isOfCheck && arguments.startMenu.empty())) return {};
    next::NameProgramForWindows();
    return std::jthread([folder = app.parent_path(), given = arguments.startMenu] {
        const fs::path menu = given.empty() ? next::StartMenuOfUser() : given;
        if (const std::string problem = menu.empty() ? "Windows has none" : next::KeepShortcut(menu, folder); !problem.empty()) next::WriteLog("warning", "Shortcut", "The Start menu could not be written: " + problem);
    });
}

/// Tells what the windows left that did not close, when the person does not know it.
void ShowPast(App& app, const std::vector<next::CrashSummary>& found) {
    app.hasLookedBack = true;
    for (const next::CrashSummary& each : found) {
        app.Log(next::LogLevel::Warning, "Reports", std::format("{}. The report is in {}", each.what, next::PathText(each.folder)));
        if (!each.isQuiet && !app.crash) app.crash = each;
    }
}

/// The bar has no session and no folder, and never waits for the editor.
int RunBar(const Arguments& arguments, const fs::path& store) {
    if (store.empty() && arguments.barState.empty()) return Refuse(arguments, "--bar needs --settings when it is hidden");
    ImGui::CreateContext(); // the settings have the names of the keys, which come from it
    if (const std::string problem = PrepareSettings(arguments, store, {}, {}); !problem.empty()) return Refuse(arguments, problem);
    return next::RunBar({.root = arguments.root, .store = store, .stateFile = arguments.barState, .forced = arguments.forced, .host = arguments.host, .isHidden = arguments.window.hidden, .scale = arguments.window.scale});
}

/// Runs the window until it closes.
void RunWindow(Host& host, const Arguments& arguments, const fs::path& store, next::WindowEntry& entry, next::SessionStore& sessions, const fs::path& folder, const next::WorkspaceFile& workspace, const std::vector<fs::path>& files) {
    next::Recorder recorder; // before the agents, which end with the App, so that it has their end
    next::Watch watch;
    App app(host, arguments.root, folder);
    app.reports = ReportsOf(store);
    app.TakeWorkspace(workspace);
    app.recent = sessions.Recent();
    if (!arguments.afterCrash.empty()) app.crash = next::ReadCrashSummary(arguments.afterCrash);
    if (arguments.github == "off") app.plugins.github.isOff = true;
    else if (!arguments.github.empty()) app.plugins.github = {arguments.github, arguments.github, false};
    const bool hasNoForge = arguments.forge == "off" || ((arguments.window.hidden || !arguments.steps.empty()) && arguments.forge.empty()); // a step never presses for the person
    app.pulls.Open(store, {hasNoForge, hasNoForge ? fs::path() : next::PathFrom(arguments.forge)});
    app.updates.Open(store, arguments.carried, entry.Opened());
    app.releases.Open(store);
    // Only the installed editor offers it: a build is written again and again. A check offers it only for a place of its own.
    const bool isOfCheck = arguments.window.hidden || !arguments.settings.empty();
    if (isOfCheck ? arguments.classes != next::kUserClasses : !next::AppFolder().empty()) app.registerOffer.Open(RegistrationOf(arguments));
    app.link.Open(app.folder, app.ProjectName(), {.store = store, .forced = arguments.forced, .isHidden = arguments.window.hidden, .options = arguments.host});
    next::GetAgentCeiling().Open(next::HostIdOf(store), LimitsOfAgents());
    // A check has no windows of before: the others that run now are not its own.
    if (!store.empty()) recorder.Open(app.reports, std::format("NextEditor, process {}, {}", next::OwnId(), folder.empty() ? "no folder" : next::PathText(folder)), arguments.pace, next::GetAgentCeiling().All(), next::GetAgentCeiling().Own());
    OpenGuard(arguments, store, recorder);
    next::Later<std::vector<next::CrashSummary>> past;
    if (!store.empty()) past.Start([reports = app.reports, log = arguments.window.hidden || !arguments.windowsLog.empty() ? std::optional(arguments.windowsLog) : std::nullopt] { return next::LookBack(reports, log); });
    app.chat.shared.others.Open({store, arguments.host, arguments.window.hidden});
    app.rulebook.Open(app, store); // before the agents, which would start with the permissions of an install that was cut off
    app.chat.Open(app, AgentPlaces(arguments, store, entry)); // before the session, whose tabs of the agent are its conversations
    if (!store.empty()) app.board.Open(store / "boards" / sessions.File().filename(), IsDrivenAsPerson(arguments, store)); // a step never answers for the person
    app.storagePage.isDriven = IsDrivenAsPerson(arguments, store); // nor moves or cleans a folder
    app.containers.isDriven = app.storagePage.isDriven;            // nor lets a container reach this PC
    app.ownScript.isDriven = app.storagePage.isDriven;             // nor names a program that runs by itself
    app.keyImport.isDriven = app.storagePage.isDriven;             // nor brings the keys of .env files
    app.programAccess.isDriven = app.storagePage.isDriven;         // nor lets programs ask for models
    app.weekLimit.isDriven = app.storagePage.isDriven;             // nor changes what may be used in a week
    app.team.isDriven = app.storagePage.isDriven;                  // nor lets somebody into a team
    app.supervisor.steps.Open(app.chat.Folder(), store, store.empty() ? fs::path() : store / "steps" / sessions.File().filename());
    sessions.Restore(app);
    for (const fs::path& file : files) app.OpenText(app.Relative(file));

    host.asksFirst = [&] {
        if (app.chat.Works().empty()) return false;
        app.leaving = next::Leaving{.then = [](App& left) { left.host.RequestClose(false); }, .only = {}, .isAboutWork = true};
        return true;
    };
    // What is not saved is in the session and comes back with it, so closing asks only when the session cannot be written.
    host.mayClose = [&] {
        if (app.Unsaved().empty() || sessions.Follow(app, 0, true)) return true;
        app.Leave([](App& left) { left.host.CloseNow(); });
        return false;
    };
    host.sessionEnds = [&] {
        next::WriteLog("info", "Session", "Windows ends the session");
        entry.Keep();
        sessions.Follow(app, 0, true);
        app.chat.Save(true);
        app.board.Keep();
        next::GetSettings().Update(0, true);
        watch.Close(), next::GetGuard().Close(); // they write to the recorder
        recorder.Close(true); // the last one, because it can wait for the disk
    };
    if (!arguments.updateProblem.empty()) app.Notify(next::LogLevel::Error, "Update", arguments.updateProblem);
    bool isReady = false;
    std::optional<next::Driver> driver;
    if (!arguments.steps.empty()) driver.emplace(arguments.steps);
    watch.Open(recorder, host.Window());
    host.Run([&] {
        const auto start = std::chrono::steady_clock::now();
        watch.Beat();
        if (const std::optional<int> still = watch.TakeStill()) app.Notify(next::LogLevel::Warning, "Reports", std::format("The window did not answer for {} s. \"Show the Reports\" has what it was doing", *still));
        if (const auto found = past.Take()) ShowPast(app, *found);
        next::ComeFirst(host.IsInUse());
        next::GetAgentCeiling().Update(LimitsOfAgents());
        ShowGuard(app);
        next::ForgetItems();
        app.BeginFrame(ImGui::GetIO().DeltaTime);
        next::DrawWorkbench(app);
        app.remote.EndFrame(app);
        app.link.Update(app);
        if (driver) driver->Advance(app), host.SetPaced(driver->Rests());
        sessions.Follow(app, ImGui::GetTime());
        if (driver) driver->NoteFrame(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count());
        if (!isReady && ImGui::GetFrameCount() >= kFramesToReady) {
            isReady = true;
            next::SayReady(arguments.ready);
            if (const std::optional<next::WindowPlace> place = host.Place()) next::WriteLog("info", "Host", "Window shown at " + next::PlaceText(*place));
        }
    });
    watch.Close();
    next::GetGuard().Close();
    host.asksFirst = nullptr, host.mayClose = nullptr, host.sessionEnds = nullptr;
    app.link.Close();
    app.board.Keep();
    // A program that the file does not name would be found by nobody, so it ends then.
    const bool goesOn = sessions.Follow(app, 0, true) && host.reopens;
    next::EndTerminals(goesOn);
    if (!goesOn) sessions.Follow(app, 0, true); // the next window looks for none of them
    if (host.reopens) app.chat.Leave();
    else if (!app.isReplaced) sessions.Remember(app.folder, entry.Number()); // the last window that closes says what the next start opens
    // The settings are written only while no field has the keyboard, so a change such as a zoom from the box of the agent may still wait.
    next::GetSettings().Update(0, true);
}

} // namespace

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    Arguments arguments = Parse(0, nullptr);
#else
int main(int argc, char** argv) {
    Arguments arguments = Parse(argc, argv);
#endif
    if (!arguments.crashReport.empty()) return ReportCrash(arguments);
    if (!arguments.hangReport.empty()) return next::WriteHangReport(arguments.hangReport, arguments.log);
    if (!arguments.wrong.empty()) return Refuse(arguments, arguments.wrong + " was not understood. 'nexteditor --help' shows what can be used");
    if (!arguments.steps.empty() && !arguments.window.hidden && arguments.settings.empty()) return Refuse(arguments, "--step stands for the person in a check, so it needs --hidden or --settings");
    arguments.root = arguments.root.empty() ? FindRoot() : fs::absolute(arguments.root);
    if (!arguments.action.empty()) return RunAction(arguments);

    const fs::path store = StoreOf(arguments), reports = ReportsOf(store);
    next::StartCrashReports(reports, arguments.window.hidden || arguments.isBar); // the host opens a bar that fell again
    if (arguments.root.empty()) return Refuse(arguments, std::string("The files that come with the editor were not found: ") + kDefaults);
    if (arguments.isBar) return RunBar(arguments, store);
    next::SessionStore sessions(store);
    fs::path folder;
    next::WorkspaceFile workspace;
    std::vector<fs::path> files;
    if (const std::string problem = ChooseTargets(arguments, sessions, folder, workspace, files); !problem.empty()) return Refuse(arguments, problem);
    const bool comesBack = !arguments.afterCrash.empty() || !arguments.ready.empty();
    const bool isOfPerson = !arguments.window.hidden || arguments.isApart;
    // An agent or a check keeps its hidden editor as a child, and the updater waits for the process that it started.
    if (isOfPerson && !comesBack && (next::OpenInstalled(arguments.given) || next::StartApart())) return EXIT_SUCCESS;
    next::LeaveCurrentFolder();
    next::WindowEntry entry(store); // lives longer than the window, so that the next one of this folder finds the whole session
    const bool isBrought = !arguments.ready.empty();
    if (!entry.Take(folder, {.isOfPerson = isOfPerson && !isBrought, .isAnyFolder = isOfPerson && !isBrought && arguments.targets.empty() && !arguments.isEmpty, .isOnly = (isOfPerson || isBrought) && files.empty(), .number = arguments.number, .isNew = arguments.isNew || (folder.empty() && !files.empty()), .isHidden = arguments.window.hidden, .carried = arguments.carried}))
        return next::SayReady(arguments.ready), EXIT_SUCCESS;
    next::OpenAgainAfterCrash(folder, arguments.carried);
    const std::jthread shortcut = KeepInStartMenu(arguments); // the disk may be slow, and the window does not wait for it
    sessions.Remember(folder, entry.Number());
    sessions.Open(folder, entry.Number(), entry.IsNew());
    if (workspace.path.empty()) workspace = WorkspaceOfBefore(sessions, folder);

    // Only a check hurries, and only while its steps do not wait. A hidden editor of an agent stays open for long, and rests between two frames.
    arguments.window.isPaced = arguments.window.hidden && arguments.steps.empty();
    Host host;
    if (!host.Open(arguments.window, arguments.root / "assets/icon.ico")) return Refuse(arguments, "The window could not be created. Direct3D 11 is required.");
    // The names of the keys come from ImGui, which begins with the window.
    if (const std::string problem = PrepareSettings(arguments, store, folder, workspace); !problem.empty()) return Refuse(arguments, problem);
    next::KeepNewestLogs(reports, static_cast<int>(next::GetSettings().Number("reports.kept-logs")));
    next::WriteLog("info", "Host", std::format("{}, scale {}", host.GraphicsCard(), host.Scale()));
    if (const std::optional<next::WindowPlace> place = sessions.Window(); place && !arguments.hasSize) host.PutAt(*place), next::WriteLog("info", "Host", "Window asked at " + next::PlaceText(*place));
    ImGui::GetIO().IniFilename = nullptr; // the session has where everything is
    next::LoadFonts(next::PathText(arguments.root / "assets/icons/lucide.ttf").c_str(), next::PathText(arguments.root / "assets/icons/logos.ttf").c_str());
    next::ApplyTheme(host.Scale());
    RunWindow(host, arguments, store, entry, sessions, folder, workspace, files);
    return EXIT_SUCCESS;
}

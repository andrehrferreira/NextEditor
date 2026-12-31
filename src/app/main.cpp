#include "app/app.h"
#include "app/commands.h"
#include "app/driver.h"
#include "app/entry.h"
#include "app/panels.h"
#include "app/session.h"
#include "platform/agent_ceiling.h"
#include "platform/crash_report.h"
#include "platform/file_types.h"
#include "platform/files.h"
#include "platform/guard.h"
#include "platform/host.h"
#include "platform/later.h"
#include "platform/look_back.h"
#include "platform/places.h"
#include "platform/process.h"
#include "platform/recorder.h"
#include "platform/shortcut.h"
#include "platform/watch.h"
#include "remote/channel.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include "terminal/terminal.h"
#include "ui/item_names.h"
#include "ui/theme.h"
#include "update/update.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <imgui.h>
#include <iterator>
#include <optional>
#include <sstream>
#include <thread>

namespace {

namespace fs = std::filesystem;
using next::App;
using next::Host;

constexpr int kWrongUse = 2;
/// A build that draws this many frames works well enough to replace the one of before.
constexpr int kFramesToReady = 10;
constexpr const char* kDefaults = "settings/editor-default.json";
constexpr const char* kHelp = R"(NextEditor

  nexteditor                           open the folder of the last time
  nexteditor <folder or file>...       open a folder, and files in tabs
  nexteditor --empty                   open without a folder
  nexteditor --register                )" NEXT_HELP_OF_REGISTER R"(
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
  --accounts <folder>                  stands for the folder of the person, with the accounts of the agents
  --apart                              with --hidden: do what a window of the person does when it opens. It leaves the program
                                       that started it, and brings back the windows that were cut off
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
)";

struct Arguments {
    Host::Options window;
    fs::path root;
    std::vector<std::string> steps;
    /// The size of the window was given, so it does not go to where it was the last time.
    bool hasSize = false;
    /// Without a folder, and not the one of the last time.
    bool isEmpty = false;
    /// The window goes on when the editor ends whose agent or terminal opened it.
    bool isApart = false;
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

/// Text in UTF-8 with its separators as they are.
std::string PlainText(const fs::path& path) {
    const std::u8string letters = path.u8string();
    return {letters.begin(), letters.end()};
}

/// Options without a value. Returns false when the name is not one of them.
bool TakeSwitch(Arguments& arguments, std::string_view name) {
    if (name == "--hidden") return arguments.window.hidden = true;
    if (name == "--empty") return arguments.isEmpty = true;
    if (name == "--apart") return arguments.isApart = true;
    for (const std::string_view action : {"--help", "--register", "--unregister", "--operations"})
        if (name == action) return arguments.action = action.substr(2), true;
    return false;
}

std::vector<std::string> Words(const std::string& text) {
    std::istringstream stream(text);
    return {std::istream_iterator<std::string>(stream), {}};
}

/// Options followed by a value.
bool TakeValue(Arguments& arguments, std::string_view name, const std::string& value) {
    if (name == "--classes") arguments.classes = next::PathFrom(value).wstring();
    else if (name == "--forge") arguments.forge = value;
    else if (name == "--github") arguments.github = value;
    else if (name == "--host") arguments.host = Words(value);
    else if (name == "--claude") arguments.claude = value;
    else if (name == "--agy") arguments.agy = value;
    else if (name == "--acp") arguments.acp = value;
    else if (name == "--codex") arguments.codex = value;
    else if (name == "--accounts") arguments.accounts = next::PathFrom(value);
    else if (name == "--crash-report") arguments.crashReport = value;
    else if (name == "--hang-report") arguments.hangReport = value;
    else if (name == "--windows-log") arguments.windowsLog = next::PathFrom(value);
    else if (name == "--guard") arguments.guard = next::PathFrom(value);
    else if (name == "--try-every") arguments.pace.probe = std::atof(value.c_str());
    else if (name == "--log") arguments.log = next::PathFrom(value);
    else if (name == "--after-crash") arguments.afterCrash = next::PathFrom(value);
    else if (name == "--settings") arguments.settings = next::PathFrom(value);
    else if (name == "--start-menu") arguments.startMenu = next::PathFrom(value);
    else if (name == "--ready") arguments.ready = value;
    else if (name == "--update-problem") arguments.updateProblem = value;
    else if (name == "--set") arguments.forced.push_back(value);
    else if (name == "--root") arguments.root = next::PathFrom(value);
    else if (name == "--step") arguments.steps.push_back(value);
    else if (name == "--scale") arguments.window.scale = static_cast<float>(std::atof(value.c_str()));
    else if (name == "--size") return arguments.hasSize = std::sscanf(value.c_str(), "%dx%d", &arguments.window.width, &arguments.window.height) == 2;
    else return false;
    return true;
}

/// What belongs to this window alone, and not to the ones that it opens.
bool IsOnlyHere(std::string_view name) {
    constexpr std::string_view kNames[] = {"--empty", "--apart", "--step", "--ready", "--update-problem", "--after-crash", "--crash-report", "--hang-report", "--log"};
    return std::ranges::contains(kNames, name);
}

Arguments Parse(const std::vector<std::string>& values) {
    Arguments arguments;
    arguments.given = values;
    for (size_t i = 0; i < values.size() && arguments.wrong.empty(); ++i) {
        const std::string_view name = values[i];
        const size_t first = i;
        if (name.empty()) continue;
        if (!name.starts_with("--")) {
            arguments.targets.push_back(next::PathFrom(values[i]));
            continue;
        }
        if (!TakeSwitch(arguments, name)) {
            if (i + 1 < values.size() && TakeValue(arguments, name, values[i + 1])) ++i;
            else arguments.wrong = values[i];
        }
        if (!IsOnlyHere(name))
            for (size_t each = first; each <= i; ++each) arguments.carried.push_back(values[each]);
    }
    return arguments;
}

/// Says why the editor does not open, in the terminal or in a message.
int Refuse(const Arguments& arguments, const std::string& text) {
    if (!next::Print(text) && !arguments.window.hidden) next::ShowMessage(text, true);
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
    const fs::path data = arguments.window.hidden ? fs::path() : next::SettingsFolder();
    return data.empty() ? data : data / "NextEditor";
}

/// Checks keep their reports apart, so that they never push out the logs of the person.
fs::path ReportsOf(const fs::path& store) { return store.empty() ? next::OwnProgram().parent_path() / "reports-of-checks" : store / "reports"; }

/// What ends without a window.
int RunAction(const Arguments& arguments) {
    if (arguments.action == "help") {
        if (!next::Print(kHelp)) next::ShowMessage(kHelp, false);
        return EXIT_SUCCESS;
    }
    if (arguments.action == "operations") return next::Print(next::DescribeOperations().dump()) ? EXIT_SUCCESS : EXIT_FAILURE;
    const bool registers = arguments.action == "register";
    // A check has its own place for both.
    const std::wstring variables = arguments.classes == next::kUserClasses ? next::kUserVariables : arguments.classes + L"\\" + next::kUserVariables;
    const fs::path commands = arguments.root / "bin";
    std::string problem = registers ? next::RegisterMenu(arguments.root / "assets/icon.ico", arguments.classes) : next::UnregisterMenu(arguments.classes);
    if (problem.empty()) problem = registers ? next::AddToPath(commands, variables) : next::RemoveFromPath(commands, variables);
    if (!problem.empty()) return Refuse(arguments, next::kSystemWords.refused + problem);
    next::Print(registers ? next::kSystemWords.registered : next::kSystemWords.unregistered);
    return EXIT_SUCCESS;
}

/// The folder to open and the files for its tabs. Returns what is wrong with them.
std::string ChooseTargets(const Arguments& arguments, const next::SessionStore& sessions, fs::path& folder, std::vector<fs::path>& files) {
    std::error_code problem;
    for (const fs::path& target : arguments.targets) {
        const fs::path whole = fs::weakly_canonical(fs::absolute(target), problem);
        if (fs::is_directory(whole, problem)) {
            if (!folder.empty()) return "Only one folder can be opened in a window";
            folder = whole;
        } else if (fs::is_regular_file(whole, problem)) {
            files.push_back(whole);
        } else {
            return "There is no file or folder at " + next::PathText(target);
        }
    }
    if (arguments.targets.empty() && !arguments.isEmpty)
        if (const std::vector<fs::path> recent = sessions.Recent(); !recent.empty()) folder = recent.front();
    return "";
}

/// Declares and reads the settings.
std::string PrepareSettings(const Arguments& arguments, const fs::path& store, const fs::path& folder) {
    next::Settings& settings = next::GetSettings();
    if (const std::string problem = settings.Declare(arguments.root / kDefaults); !problem.empty()) return std::string(kDefaults) + " cannot be used: " + problem;
    settings.Declare(next::ShortcutSettings());
    settings.Open(store.empty() ? fs::path() : store / "settings.json", folder.empty() ? fs::path() : folder / ".nexteditor/settings.json");
    for (const std::string& assignment : arguments.forced)
        if (!settings.Force(assignment)) next::WriteLog("warning", "Settings", "--set " + assignment + " was not understood");
    return "";
}

/// An editor that nobody sees works for a check or for an agent, and never with the accounts of the person.
next::AssistantPlaces AgentPlaces(const Arguments& arguments, const fs::path& store, bool wasCutOff) {
    next::AssistantPlaces places;
    const fs::path home = next::HomeFolder();
    places.isOwnHome = !arguments.window.hidden && arguments.accounts.empty();
    places.home = places.isOwnHome && !home.empty() ? home : arguments.accounts;
    places.hasNoClaude = arguments.claude == "off" || (arguments.window.hidden && arguments.claude.empty());
    places.hasNoAgy = arguments.agy == "off" || (arguments.window.hidden && arguments.agy.empty());
    places.hasNoAcp = arguments.acp == "off" || (arguments.window.hidden && arguments.acp.empty());
    places.hasNoCodex = arguments.codex == "off" || (arguments.window.hidden && arguments.codex.empty());
    places.hasNone = places.hasNoClaude && places.hasNoAgy && places.hasNoAcp && places.hasNoCodex;
    if (!places.hasNoClaude) places.program = next::PathFrom(arguments.claude);
    if (!places.hasNoAgy) places.agyProgram = next::PathFrom(arguments.agy);
    if (!places.hasNoAcp) places.acpProgram = next::PathFrom(arguments.acp);
    if (!places.hasNoCodex) places.codexProgram = next::PathFrom(arguments.codex);
    places.store = store;
    if (arguments.window.hidden) {
        const auto given = [&](const char* name) { // by the check, whose windows come and go
            const auto found = std::ranges::find(arguments.host, name);
            return found == arguments.host.end() || found + 1 == arguments.host.end() ? "" : (found + 1)->c_str();
        };
        places.keepersOwner = *given("--owner") ? std::strtoul(given("--owner"), nullptr, 10) : next::OwnId();
        places.keepersIdle = std::strtod(given("--idle"), nullptr);
    }
    places.goesOn = wasCutOff || !arguments.afterCrash.empty() || !arguments.ready.empty();
    return places;
}

/// The accounts are those of the person, by default or by name.
bool IsHomeOfPerson(const fs::path& accounts) {
    const fs::path home = next::HomeFolder();
    std::error_code failed;
    return accounts.empty() || (!home.empty() && fs::equivalent(accounts, home, failed));
}

next::AgentLimits LimitsOfAgents() {
    const next::Settings& settings = next::GetSettings();
    return {settings.Number("agent.cpu-limit"), settings.Number("agent.memory-limit"), settings.Number("agent.program-limit")};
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
        if (const std::string problem = menu.empty() ? next::kSystemWords.noMenu : next::KeepShortcut(menu, folder); !problem.empty()) next::WriteLog("warning", "Shortcut", "The Start menu could not be written: " + problem);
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

/// Runs the window until it closes.
void RunWindow(Host& host, const Arguments& arguments, const fs::path& store, next::WindowEntry& entry, next::SessionStore& sessions, const fs::path& folder, const std::vector<fs::path>& files) {
    next::Recorder recorder; // before the agents, which end with the App, so that it has their end
    next::Watch watch;
    App app(host, arguments.root, folder);
    app.reports = ReportsOf(store);
    app.recent = sessions.Recent();
    if (!arguments.afterCrash.empty()) app.crash = next::ReadCrashSummary(arguments.afterCrash);
    if (arguments.github == "off") app.plugins.github.isOff = true;
    else if (!arguments.github.empty()) app.plugins.github = {arguments.github, arguments.github, false};
    const bool hasNoForge = arguments.forge == "off" || ((arguments.window.hidden || !arguments.steps.empty()) && arguments.forge.empty()); // a step never presses for the person
    app.pulls.Open(store, {hasNoForge, hasNoForge ? fs::path() : next::PathFrom(arguments.forge)});
    app.updates.Open(store, arguments.carried);
    app.link.Open(app, {.store = store, .forced = arguments.forced, .isHidden = arguments.window.hidden, .options = arguments.host});
    next::GetAgentCeiling().Open(next::HostIdOf(store), LimitsOfAgents());
    // A check has no windows of before: the others that run now are not its own.
    if (!store.empty()) recorder.Open(app.reports, std::format("NextEditor, process {}, {}", next::OwnId(), folder.empty() ? "no folder" : next::PathText(folder)), arguments.pace, next::GetAgentCeiling().All(), next::GetAgentCeiling().Own());
    OpenGuard(arguments, store, recorder);
    next::Later<std::vector<next::CrashSummary>> past;
    if (!store.empty()) past.Start([reports = app.reports, log = arguments.window.hidden || !arguments.windowsLog.empty() ? std::optional(arguments.windowsLog) : std::nullopt] { return next::LookBack(reports, log); });
    app.chat.shared.others.Open({store, arguments.host, arguments.window.hidden});
    app.chat.Open(app, AgentPlaces(arguments, store, entry.WasCutOff())); // before the session, whose tabs of the agent are its conversations
    if (!store.empty()) app.board.Open(store / "boards" / sessions.File().filename(), !arguments.steps.empty() && IsHomeOfPerson(arguments.accounts)); // a step never answers for the person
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
        next::WriteLog("info", "Session", next::kSystemWords.sessionEnds);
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
    // The settings are written only while no field has the keyboard, so a change such as a zoom from the box of the agent may still wait.
    next::GetSettings().Update(0, true);
}

} // namespace

namespace next {

int RunEditor(const std::vector<std::string>& given) {
    Arguments arguments = Parse(given);
    if (!arguments.crashReport.empty()) return ReportCrash(arguments);
    if (!arguments.hangReport.empty()) return next::WriteHangReport(arguments.hangReport, arguments.log);
    if (!arguments.wrong.empty()) return Refuse(arguments, arguments.wrong + " was not understood. 'nexteditor --help' shows what can be used");
    if (!arguments.steps.empty() && !arguments.window.hidden && arguments.settings.empty()) return Refuse(arguments, "--step stands for the person in a check, so it needs --hidden or --settings");
    arguments.root = arguments.root.empty() ? FindRoot() : fs::absolute(arguments.root);
    if (!arguments.action.empty()) return RunAction(arguments);

    const fs::path store = StoreOf(arguments), reports = ReportsOf(store);
    if (!store.empty()) next::MakeOwnFolder(store);
    next::StartCrashReports(reports, arguments.window.hidden);
    if (arguments.root.empty()) return Refuse(arguments, std::string("The files that come with the editor were not found: ") + kDefaults);
    next::SessionStore sessions(store);
    fs::path folder;
    std::vector<fs::path> files;
    if (const std::string problem = ChooseTargets(arguments, sessions, folder, files); !problem.empty()) return Refuse(arguments, problem);
    const bool comesBack = !arguments.afterCrash.empty() || !arguments.ready.empty();
    const bool isOfPerson = !arguments.window.hidden || arguments.isApart;
    // An agent or a check keeps its hidden editor as a child, and the updater waits for the process that it started.
    if (isOfPerson && !comesBack && (next::OpenInstalled(arguments.given) || next::StartApart())) return EXIT_SUCCESS;
    next::LeaveCurrentFolder();
    next::WindowEntry entry(store); // lives longer than the window, so that the next one of this folder finds the whole session
    const bool isBrought = !arguments.ready.empty();
    if (!entry.Take(folder, {.isOfPerson = isOfPerson && !isBrought, .isAnyFolder = isOfPerson && !isBrought && arguments.targets.empty() && !arguments.isEmpty, .isOnly = (isOfPerson || isBrought) && files.empty(), .isHidden = arguments.window.hidden, .carried = arguments.carried}))
        return next::SayReady(arguments.ready), EXIT_SUCCESS;
    next::OpenAgainAfterCrash(folder, arguments.carried);
    const std::jthread shortcut = KeepInStartMenu(arguments); // the disk may be slow, and the window does not wait for it
    sessions.Remember(folder);
    sessions.Open(folder);

    // Only a check hurries, and only while its steps do not wait. A hidden editor of an agent stays open for long, and rests between two frames.
    arguments.window.isPaced = arguments.window.hidden && arguments.steps.empty();
    Host host;
    if (!host.Open(arguments.window, arguments.root / "assets/icon.ico")) return Refuse(arguments, std::string("The window could not be created. ") + next::kSystemWords.graphics);
    // The names of the keys come from ImGui, which begins with the window.
    if (const std::string problem = PrepareSettings(arguments, store, folder); !problem.empty()) return Refuse(arguments, problem);
    next::KeepNewestLogs(reports, static_cast<int>(next::GetSettings().Number("reports.kept-logs")));
    next::WriteLog("info", "Host", std::format("{}, scale {}", host.GraphicsCard(), host.Scale()));
    if (const std::optional<next::WindowPlace> place = sessions.Window(); place && !arguments.hasSize) host.PutAt(*place), next::WriteLog("info", "Host", "Window asked at " + next::PlaceText(*place));
    ImGui::GetIO().IniFilename = nullptr; // the session has where everything is
    next::LoadFonts(PlainText(arguments.root / "assets/icons/lucide.ttf").c_str());
    next::ApplyTheme(host.Scale());
    RunWindow(host, arguments, store, entry, sessions, folder, files);
    return EXIT_SUCCESS;
}

} // namespace next

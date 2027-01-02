#include "app/app.h"
#include "code/script_run.h"
#include "machines/container.h"
#include "platform/files.h"
#include "platform/later.h"
#include "platform/process.h"
#include "remote/keepers.h"
#include "settings/settings.h"
#include "terminal/container_place.h"
#include "terminal/container_ports.h"
#include "terminal/shell_kinds.h"
#include "terminal/shells.h"
#include "terminal/terminal.h"
#include "terminal/terminal_screen.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <optional>
#include <thread>

namespace next {
namespace {

/// A folder that does not answer for so long is not waited for.
constexpr double kLongestLook = 3;
/// Closing waits at most so long for docker.
constexpr auto kLongestAnswer = std::chrono::seconds(2);
/// Lines of a shell that come back with the session.
constexpr size_t kKeptLines = 300;

// ─── Shells ─────────────────────────────────────────────────────────────────

void SayStarted(Shell& shell, const std::string& problem) {
    if (!problem.empty()) shell.problem = "The terminal could not be started: " + problem;
}

void StartShell(const App& app, Shell& shell, const fs::path& folder) {
    shell.folder = folder;
    if (shell.screen.IsResizing()) shell.screen.FinishResize(); // nothing draws it again before the program starts
    const auto& shared = app.chat.shared;
    // Docker writes an advert under a terminal that ends, without this.
    const std::wstring variables = shell.box.place.container.empty() ? std::wstring() : VariablesWith({L"DOCKER_CLI_HINTS"}, {L"DOCKER_CLI_HINTS=false"});
    SayStarted(shell, shell.console.Start(PlaceOfKeepers(shared.store, shared.keepersOwner, shared.keepersIdle), {shell.kind.program, shell.kind.arguments, folder, variables}, shell.columns, shell.rows));
}

/// Starts it in its folder of before, or in the usual one when that is gone or does not answer.
void StartWhenKnown(const App& app, Shell& shell) {
    const std::optional<bool> isThere = shell.looking.Take();
    if (!isThere && ImGui::GetTime() - shell.lookingSince < kLongestLook) return;
    shell.looking.Drop();
    if (isThere.value_or(false)) return StartShell(app, shell, fs::path(shell.folder));
    const fs::path usual = StartFolder(app);
    if (!shell.notice.empty()) shell.notice += ". ";
    shell.notice += std::format("{} {}, so this terminal opened in {}", PathText(shell.folder), isThere ? "is gone" : "does not answer", PathText(usual));
    StartShell(app, shell, usual);
}

/// Starts a new program under the lines of before, in the folder of then when that is still there.
void StartAfter(const App& app, Shell& shell, const Before& before) {
    if (!before.lines.empty()) {
        std::string text = "\x1b[2m";
        for (const std::string& line : before.lines) text += line + "\r\n";
        // The new shell begins with an empty screen, so the lines go above it.
        shell.screen.Write(text + "\x1b[0m" + std::string(static_cast<size_t>(shell.rows), '\n') + "\x1b[H");
    }
    if (!before.inside.container.empty()) { // a container starts only when the person opens a terminal in it
        shell.folder = before.folder, shell.problem = "What ran in the container has ended. Open it again from the menu of a new terminal";
        if (!shell.refusing.empty()) shell.problem.clear(), shell.box.asking.Drop(), shell.box.place = {}, shell.notice = "What ran here still runs, and only the editor that started it, at another place on the disk, can have it again";
        return;
    }
    shell.notice = before.gone;
    if (before.folder.empty()) return StartShell(app, shell, StartFolder(app));
    shell.folder = before.folder, shell.lookingSince = ImGui::GetTime();
    shell.looking.Start([folder = before.folder] {
        std::error_code problem;
        return fs::is_directory(folder, problem);
    });
}

/// The keeper has no program for this shell, so it gets one in another way.
void StartOtherwise(App& app, Shell& shell, const std::string& why) {
    if (std::optional<Before> before = std::exchange(shell.comesBack, {})) {
        if (shell.console.Kept()->IsRefused()) {
            shell.refusing = before->keeper;
            before->gone = "What ran here still runs, and only the editor that started it, at another place on the disk, can have it again. This is a new terminal";
            app.Log(LogLevel::Warning, "Terminal", std::format("{} was not given back: {}", shell.name, why));
        }
        return StartAfter(app, shell, *before);
    }
    app.Log(LogLevel::Info, "Terminal", std::format("{} ends with the window, because nothing keeps it: {}", shell.name, why));
    SayStarted(shell, shell.console.StartWithout());
}

/// Gives the screen what a program said that goes on without a window. What it said before this window came is for the size of then, and its
/// questions had their answers from the window of then.
void TakeKept(Shell& shell, KeptTerminal& console) {
    const std::string text = console.Read();
    if (const KeptTerminal::Size size = console.SizeBefore(); shell.comesBack && !shell.hasSizeBefore && size.columns > 0 && size.rows > 0) {
        shell.columns = size.columns, shell.rows = size.rows, shell.hasSizeBefore = true;
        shell.screen = TerminalScreen(size.columns, size.rows, static_cast<size_t>(GetSettings().Number("terminal.kept-lines")));
    }
    Take(shell, text);
    if (const std::string answers = shell.screen.TakeAnswers(); !console.WasBefore()) shell.console.Write(answers);
    if (shell.comesBack && console.HasAllBefore()) shell.comesBack.reset(), shell.isFitted = shell.wantsSize = true;
}

/// Says that the container of these shells is not there any more. Returns them, to be closed.
std::vector<int> LeaveContainer(const fs::path& file, const std::string& unless) {
    std::vector<int> left;
    for (Shell& shell : All().shells) {
        if (shell.kind.devcontainer != file || shell.box.place.container.empty() || shell.box.place.container == unless) continue;
        All().containers.erase(shell.box.place.container);
        EndPorts(shell.box.place.container);
        shell.box.isOurs = false, left.push_back(shell.id);
    }
    return left;
}

/// The container runs, so the terminal opens in it. What its commands still say goes on in a shell beside it in the list.
void EnterContainer(App& app, Shell& shell, const ReadyContainer& ready) {
    ContainerWork work = *std::exchange(shell.box.work, {});
    Terminals& all = All();
    ContainerPlace& place = shell.box.place;
    place = {ready.context, ready.run.container, NewRun(), ready.stopsWithWindow};
    shell.box.isOurs = true, all.containers[place.container] = place;
    BeginPorts(place, shell.kind.devcontainer, NameOfContainer(app.folder, shell.kind.devcontainer), ready.ports);
    shell.kind.program = FindDocker(), shell.kind.arguments = TerminalArguments(ready, place.run);
    shell.notice = ready.notice;
    // Its terminal begins with an empty screen, so what the work said goes above it.
    shell.screen.Write("\x1b[0m" + std::string(static_cast<size_t>(shell.rows), '\n') + "\x1b[H");
    StartShell(app, shell, fs::path(shell.folder));
    if (work.IsOver() && work.Problem().empty()) return;
    const auto at = std::ranges::find(all.shells, shell.id, &Shell::id);
    Shell& rest = *all.shells.emplace(std::next(at), all.columns, all.rows, static_cast<size_t>(GetSettings().Number("terminal.kept-lines")));
    rest.id = rest.group = ++all.last;
    rest.name = shell.name + ", its commands";
    rest.kind = {rest.name, {}, {}, FolderFrom::Nobody, shell.kind.devcontainer};
    rest.folder = shell.folder, rest.box.work = std::move(work), rest.box.isRest = true;
}

/// Shows what the work says until a terminal can open. Returns the shells that close now.
std::vector<int> FollowWork(App& app, Shell& shell) {
    ContainerWork& work = *shell.box.work;
    const bool isOver = work.IsOver(); // asked before reading, so that the last lines are not lost
    Take(shell, work.TakeText());
    if (const std::optional<ReadyContainer> ready = work.TakeReady()) {
        EnterContainer(app, shell, *ready);
        return LeaveContainer(shell.kind.devcontainer, ready->run.container);
    }
    if (!isOver) return {};
    shell.problem = work.Problem();
    shell.box.work.reset();
    if (!shell.problem.empty()) return {};
    std::vector<int> closes{shell.id};
    if (shell.box.isRest || shell.box.deed == ContainerDeed::Open || shell.box.deed == ContainerDeed::Rebuild) return closes; // the person said No
    for (const int id : LeaveContainer(shell.kind.devcontainer, "")) closes.push_back(id);
    app.Notify(LogLevel::Info, "Container", std::format("{} {}", shell.kind.name, shell.box.deed == ContainerDeed::Stop ? "stopped" : "was taken away"));
    return closes;
}

} // namespace

Terminals& All() {
    static Terminals terminals;
    return terminals;
}

Shell* Shown() {
    const auto found = std::ranges::find(All().shells, All().shown, &Shell::id);
    return found == All().shells.end() ? nullptr : &*found;
}

/// The open folder, or the one of the person.
fs::path StartFolder(const App& app) {
    std::error_code problem;
    if (app.HasFolder() && fs::is_directory(app.folder, problem)) return app.folder;
#ifdef _WIN32
    const wchar_t* home = _wgetenv(L"USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return home ? fs::path(home) : fs::path();
}

void FollowFolder(Shell& shell) {
    const FolderFrom from = shell.kind.folder;
    const fs::path now = from == FolderFrom::Text ? PathFrom(shell.screen.Folder()) : from == FolderFrom::Nobody ? fs::path() : shell.console.Folder(from == FolderFrom::Child);
    if (now.is_absolute()) shell.folder = now;
}

/// Begins what makes the container, in a shell that has no program yet.
void StartWork(const App& app, Shell& shell, ContainerDeed deed) {
    // The first terminal of a window runs postAttachCommand.
    const bool isFirst = std::ranges::none_of(All().shells, [&](const Shell& each) { return each.id != shell.id && each.kind.devcontainer == shell.kind.devcontainer && each.problem.empty(); });
    shell.folder = app.folder, shell.box.deed = deed;
    shell.box.work.emplace().Start(deed, {FindDocker(), app.chat.shared.store, app.folder, shell.kind.devcontainer}, isFirst);
}

/// The new one is on the right of `beside`, or alone.
void Open(const App& app, const ShellKind& kind, const Shell* beside, const Before& before) {
    Terminals& all = All();
    const auto place = beside ? std::next(std::ranges::find(all.shells, beside->id, &Shell::id)) : all.shells.end();
    Shell& shell = *all.shells.emplace(place, all.columns, all.rows, static_cast<size_t>(GetSettings().Number("terminal.kept-lines")));
    shell.id = all.shown = ++all.last;
    shell.group = beside ? beside->group : shell.id;
    if (beside) shell.share = beside->share;
    all.wantsFocus = true;
    shell.name = kind.name;
    shell.kind = kind;
    shell.box.place = before.inside;
    if (!before.inside.container.empty()) shell.box.asking.Start([place = before.inside, project = app.folder, file = kind.devcontainer] { return LookAtContainer(place, project, file); });
    else if (!kind.devcontainer.empty()) return StartWork(app, shell, ContainerDeed::Open);
    if (before.keeper.empty() || !shell.console.Attach(before.keeper)) return StartAfter(app, shell, before);
    shell.folder = before.folder, shell.comesBack = before;
}

void CloseShell(int id) {
    Terminals& all = All();
    const auto found = std::ranges::find(all.shells, id, &Shell::id);
    if (found == all.shells.end()) return;
    if (found->box.work) found->box.work->Stop();
    if (found->box.isOurs) EndRuns(found->box.place, {found->box.place.run}, false); // the end of docker exec leaves it there
    const int group = found->group;
    const auto next = all.shells.erase(found);
    if (TerminalHasKeys() && !all.shells.empty()) all.wantsFocus = true; // the person goes on typing in the one that stays
    if (all.shown != id) return;
    // The one beside it comes first.
    const bool isBeforeBeside = next != all.shells.begin() && std::prev(next)->group == group;
    if (all.shells.empty()) all.shown = 0;
    else if (next == all.shells.end() || (next->group != group && isBeforeBeside)) all.shown = std::prev(next)->id;
    else all.shown = next->id;
}

/// As VS Code does when nothing is left to show, after "exit" too.
void HideWhenEmpty(App& app) {
    if (All().shells.empty() && !HasScriptOutput() && app.panels.tab == BottomTab::Terminal) app.panels.bottom = false;
}

/// Gives the text to the screen of the shell. What the person selected and looks at stays, also when the lines wrap again.
void Take(Shell& shell, std::string_view text) {
    TerminalScreen& screen = shell.screen;
    const size_t before = shell.top - std::min(shell.top, screen.Forgotten());
    screen.marks = {{shell.top, 0}, shell.from.value_or(Place{}), shell.to};
    screen.Write(text);
    if (screen.IsResizing() && ImGui::GetTime() - shell.sizeAsked > kLongestRedraw) screen.FinishResize();
    shell.top = std::max(screen.marks[0].row, screen.Forgotten());
    if (shell.from) shell.from = screen.marks[1], shell.to = screen.marks[2];
    if (shell.from && std::min(*shell.from, shell.to).row < screen.Forgotten()) shell.from.reset();
    shell.hasMoved |= shell.top - screen.Forgotten() != before;
}

void ReadShells(App& app) {
    Terminals& all = All();
    std::vector<int> ended;
    for (Shell& shell : all.shells) {
        if (const std::optional<KnownContainer> known = shell.box.asking.Take(); known && known->isOurs) {
            shell.box.isOurs = true, all.containers.try_emplace(shell.box.place.container, shell.box.place);
            if (known->isRunning && shell.problem.empty() && !app.containers.isDriven) BeginPorts(shell.box.place, shell.kind.devcontainer, NameOfContainer(app.folder, shell.kind.devcontainer), known->ports);
        }
        if (!shell.problem.empty()) continue;
        if (shell.box.work) {
            for (const int id : FollowWork(app, shell)) ended.push_back(id);
            continue;
        }
        if (shell.looking.IsWorking()) {
            StartWhenKnown(app, shell);
            continue;
        }
        if (const std::string why = shell.console.Refusal(); !why.empty()) {
            StartOtherwise(app, shell, why);
            continue;
        }
        const bool isRunning = shell.console.IsRunning(); // asked before reading, so that the last lines are not lost
        if (KeptTerminal* kept = shell.console.Kept()) TakeKept(shell, *kept);
        else Take(shell, shell.console.Read()), shell.console.Write(shell.screen.TakeAnswers());
        if (isRunning) continue;
        if (const std::string problem = shell.console.Kept() ? shell.console.Kept()->Problem() : ""; !problem.empty()) shell.problem = std::format("{} is not here any more. {}", shell.name, problem);
        else if (const unsigned long code = shell.console.ExitCode()) shell.problem = std::format("{} ended with code {}", shell.name, code);
        else ended.push_back(shell.id);
    }
    for (const int id : ended) CloseShell(id);
    if (!ended.empty()) HideWhenEmpty(app);
}

Json KeepTerminals() {
    Json list = Json::array();
    size_t shown = 0;
    bool isKept = false;
    for (Shell& shell : All().shells) {
        if (!shell.problem.empty() || shell.box.work) continue; // a container that is not ready starts again only when the person says so
        if (!shell.comesBack) FollowFolder(shell);
        if (shell.id == All().shown) shown = list.size();
        Json lines = Json::array();
        size_t end = shell.screen.IsFullScreen() ? 0 : shell.screen.Count(); // a program had the whole screen, and it is gone
        while (end && shell.screen.TextOf(end - 1).empty()) --end;
        std::string line;
        for (size_t i = end > kKeptLines ? end - kKeptLines : 0; i < end; ++i) {
            line += shell.screen.TextOf(i);
            if (!shell.screen.Row(i).isWrapped || i + 1 == end) lines.push_back(std::exchange(line, {}));
        }
        if (shell.comesBack) lines = shell.comesBack->lines;
        list.push_back({{"shell", shell.kind.name}, {"name", shell.name}, {"group", shell.group}, {"share", shell.share}, {"folder", PathText(shell.folder)}, {"lines", std::move(lines)}});
        if (const std::string keeper = shell.console.Keeper(); !keeper.empty()) list.back()["keeper"] = keeper, isKept = true;
        if (const ContainerPlace& place = shell.box.place; !place.container.empty()) list.back()["container"] = {{"file", PathText(shell.kind.devcontainer)}, {"context", place.context}, {"id", place.container}, {"run", place.run}, {"stops", place.stops}};
    }
    Json kept = {{"list", std::move(list)}, {"shown", shown}};
    if (isKept) kept["window"] = OwnId(), kept["born"] = OwnBirth();
    return kept;
}

void EndTerminals(bool goOn) {
    EndAllPorts();
    // A window that closes right after it opened still hears from docker whose container it is, or that one would run on.
    const auto until = std::chrono::steady_clock::now() + kLongestAnswer;
    for (Shell& shell : All().shells) {
        while (shell.box.asking.IsWorking()) {
            if (const std::optional<KnownContainer> known = shell.box.asking.Take()) shell.box.isOurs = known->isOurs;
            else if (std::chrono::steady_clock::now() > until) break;
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    std::map<std::string, std::vector<std::string>> ends; // of each container, what ends in it
    for (const auto& [container, place] : All().containers) ends[container];
    std::vector<std::string> stay;
    for (Shell& shell : All().shells) {
        KeptTerminal* kept = shell.console.Kept();
        if (kept) goOn ? kept->Leave() : kept->Kill();
        const ContainerPlace& place = shell.box.place;
        if (goOn && kept && shell.problem.empty()) stay.push_back(place.container);
        else if (shell.box.isOurs) ends[place.container].push_back(place.run), All().containers.try_emplace(place.container, place);
    }
    for (const auto& [container, runs] : ends) {
        const ContainerPlace& place = All().containers.at(container);
        const bool stops = place.stops && !std::ranges::contains(stay, container);
        if (stops || !runs.empty()) EndRuns(place, runs, stops);
    }
}

bool HasOtherWindow(const Json& terminals) {
    const Json& list = terminals.at("list");
    const auto first = std::ranges::find_if(list, [](const Json& each) { return !each.value("keeper", "").empty(); });
    return IsWithAnother(terminals.value("window", 0UL), terminals.value("born", ""), first == list.end() ? "" : first->value("keeper", ""));
}

void RestoreTerminals(App& app, const Json& kept) {
    const std::vector<ShellKind> kinds = FindShells();
    const size_t wanted = kept.at("shown").get<size_t>();
    int shown = 0, last = 0; // group of the one before
    size_t at = 0;
    // A second window with the same folder leaves the programs to the first, which is still there.
    const bool isOfAnother = HasOtherWindow(kept);
    for (const Json& each : kept.at("list")) {
        const bool isShown = at++ == wanted;
        const int group = each.value("group", 0);
        const Shell* beside = group && group == last ? Shown() : nullptr;
        const auto kind = std::ranges::find(kinds, each.at("shell").get<std::string>(), &ShellKind::name);
        Before before{.lines = each.at("lines").get<std::vector<std::string>>(), .folder = PathFrom(each.value("folder", "")).make_preferred(), .keeper = isOfAnother ? "" : each.value("keeper", ""), .gone = "", .inside = {}};
        if (!before.keeper.empty()) before.gone = KeptProcess::WasAlone(app.chat.shared.store, before.keeper) ? "No window was open for too long, so what ran here was ended. This is a new terminal" : "What ran here ended with the program that kept it. This is a new terminal";
        ShellKind opens = kind != kinds.end() ? *kind : UsualShell();
        if (const auto inside = each.find("container"); inside != each.end()) {
            before.inside = {inside->value("context", ""), inside->value("id", ""), inside->value("run", ""), inside->value("stops", false)};
            if (isOfAnother || !IsWellFormed(before.inside)) continue;
            // A file that is not of this project is not opened again by Split.
            const fs::path file = PathFrom(inside->value("file", "")).make_preferred();
            const std::vector<fs::path> files = FindDevcontainers(app.folder);
            const auto own = std::ranges::find_if(files, [&](const fs::path& other) { return PathText(other) == PathText(file); });
            opens = {each.at("shell").get<std::string>(), {}, {}, FolderFrom::Nobody, own == files.end() ? fs::path() : *own};
        }
        Open(app, opens, beside, before);
        Shown()->share = std::clamp(each.value("share", 1.0f), 0.01f, 100.0f);
        if (const std::string name = each.value("name", ""); !name.empty() && name != each.at("shell").get<std::string>()) Shown()->name = name;
        last = group; // not of one that was left out
        if (isShown) shown = All().shown;
    }
    if (shown) All().shown = shown;
    All().wantsFocus = false;
}

} // namespace next

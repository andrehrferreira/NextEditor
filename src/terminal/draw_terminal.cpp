#include "agent/tool_look.h"
#include "app/app.h"
#include "app/commands.h"
#include "app/panels.h"
#include "code/script_run.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/later.h"
#include "platform/places.h"
#include "platform/process.h"
#include "remote/keepers.h"
#include "settings/settings.h"
#include "terminal/shell_console.h"
#include "terminal/shell_kinds.h"
#include "terminal/sign_fonts.h"
#include "terminal/terminal.h"
#include "terminal/terminal_links.h"
#include "terminal/terminal_screen.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <list>
#include <optional>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr float kListWidth = 160;
/// Between two shells side by side, where the mouse changes their width.
constexpr float kEdge = 7;
constexpr float kNarrowestShell = 80;
constexpr float kFindWidth = 340, kFindHeight = 34;
/// Height of a row compared with the letter, as in the terminal of VS Code.
constexpr float kRowOfLetter = 1.2f;
constexpr double kSizeSettles = 0.12;
/// The terminal of Windows draws again at once. One that did not has nothing to draw.
constexpr double kLongestRedraw = 2;
/// A folder that does not answer for so long is not waited for.
constexpr double kLongestLook = 3;
constexpr int kWheelRows = 3;
constexpr float kPasteWidth = 560;
/// What the question before a paste shows of it.
constexpr int kPasteLines = 5;
/// Cells that a sign can fill when nothing follows it.
constexpr float kRoomAlone = 1.4f;
constexpr int kSmallestColumns = 20;
constexpr int kSmallestRows = 2;
/// Lines of a shell that come back with the session.
constexpr size_t kKeptLines = 300;
constexpr ImU32 kSelected = IM_COL32(38, 79, 120, 255);

using Place = TerminalPlace;

/// What a shell of the session before left.
struct Before {
    std::vector<std::string> lines;
    fs::path folder;
    /// What has its program, which goes on. Empty when it ended with its window.
    std::string keeper;
    /// Says what happened when that keeper is gone.
    std::string gone;
};

struct Shell {
    Shell(int columns, int rows, size_t kept) : screen(columns, rows, kept), columns(columns), rows(rows) {}

    ShellConsole console;
    TerminalScreen screen;
    /// The one of its program, until the person gives it another.
    std::string name;
    ShellKind kind;
    /// Why it ended or did not start. The shell stays, so that the person can read it.
    std::string problem;
    /// The last folder that it was known to be in.
    fs::path folder;
    /// Shown over its last lines until the person types in it.
    std::string notice;
    /// What still has the program of before and does not let this window in. The notice offers to end it.
    std::string refusing;
    /// There while its keeper gives what its program said before this window came.
    std::optional<Before> comesBack;
    /// The screen has the size that it had in the window of before.
    bool hasSizeBefore = false;
    /// It came back, so it is told its size also when that is the same: then its program draws itself again.
    bool wantsSize = false;
    /// If the folder is still there, asked outside of the window: a drive of the network can take long to say it. The program
    /// starts after the answer.
    Later<bool> looking;
    double lookingSince = 0;
    int columns;
    int rows;
    /// The size that its place on the panel has, and since when.
    int placeColumns = 0;
    int placeRows = 0;
    double sizeChanged = 0;
    /// When the terminal of Windows was asked for the size.
    double sizeAsked = 0;
    /// It had the size of the panel once. Until then it takes it at once, before it writes for another.
    bool isFitted = false;
    int id = 0;
    /// Those with the same number are side by side, one after the other in the list.
    int group = 0;
    /// What it takes of the width, compared with the others of its group.
    float share = 1;
    /// Where the mouse went down to select.
    std::optional<Place> pressed;
    /// Button of the mouse that its program knows to be down, and where the mouse was for it.
    int heldButton = -1;
    ImVec2 lastMouse;
    /// The end of the text is on the screen, and stays there when more comes.
    bool followsEnd = true;
    std::optional<Place> from;
    Place to;
    /// Goes to the middle of the panel in the next frame.
    std::optional<size_t> rowToShow;
    /// The first row on the panel. It is there again in the next frame when the rows before it changed.
    size_t top = 0;
    bool hasMoved = false;
};

struct Terminals {
    std::list<Shell> shells;
    /// Id of the shell on the screen, 0 for the output of a script.
    int shown = 0;
    int last = 0;
    int columns = 80;
    int rows = 24;
    /// Frame when a shell last had the keys.
    int keysFrame = -10;
    bool wantsFocus = false;
    /// Last frame in which the panel was on the screen.
    int drawnFrame = -10;
    /// What the menu of the new terminal offers, looked for when it opens.
    std::vector<ShellKind> kinds;
    bool isFinding = false;
    bool wantsFindFocus = false;
    std::string wanted;
    /// How many places have the text, and which one of them is selected, from 1. For the text that was looked for last.
    size_t foundCount = 0;
    size_t foundAt = 0;
    /// Lines that the person wants to paste in a shell that would run them at once, until the answer.
    std::string paste;
    int pastesTo = 0;
};

Terminals& All() {
    static Terminals terminals;
    return terminals;
}

Shell* Shown() {
    const auto found = std::ranges::find(All().shells, All().shown, &Shell::id);
    return found == All().shells.end() ? nullptr : &*found;
}

// ─── Shells ─────────────────────────────────────────────────────────────────

/// The open folder, or the one of the person.
fs::path StartFolder(const App& app) {
    std::error_code problem;
    if (app.HasFolder() && fs::is_directory(app.folder, problem)) return app.folder;
    return HomeFolder();
}

void FollowFolder(Shell& shell) {
    const FolderFrom from = shell.kind.folder;
    const fs::path now = from == FolderFrom::Text ? PathFrom(shell.screen.Folder()) : from == FolderFrom::Nobody ? fs::path() : shell.console.Folder(from == FolderFrom::Child);
    if (now.is_absolute()) shell.folder = now;
}

void SayStarted(Shell& shell, const std::string& problem) {
    if (!problem.empty()) shell.problem = "The terminal could not be started: " + problem;
}

void StartShell(const App& app, Shell& shell, const fs::path& folder) {
    shell.folder = folder;
    if (shell.screen.IsResizing()) shell.screen.FinishResize(); // nothing draws it again before the program starts
    const auto& shared = app.chat.shared;
    SayStarted(shell, shell.console.Start(PlaceOfKeepers(shared.store, shared.keepersOwner, shared.keepersIdle), {shell.kind.program, shell.kind.arguments, folder}, shell.columns, shell.rows));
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
    shell.notice = before.gone;
    if (before.folder.empty()) return StartShell(app, shell, StartFolder(app));
    shell.folder = before.folder, shell.lookingSince = ImGui::GetTime();
    shell.looking.Start([folder = before.folder] {
        std::error_code problem;
        return fs::is_directory(folder, problem);
    });
}

/// The new one is on the right of `beside`, or alone.
void Open(const App& app, const ShellKind& kind, const Shell* beside = nullptr, const Before& before = {}) {
    Terminals& all = All();
    const auto place = beside ? std::next(std::ranges::find(all.shells, beside->id, &Shell::id)) : all.shells.end();
    Shell& shell = *all.shells.emplace(place, all.columns, all.rows, static_cast<size_t>(GetSettings().Number("terminal.kept-lines")));
    shell.id = all.shown = ++all.last;
    shell.group = beside ? beside->group : shell.id;
    if (beside) shell.share = beside->share;
    all.wantsFocus = true;
    shell.name = kind.name;
    shell.kind = kind;
    if (before.keeper.empty() || !shell.console.Attach(before.keeper)) return StartAfter(app, shell, before);
    shell.folder = before.folder, shell.comesBack = before;
}

void CloseShell(int id) {
    Terminals& all = All();
    const auto found = std::ranges::find(all.shells, id, &Shell::id);
    if (found == all.shells.end()) return;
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
    if (screen.IsResizing() && (!PseudoConsole::DrawsAgain() || ImGui::GetTime() - shell.sizeAsked > kLongestRedraw)) screen.FinishResize();
    shell.top = std::max(screen.marks[0].row, screen.Forgotten());
    if (shell.from) shell.from = screen.marks[1], shell.to = screen.marks[2];
    if (shell.from && std::min(*shell.from, shell.to).row < screen.Forgotten()) shell.from.reset();
    shell.hasMoved |= shell.top - screen.Forgotten() != before;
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

void ReadShells(App& app) {
    Terminals& all = All();
    std::vector<int> ended;
    for (Shell& shell : all.shells) {
        if (!shell.problem.empty()) continue;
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

// ─── Keys ───────────────────────────────────────────────────────────────────

/// What a terminal sends for a key that is not a letter. @ref Dickey, Moy "XTerm Control Sequences", "PC-Style Function Keys"
std::string SequenceOf(ImGuiKey key, bool hasApplicationKeys) {
    const ImGuiIO& io = ImGui::GetIO();
    const int modifiers = 1 + (io.KeyShift ? 1 : 0) + (io.KeyAlt ? 2 : 0) + (io.KeyCtrl ? 4 : 0);
    const auto letter = [&](char end) { return modifiers > 1 ? std::format("\x1b[1;{}{}", modifiers, end) : std::format("\x1b{}{}", hasApplicationKeys ? 'O' : '[', end); };
    const auto number = [&](int code) { return modifiers > 1 ? std::format("\x1b[{};{}~", code, modifiers) : std::format("\x1b[{}~", code); };
    const auto function = [&](char end) { return modifiers > 1 ? std::format("\x1b[1;{}{}", modifiers, end) : std::format("\x1bO{}", end); };
    switch (key) {
    case ImGuiKey_UpArrow: return letter('A');
    case ImGuiKey_DownArrow: return letter('B');
    case ImGuiKey_RightArrow: return letter('C');
    case ImGuiKey_LeftArrow: return letter('D');
    case ImGuiKey_Home: return letter('H');
    case ImGuiKey_End: return letter('F');
    case ImGuiKey_Insert: return number(2);
    case ImGuiKey_Delete: return number(3);
    case ImGuiKey_PageUp: return number(5);
    case ImGuiKey_PageDown: return number(6);
    case ImGuiKey_F1: return function('P');
    case ImGuiKey_F2: return function('Q');
    case ImGuiKey_F3: return function('R');
    case ImGuiKey_F4: return function('S');
    case ImGuiKey_F5: return number(15);
    case ImGuiKey_F6: return number(17);
    case ImGuiKey_F7: return number(18);
    case ImGuiKey_F8: return number(19);
    case ImGuiKey_F9: return number(20);
    case ImGuiKey_F10: return number(21);
    case ImGuiKey_F11: return number(23);
    case ImGuiKey_F12: return number(24);
    case ImGuiKey_Space: return io.KeyCtrl && !io.KeyAlt ? std::string(1, '\0') : ""; // without Ctrl it comes as a letter
    case ImGuiKey_Enter: case ImGuiKey_KeypadEnter: return io.KeyAlt ? "\x1b\r" : "\r";
    case ImGuiKey_Escape: return "\x1b";
    case ImGuiKey_Tab: return io.KeyShift ? "\x1b[Z" : "\t";
    case ImGuiKey_Backspace: return io.KeyCtrl ? "\x17" : io.KeyAlt ? "\x1b\x7f" : "\x7f"; // with Ctrl a whole word goes
    default: return "";
    }
}

std::string SelectedText(const Shell& shell) {
    if (!shell.from) return "";
    const auto [first, last] = std::minmax(*shell.from, shell.to);
    std::string text;
    for (size_t row = first.row; row <= last.row && row >= shell.screen.Forgotten() && row - shell.screen.Forgotten() < shell.screen.Count(); ++row) {
        const TerminalRow& cells = shell.screen.Row(row - shell.screen.Forgotten());
        const int start = row == first.row ? first.column : 0, end = row == last.row ? last.column : static_cast<int>(cells.cells.size());
        std::string line;
        for (int column = start; column < std::min(end, static_cast<int>(cells.cells.size())); ++column) {
            const TerminalCell& cell = cells.cells[static_cast<size_t>(column)];
            if (cell.isContinued) continue;
            char letter[5] = {};
            ImTextCharToUtf8(letter, cell.letter);
            line += letter;
        }
        if (!cells.isWrapped || row == last.row) line.erase(line.find_last_not_of(' ') + 1);
        text += line;
        if (row != last.row && !cells.isWrapped) text += "\n";
    }
    return text;
}

bool Copy(Shell& shell) {
    const std::string text = SelectedText(shell);
    if (text.empty()) return false;
    ImGui::SetClipboardText(text.c_str());
    shell.from.reset();
    return true;
}

void Paste(Shell& shell) {
    const char* clipboard = ImGui::GetClipboardText();
    if (!clipboard) return;
    std::string text;
    for (const char* letter = clipboard; *letter; ++letter) {
        if (*letter == '\n' && (letter == clipboard || letter[-1] != '\r')) text += '\r';
        else if (*letter != '\n' && *letter != '\x1b') text += *letter; // an escape could end the marks of the paste
    }
    if (shell.screen.MarksPaste()) return void(shell.console.Write("\x1b[200~" + text + "\x1b[201~"));
    if (text.find('\r') == std::string::npos) return void(shell.console.Write(text));
    All().paste = std::move(text), All().pastesTo = shell.id;
}

/// Asks before the shell runs lines that were only pasted, as VS Code does.
void AskPaste() {
    Terminals& all = All();
    if (all.paste.empty()) return;
    constexpr const char* kTitle = "Paste more than one line?";
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(kPasteWidth), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool pastes = false, stays = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        Muted("The shell runs each line as soon as it comes:");
        size_t from = 0;
        int shown = 0;
        for (; from < all.paste.size() && shown < kPasteLines; ++shown) {
            const size_t end = std::min(all.paste.find('\r', from), all.paste.size());
            ImGui::TextUnformatted(all.paste.data() + from, all.paste.data() + end);
            from = end + 1;
        }
        if (from < all.paste.size()) Muted(std::format("and {} more", std::ranges::count(all.paste.substr(from), '\r') + (all.paste.back() == '\r' ? 0 : 1)).c_str());
        ImGui::Spacing();
        pastes = TextButton(icon::kSquareTerminal, "Paste", true) || ImGui::Shortcut(ImGuiKey_Enter);
        ImGui::SameLine();
        if (TextButton(icon::kMinus, "Paste as one line")) std::ranges::replace(all.paste, '\r', ' '), pastes = true;
        ImGui::SameLine();
        stays = TextButton(icon::kX, "Cancel") || ImGui::Shortcut(ImGuiKey_Escape);
        if (pastes || stays) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (!pastes && !stays) return;
    const std::string text = std::exchange(all.paste, {});
    const auto shell = std::ranges::find(all.shells, all.pastesTo, &Shell::id);
    if (pastes && shell != all.shells.end()) shell->console.Write(text);
    all.wantsFocus = true;
}

/// Shift+PageUp and Shift+PageDown go through the lines of before. A program of the whole screen has none.
bool ScrollsWithKeys(Shell& shell) {
    if (!ImGui::GetIO().KeyShift || shell.screen.IsFullScreen()) return false;
    const int pages = (ImGui::IsKeyPressed(ImGuiKey_PageDown) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_PageUp) ? 1 : 0);
    if (!pages) return false;
    ImGui::SetScrollY(ImGui::GetScrollY() + static_cast<float>(pages) * ImGui::GetWindowHeight());
    shell.followsEnd = false;
    return true;
}

/// Alt with an arrow goes to the shell beside this one, as in VS Code.
bool MovesBeside(const Shell& shell) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.KeyAlt || io.KeyCtrl || io.KeyShift) return false;
    const int step = (ImGui::IsKeyPressed(ImGuiKey_RightArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? 1 : 0);
    std::vector<int> group;
    for (const Shell& each : All().shells)
        if (each.group == shell.group) group.push_back(each.id);
    if (!step || group.size() < 2) return false;
    const auto at = static_cast<size_t>(std::ranges::find(group, shell.id) - group.begin());
    All().shown = group[(at + group.size() + static_cast<size_t>(step)) % group.size()];
    All().wantsFocus = true;
    return true;
}

void OpenFind() { All().isFinding = All().wantsFindFocus = true; }

void TakeKeys(Shell& shell) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::GetCurrentContext()->WantTextInputNextFrame = 1; // plain letters are text here, not shortcuts
    ImGui::SetNextFrameWantCaptureKeyboard(true);
    All().keysFrame = ImGui::GetFrameCount();
    std::string sent;
    const bool isPlainCtrl = io.KeyCtrl && !io.KeyAlt && !io.KeySuper; // Ctrl and Alt together are AltGr, which makes letters
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (ScrollsWithKeys(shell) || MovesBeside(shell)) return;
    const bool finds = isPlainCtrl && !io.KeyShift && pressed(ImGuiKey_F) && !shell.screen.IsFullScreen(); // vim and less have their own
    if (finds) OpenFind();
    else if (isPlainCtrl) {
        const bool copies = pressed(ImGuiKey_C) && (io.KeyShift || shell.from);
        if (copies) Copy(shell);
        else if (pressed(ImGuiKey_V)) Paste(shell);
        else
            for (int letter = 0; letter < 26 && !io.KeyShift; ++letter) {
                const auto key = static_cast<ImGuiKey>(ImGuiKey_A + letter);
                if (key != ImGuiKey_V && pressed(key) && !PassesTerminal("", ImGuiMod_Ctrl | key)) sent += static_cast<char>(letter + 1);
            }
    }
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key)
        if (pressed(static_cast<ImGuiKey>(key)) && !(isPlainCtrl && key == ImGuiKey_Tab) && !IsShortcut(io.KeyMods | key)) sent += SequenceOf(static_cast<ImGuiKey>(key), shell.screen.HasApplicationKeys());
    for (const ImWchar letter : io.InputQueueCharacters) {
        if (letter < 32 || letter == 127 || isPlainCtrl) continue;
        char text[5] = {};
        ImTextCharToUtf8(text, letter);
        sent += (io.KeyAlt && !io.KeyCtrl ? "\x1b" : "") + std::string(text);
    }
    io.InputQueueCharacters.resize(0);
    if (sent.empty()) return;
    shell.notice.clear();
    shell.from.reset();
    shell.followsEnd = true;
    shell.console.Write(sent);
}

// ─── Mouse ──────────────────────────────────────────────────────────────────

/// Letters of a word, for a double click: a path stays whole.
bool IsOfWord(const TerminalCell& cell) { return cell.isContinued || (cell.letter > 32 && !std::u32string_view(U"()[]{}'\",;`|").contains(cell.letter)); }

void SelectWord(Shell& shell, Place at) {
    const std::vector<TerminalCell>& cells = shell.screen.Row(at.row - shell.screen.Forgotten()).cells;
    const int count = static_cast<int>(cells.size());
    if (at.column < 0 || at.column >= count) return;
    int from = at.column, to = from;
    while (from > 0 && IsOfWord(cells[static_cast<size_t>(from - 1)])) --from;
    while (to < count && IsOfWord(cells[static_cast<size_t>(to)])) ++to;
    if (to > from) shell.from = Place{at.row, from}, shell.to = {at.row, to};
}

/// For a program that asked for the mouse, such as an editor of text or a list to click on. With Shift it stays with the
/// terminal, to select, as in VS Code. @ref Dickey, Moy "XTerm Control Sequences", "Extended coordinates", 1006
void SendMouse(Shell& shell, ImVec2 origin, ImVec2 cell) {
    const ImGuiIO& io = ImGui::GetIO();
    int& held = shell.heldButton;
    ImVec2& last = shell.lastMouse;
    const float top = origin.y + static_cast<float>(shell.screen.Count() - static_cast<size_t>(shell.screen.Rows())) * cell.y;
    const ImVec2 at(std::clamp(ImFloor((io.MousePos.x - origin.x) / cell.x), 0.0f, static_cast<float>(shell.screen.Columns() - 1)), std::clamp(ImFloor((io.MousePos.y - top) / cell.y), 0.0f, static_cast<float>(shell.screen.Rows() - 1)));
    std::string text;
    const auto say = [&](int what, char end) { text += std::format("\x1b[<{};{};{}{}", what + (io.KeyAlt ? 8 : 0) + (io.KeyCtrl ? 16 : 0), static_cast<int>(at.x) + 1, static_cast<int>(at.y) + 1, end); };
    constexpr int kCodes[] = {0, 2, 1}; // left, right and middle, as ImGui counts them
    const bool isHovered = ImGui::IsWindowHovered();
    const bool hasMoved = at.x != last.x || at.y != last.y;
    last = at;
    if (hasMoved && ((held >= 0 && shell.screen.MouseWanted() >= 1002) || (isHovered && held < 0 && shell.screen.MouseWanted() == 1003))) say(32 + (held >= 0 ? kCodes[held] : 3), 'M');
    for (int button = 0; button < 3; ++button) {
        if (isHovered && ImGui::IsMouseClicked(button)) say(kCodes[button], 'M'), held = button;
        if (held == button && ImGui::IsMouseReleased(button)) say(kCodes[button], 'm'), held = -1;
    }
    if (isHovered && io.MouseWheel != 0) say(io.MouseWheel > 0 ? 64 : 65, 'M');
    shell.console.Write(text);
}

/// Underlines what the mouse is on when it can be opened, and opens it with Ctrl and a click.
bool TakeLink(App& app, const Shell& shell, ImVec2 origin, ImVec2 cell) {
    const ImGuiIO& io = ImGui::GetIO();
    const float column = (io.MousePos.x - origin.x) / cell.x, row = (io.MousePos.y - origin.y) / cell.y;
    if (!ImGui::IsWindowHovered() || ImGui::IsMouseDragging(ImGuiMouseButton_Left) || column < 0 || row < 0) return false;
    const std::optional<TerminalLink> link = LinkAt(shell.screen, {shell.screen.Forgotten() + static_cast<size_t>(row), static_cast<int>(column)}, StartFolder(app));
    if (!link) return false;
    const auto& [from, to] = link->range;
    for (size_t each = from.row; each <= to.row; ++each) {
        const float y = origin.y + static_cast<float>(each - shell.screen.Forgotten() + 1) * cell.y - 2;
        const int start = each == from.row ? from.column : 0, end = each == to.row ? to.column : shell.screen.Columns();
        ImGui::GetWindowDrawList()->AddRectFilled({origin.x + static_cast<float>(start) * cell.x, y}, {origin.x + static_cast<float>(end) * cell.x, y + 1}, color::kText);
    }
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("Ctrl+click to open");
    if (!io.KeyCtrl) return false;
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return false;
    OpenLink(app, link->target);
    return true;
}

void TakeMouse(App& app, Shell& shell, ImVec2 origin, ImVec2 cell) {
    const ImGuiIO& io = ImGui::GetIO();
    if (shell.screen.MouseWanted() && !io.KeyShift && shell.problem.empty()) return SendMouse(shell, origin, cell);
    const float row = std::clamp((io.MousePos.y - origin.y) / cell.y, 0.0f, static_cast<float>(shell.screen.Count() - 1));
    const Place at{shell.screen.Forgotten() + static_cast<size_t>(row), std::clamp(static_cast<int>(std::lround((io.MousePos.x - origin.x) / cell.x)), 0, shell.screen.Columns())};
    std::optional<Place>& pressed = shell.pressed;
    const bool isHovered = ImGui::IsWindowHovered();
    if (isHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    if (TakeLink(app, shell, origin, cell)) return;
    if (isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        shell.from.reset();
        pressed = at;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) SelectWord(shell, {at.row, static_cast<int>((io.MousePos.x - origin.x) / cell.x)}), pressed.reset();
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pressed.reset();
    if (pressed && (at != *pressed || shell.from)) {
        shell.from = *pressed, shell.to = at;
        if (io.MousePos.y < ImGui::GetWindowPos().y) ImGui::SetScrollY(ImGui::GetScrollY() - cell.y), shell.followsEnd = false;
        if (io.MousePos.y > ImGui::GetWindowPos().y + ImGui::GetWindowHeight()) ImGui::SetScrollY(ImGui::GetScrollY() + cell.y);
    }
    if (isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !Copy(shell)) Paste(shell);
    if (!isHovered || io.MouseWheel == 0) return;
    if (shell.screen.IsFullScreen()) { // it has no past, so the wheel moves the text of the program
        for (int i = 0; i < kWheelRows; ++i) shell.console.Write(io.MouseWheel > 0 ? "\x1b[A" : "\x1b[B");
        return;
    }
    ImGui::SetScrollY(ImGui::GetScrollY() - std::round(io.MouseWheel) * kWheelRows * cell.y);
    shell.followsEnd = false;
}

// ─── Drawing ────────────────────────────────────────────────────────────────

/// Letters that Consolas has, all with the same width.
bool IsRegular(char32_t letter) { return letter < 0x250 || (letter >= 0x2500 && letter < 0x2580); }

/// Draws the blocks of graphs and progress bars, which fill eighths of a cell from below or from the left. As letters they would
/// have gaps between them.
bool DrawBlock(char32_t letter, ImVec2 from, ImVec2 cell, ImU32 tint) {
    if (letter < 0x2581 || letter > 0x258F) return false;
    const ImVec2 filled = letter <= 0x2588 ? ImVec2(1, static_cast<float>(letter - 0x2580) / 8) : ImVec2(static_cast<float>(0x2590 - letter) / 8, 1);
    ImGui::GetWindowDrawList()->AddRectFilled({from.x, from.y + ImFloor(cell.y * (1 - filled.y) + 0.5f)}, {from.x + cell.x * filled.x, from.y + cell.y}, tint);
    return true;
}

void DrawRow(const TerminalRow& row, ImVec2 from, ImVec2 cell) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const std::vector<TerminalCell>& cells = row.cells;
    for (size_t start = 0; start < cells.size();) {
        const TerminalCell& first = cells[start];
        size_t end = start + 1;
        while (end < cells.size() && cells[end].color == first.color && cells[end].back == first.back && cells[end].isUnderlined == first.isUnderlined) ++end;
        const float x0 = from.x + static_cast<float>(start) * cell.x, x1 = from.x + static_cast<float>(end) * cell.x;
        const ImU32 tint = first.color ? first.color : color::kText;
        if (first.back) draw->AddRectFilled({x0, from.y}, {x1, from.y + cell.y}, first.back);
        if (first.isUnderlined) draw->AddRectFilled({x0, from.y + cell.y - 2}, {x1, from.y + cell.y - 1}, tint);
        const float y = from.y + ImFloor((cell.y - ImGui::GetFontSize()) * 0.5f);
        std::string text;
        size_t textStart = start;
        const auto flush = [&] {
            if (text.find_first_not_of(' ') != std::string::npos) draw->AddText({from.x + static_cast<float>(textStart) * cell.x, y}, tint, text.c_str());
            text.clear();
        };
        for (size_t i = start; i < end; ++i) {
            if (cells[i].isContinued) continue;
            char letter[5] = {};
            ImTextCharToUtf8(letter, cells[i].letter);
            if (!IsRegular(cells[i].letter)) {
                flush();
                // A sign of one cell may use a part of the next one when nothing is there.
                const bool isWide = i + 1 < cells.size() && cells[i + 1].isContinued, isAlone = i + 1 >= cells.size() || (cells[i + 1].letter == U' ' && !cells[i + 1].isContinued);
                const float x = from.x + static_cast<float>(i) * cell.x;
                if (!DrawBlock(cells[i].letter, {x, from.y}, cell, tint)) DrawSign(cells[i].letter, {x, y}, cell.x * (isWide ? 2 : isAlone ? kRoomAlone : 1), ImGui::GetFontSize(), tint);
                textStart = i + 1;
                continue;
            }
            if (text.empty()) textStart = i;
            text += letter;
        }
        flush();
        start = end;
    }
}

void DrawSelected(const Shell& shell, size_t index, ImVec2 from, ImVec2 cell) {
    if (!shell.from) return;
    const auto [first, last] = std::minmax(*shell.from, shell.to);
    const size_t row = shell.screen.Forgotten() + index;
    if (row < first.row || row > last.row) return;
    const int start = row == first.row ? first.column : 0, end = row == last.row ? last.column : shell.screen.Columns();
    ImGui::GetWindowDrawList()->AddRectFilled({from.x + static_cast<float>(start) * cell.x, from.y}, {from.x + static_cast<float>(end) * cell.x, from.y + cell.y}, kSelected);
}

void DrawCursor(const Shell& shell, ImVec2 origin, ImVec2 cell, bool hasKeys) {
    if (!shell.screen.ShowsCursor() || !shell.problem.empty()) return;
    const std::vector<TerminalCell>& cells = shell.screen.Row(shell.screen.CursorRow()).cells;
    const auto column = static_cast<size_t>(shell.screen.CursorColumn());
    const size_t count = column + 1 < cells.size() && cells[column + 1].isContinued ? 2 : 1;
    const ImVec2 from(origin.x + static_cast<float>(column) * cell.x, origin.y + static_cast<float>(shell.screen.CursorRow()) * cell.y), to(from.x + static_cast<float>(count) * cell.x, from.y + cell.y);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (!hasKeys) return draw->AddRect(from, to, color::kMuted);
    draw->AddRectFilled(from, to, color::kText);
    TerminalRow under{{cells.begin() + static_cast<std::ptrdiff_t>(column), cells.begin() + static_cast<std::ptrdiff_t>(column + count)}, false};
    for (TerminalCell& each : under.cells) each.color = color::kBackground, each.back = 0;
    DrawRow(under, from, cell);
}

/// Tells the shell its size, once the person lets go of the edge of the panel.
void FollowSize(Shell& shell, int columns, int rows) {
    Terminals& all = All();
    const double now = ImGui::GetTime();
    if (columns != shell.placeColumns || rows != shell.placeRows) shell.placeColumns = columns, shell.placeRows = rows, shell.sizeChanged = now;
    if (all.shown == shell.id) all.columns = columns, all.rows = rows;
    if (shell.comesBack) return; // it has the size of before until all of that was read
    if ((shell.columns == columns && shell.rows == rows && !shell.wantsSize) || (shell.isFitted && now - shell.sizeChanged < kSizeSettles)) return void(shell.isFitted = true);
    if (shell.screen.IsResizing()) return; // one at a time
    shell.columns = columns, shell.rows = rows, shell.sizeAsked = now, shell.wantsSize = false;
    shell.screen.ResizeAtRedraw(columns, rows);
    if (!std::exchange(shell.isFitted, true) || !shell.problem.empty()) Take(shell, ""), shell.screen.FinishResize(); // there is nothing to draw again
    else if (!PseudoConsole::DrawsAgain()) Take(shell, "");
    shell.console.Resize(columns, rows);
}

/// Over the last lines, because the terminal of Windows draws the screen and leaves no row for it.
void DrawNotice(Shell& shell, float width) {
    const std::string& notice = shell.notice;
    const float margin = Px(metric::kGap), room = width - 2 * margin, button = shell.refusing.empty() ? 0 : ImGui::GetFrameHeight() + margin;
    const float height = ImGui::CalcTextSize(notice.c_str(), nullptr, false, room).y + button + 2 * margin;
    const ImVec2 from(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - height);
    ImGui::GetWindowDrawList()->AddRectFilled(from, {from.x + width, from.y + height}, color::kSurface);
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {from.x + margin, from.y + margin}, color::kGold, notice.c_str(), nullptr, room);
    if (shell.refusing.empty()) return;
    ImGui::SetCursorScreenPos({from.x + margin, from.y + height - button});
    if (!TextButton("", "End what still runs")) return;
    const bool isEnded = KeptProcess::EndRefused(shell.refusing);
    shell.notice = isEnded ? "What ran here before was ended" : "What ran here before could not be ended. Windows did not allow it";
    if (isEnded) shell.refusing.clear();
}

void DrawShellText(App& app, Shell& shell, float width) {
    if (All().shown == shell.id && (std::exchange(All().wantsFocus, false) || ImGui::IsWindowFocused())) ImGui::SetNextWindowFocus();
    ImGui::PushID(shell.id);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
    ImGui::BeginChild("##shell", {width, 0}, 0, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::IsWindowHovered() && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) All().shown = shell.id;
    const float size = GetSettings().Number("terminal.text-size");
    PushText(GetFonts().mono, size / ImGui::GetStyle().FontScaleMain); // its own size, whatever the size of the rest
    const ImVec2 cell(ImGui::CalcTextSize("MMMMMMMMMM").x / 10, ImFloor(Px(size * kRowOfLetter)));
    const ImVec2 area(width - ImGui::GetStyle().ScrollbarSize, ImGui::GetWindowHeight()); // the bar has its place before there is one
    FollowSize(shell, std::max(kSmallestColumns, static_cast<int>(area.x / cell.x)), std::max(kSmallestRows, static_cast<int>(area.y / cell.y)));

    const bool hasKeys = ImGui::IsWindowFocused() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float height = static_cast<float>(shell.screen.Count()) * cell.y;
    TakeMouse(app, shell, origin, cell);
    if (hasKeys && shell.problem.empty()) TakeKeys(shell);
    const auto firstRow = static_cast<size_t>(std::max(0.0f, ImGui::GetScrollY() / cell.y));
    if (!shell.hasMoved) shell.top = shell.screen.Forgotten() + firstRow;
    const size_t lastRow = std::min(shell.screen.Count(), firstRow + static_cast<size_t>(area.y / cell.y) + 2);
    for (size_t i = firstRow; i < lastRow; ++i) {
        const ImVec2 from(origin.x, origin.y + static_cast<float>(i) * cell.y);
        DrawSelected(shell, i, from, cell);
        DrawRow(shell.screen.Row(i), from, cell);
    }
    DrawCursor(shell, origin, cell, hasKeys);
    ImGui::Dummy({area.x, std::max(height, area.y)});
    ImGui::PopFont();
    if (!shell.problem.empty()) Tinted(shell.problem.c_str(), color::kRed);
    if (!shell.notice.empty()) DrawNotice(shell, area.x);
    if (const std::optional<size_t> row = std::exchange(shell.rowToShow, {}); row && *row >= shell.screen.Forgotten()) {
        shell.followsEnd = false;
        ImGui::SetScrollY(static_cast<float>(*row - shell.screen.Forgotten()) * cell.y - area.y * 0.5f);
    } else if (shell.followsEnd) ImGui::SetScrollY(ImGui::GetScrollMaxY() + cell.y);
    else if (shell.hasMoved) ImGui::SetScrollY(static_cast<float>(shell.top - shell.screen.Forgotten()) * cell.y);
    else if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1 && ImGui::GetIO().MouseWheel == 0 && ImGui::GetCurrentWindow()->ScrollTarget.y == FLT_MAX) shell.followsEnd = true;
    shell.hasMoved = false;
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopStyleColor();
}

/// The edge on the left of a shell. The mouse gives a part of the width of one side to the other.
void DrawEdge(Shell& left, Shell& right, ImVec2 place, float height, float shareOfPixel) {
    ImGui::SetCursorPos(place);
    ImGui::PushID(right.id);
    ImGui::InvisibleButton("##edge", {Px(kEdge), std::max(1.0f, height)});
    ImGui::PopID();
    NameItem("Edge between terminals");
    const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    const float middle = ImFloor((from.x + to.x) * 0.5f);
    const bool isUsed = ImGui::IsItemHovered() || ImGui::IsItemActive();
    if (isUsed) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    ImGui::GetWindowDrawList()->AddRectFilled({isUsed ? from.x : middle, from.y}, {isUsed ? to.x : middle + 1, to.y}, isUsed ? color::kSelection : color::kLine);
    if (!ImGui::IsItemActive() || ImGui::GetIO().MouseDelta.x == 0) return;
    const float both = left.share + right.share, least = std::min(Px(kNarrowestShell) * shareOfPixel, both * 0.5f);
    left.share = std::clamp(left.share + ImGui::GetIO().MouseDelta.x * shareOfPixel, least, both - least);
    right.share = both - left.share;
}

/// The shell in front with those beside it. Returns where the one in front ends on the right.
float DrawGroup(App& app, const Shell& shown, float width) {
    std::vector<Shell*> group;
    float shares = 0;
    for (Shell& each : All().shells)
        if (each.group == shown.group) group.push_back(&each), shares += each.share;
    ImVec2 at = ImGui::GetCursorPos();
    const float height = ImGui::GetContentRegionAvail().y, end = at.x + width, room = std::max(1.0f, width - Px(kEdge) * static_cast<float>(group.size() - 1));
    float right = end;
    for (size_t i = 0; i < group.size(); ++i) {
        if (i) DrawEdge(*group[i - 1], *group[i], {at.x - Px(kEdge), at.y}, height, shares / room);
        const float own = i + 1 == group.size() ? std::max(1.0f, end - at.x) : std::max(1.0f, ImFloor(room * group[i]->share / shares));
        ImGui::SetCursorPos(at);
        if (group[i] == &shown) right = at.x + own;
        DrawShellText(app, *group[i], own);
        at.x += own + Px(kEdge);
    }
    return right;
}

/// Selects the place of the text before the selected one, or after it with `step` 1, and the last one when there is none.
void Find(Shell& shell, int step) {
    Terminals& all = All();
    const std::vector<TerminalRange> found = FindText(shell.screen, all.wanted);
    all.foundCount = found.size(), all.foundAt = 0;
    if (found.empty()) return shell.from.reset();
    const size_t count = found.size();
    size_t at = count - 1;
    if (shell.from) {
        const Place selected = std::min(*shell.from, shell.to);
        const size_t before = static_cast<size_t>(std::ranges::lower_bound(found, selected, {}, &TerminalRange::from) - found.begin());
        const bool isOnOne = before < count && found[before].from == selected;
        at = step == 0 && isOnOne ? before : step > 0 ? (before + (isOnOne ? 1 : 0)) % count : (before + count - 1) % count;
    }
    all.foundAt = at + 1;
    shell.from = found[at].from, shell.to = found[at].to;
    shell.rowToShow = found[at].from.row;
}

/// The search over the lines, in the corner of the shell. Enter goes up, to what is older, as in VS Code.
void DrawFind(Shell& shell, ImVec2 corner) {
    Terminals& all = All();
    ImGui::SetCursorPos({corner.x - Px(kFindWidth), corner.y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
    ImGui::BeginChild("##find", {Px(kFindWidth), Px(kFindHeight)}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (std::exchange(all.wantsFindFocus, false)) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(Px(kFindWidth * 0.45f));
    if (ImGui::InputTextWithHint("##wanted", "Find", &all.wanted, ImGuiInputTextFlags_AutoSelectAll)) Find(shell, 0);
    NameItem("Find in Terminal");
    const bool isTyping = ImGui::IsItemActive() || ImGui::IsItemDeactivated();
    if (isTyping && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) Find(shell, ImGui::GetIO().KeyShift ? 1 : -1), all.wantsFindFocus = true;
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    Muted(all.wanted.empty() ? "" : all.foundCount == 0 ? "No results" : std::format("{} of {}", all.foundAt, all.foundCount).c_str());
    ImGui::SameLine(Px(kFindWidth) - 3 * (Px(metric::kAction) + ImGui::GetStyle().ItemSpacing.x) - ImGui::GetStyle().WindowPadding.x);
    if (IconButton("up", icon::kArrowUp, "Previous Match  (Enter)")) Find(shell, -1);
    ImGui::SameLine();
    if (IconButton("down", icon::kArrowDown, "Next Match  (Shift+Enter)")) Find(shell, 1);
    ImGui::SameLine();
    if (IconButton("close", icon::kX, "Close  (Esc)") || (isTyping && ImGui::IsKeyPressed(ImGuiKey_Escape))) all.isFinding = false, all.wantsFocus = true;
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

/// New and close, and the list when there is more than one to choose.
void DrawList(App& app, bool hasList) {
    Terminals& all = All();
    ImGui::BeginChild("##shells", {0, 0});
    if (IconButton("new", icon::kPlus, "New Terminal")) Open(app, UsualShell());
    if (hasList) ImGui::SameLine();
    if (IconButton("kinds", icon::kChevronDown, "New Terminal With...")) ImGui::OpenPopup("##kinds");
    if (BeginMenuPopup("##kinds")) {
        DrawShellEntries(app);
        ImGui::EndPopup();
    }
    if (hasList) ImGui::SameLine();
    if (IconButton("split", icon::kSquareSplitHorizontal, "Split Terminal  (Ctrl+Shift+5)", false, HasTerminal())) SplitTerminal(app);
    if (hasList) ImGui::SameLine();
    if (IconButton("end", icon::kTrash2, "Kill Terminal", false, HasTerminal())) KillTerminal(app);
    if (hasList && HasScriptOutput() && ImGui::Selectable(Labeled(icon::kPlay, ScriptName()).c_str(), all.shown == 0)) all.shown = 0;
    int ended = 0;
    for (Shell& shell : all.shells) {
        if (!hasList) break;
        ImGui::PushID(shell.id);
        const bool isBeside = std::ranges::count(all.shells, shell.group, &Shell::group) > 1;
        const ImVec2 line(ImGui::GetCursorScreenPos().x + Px(kEdge) * 0.5f, ImGui::GetCursorScreenPos().y);
        if (isBeside) ImGui::Indent(Px(kEdge));
        if (ImGui::Selectable(Labeled(icon::kSquareTerminal, shell.name).c_str(), all.shown == shell.id)) all.shown = shell.id, all.wantsFocus = true;
        // One line along those that are side by side.
        if (isBeside) ImGui::Unindent(Px(kEdge)), ImGui::GetWindowDrawList()->AddRectFilled({line.x, line.y}, {line.x + 1, ImGui::GetItemRectMax().y}, color::kFaint);
        if (BeginContextMenu("##shell")) {
            Muted("Name");
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            if (ImGui::InputText("##name", &shell.name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) ImGui::CloseCurrentPopup();
            NameItem("Name of the terminal");
            ImGui::Separator();
            if (MenuEntry("Kill Terminal", icon::kTrash2)) ended = shell.id;
            ImGui::EndPopup();
        } else if (shell.name.empty()) shell.name = shell.kind.name;
        ImGui::PopID();
    }
    if (ended) CloseShell(ended);
    ImGui::EndChild();
}

} // namespace

bool TerminalHasKeys() { return ImGui::GetFrameCount() - All().keysFrame <= 1; }

bool PassesTerminal(std::string_view command, int keys) {
    if (command.starts_with("panel.") || command.starts_with("view.")) return true;
    if (command.starts_with("markdown.")) return false; // Ctrl+Shift+V pastes in a shell
    const int key = keys & ~ImGuiMod_Mask_;
    if ((key >= ImGuiKey_F5 && key <= ImGuiKey_F12 && key != ImGuiKey_F7 && key != ImGuiKey_F8) || ((keys & ImGuiMod_Ctrl) && (keys & (ImGuiMod_Shift | ImGuiMod_Alt)))) return true;
    return keys == (ImGuiMod_Ctrl | ImGuiKey_P) || keys == (ImGuiMod_Ctrl | ImGuiKey_J) || keys == (ImGuiMod_Ctrl | ImGuiKey_B);
}

void ShowScriptOutput() { All().shown = 0; }

bool HasTerminal() { return Shown() != nullptr; }

void NewTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    Open(app, UsualShell());
}

void SplitTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    if (const Shell* shell = Shown()) Open(app, ShellKind(shell->kind), shell);
    else Open(app, UsualShell());
}

void DrawShellEntries(App& app) {
    if (ImGui::IsWindowAppearing()) All().kinds = FindShells();
    for (const ShellKind& kind : All().kinds)
        if (MenuEntry(kind.name.c_str(), icon::kSquareTerminal)) app.ShowBottom(BottomTab::Terminal), Open(app, kind);
}

void KillTerminal(App& app) {
    CloseShell(All().shown);
    HideWhenEmpty(app);
}

void ClearTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    All().wantsFocus = true;
    Shell& shell = *Shown();
    shell.screen.ForgetPast();
    shell.notice.clear();
    shell.from.reset();
    shell.followsEnd = true;
    const std::string& name = shell.kind.name;
    // The key that forgets a typed line, and the command. The other shells know Ctrl+L.
    shell.console.Write(name == "Command Prompt" ? "\x1b" "cls\r" : name == "sh" || name == "dash" ? "\x15" "clear\r" : "\x0c");
}

void FindInTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    OpenFind();
}

Json KeepTerminals() {
    Json list = Json::array();
    size_t shown = 0;
    bool isKept = false;
    for (Shell& shell : All().shells) {
        if (!shell.problem.empty()) continue;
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
    }
    Json kept = {{"list", std::move(list)}, {"shown", shown}};
    if (isKept) kept["window"] = OwnId(), kept["born"] = OwnBirth();
    return kept;
}

void EndTerminals(bool goOn) {
    for (Shell& shell : All().shells)
        if (KeptTerminal* kept = shell.console.Kept()) goOn ? kept->Leave() : kept->Kill();
}

bool HasOtherWindow(const Json& terminals) {
    const Json& list = terminals.at("list");
    const auto first = std::ranges::find_if(list, [](const Json& each) { return !each.value("keeper", "").empty(); });
    return IsWithAnother(terminals.value("window", 0UL), terminals.value("born", ""), first == list.end() ? "" : first->value("keeper", ""));
}

void RestoreTerminals(App& app, const Json& kept) {
    const std::vector<ShellKind> kinds = FindShells();
    std::vector<int> opened;
    int last = 0; // group of the one before
    // A second window with the same folder leaves the programs to the first, which is still there.
    const bool isOfAnother = HasOtherWindow(kept);
    for (const Json& each : kept.at("list")) {
        const int group = each.value("group", 0);
        const Shell* beside = group && group == last && !opened.empty() ? Shown() : nullptr;
        last = group;
        const auto kind = std::ranges::find(kinds, each.at("shell").get<std::string>(), &ShellKind::name);
        Before before{.lines = each.at("lines").get<std::vector<std::string>>(), .folder = PathFrom(each.value("folder", "")).make_preferred(), .keeper = isOfAnother ? "" : each.value("keeper", ""), .gone = ""};
        if (!before.keeper.empty()) before.gone = KeptProcess::WasAlone(app.chat.shared.store, before.keeper) ? "No window was open for too long, so what ran here was ended. This is a new terminal" : "What ran here ended with the program that kept it. This is a new terminal";
        Open(app, kind != kinds.end() ? *kind : UsualShell(), beside, before);
        Shown()->share = std::clamp(each.value("share", 1.0f), 0.01f, 100.0f);
        if (const std::string name = each.value("name", ""); !name.empty() && name != each.at("shell").get<std::string>()) Shown()->name = name;
        opened.push_back(All().shown);
    }
    if (const size_t shown = kept.at("shown").get<size_t>(); shown < opened.size()) All().shown = opened[shown];
    All().wantsFocus = false;
}

std::string ShellState() {
    Shell* shell = Shown();
    if (shell) FollowFolder(*shell);
    std::string text;
    for (size_t i = 0; shell && i < shell->screen.Count(); ++i) text += shell->screen.TextOf(i) + "\n";
    text.erase(text.find_last_not_of('\n') + 1);
    std::string names;
    for (const Shell& each : All().shells) names += (names.empty() ? "" : ",") + Quoted(each.name);
    std::string widths; // of those side by side
    for (const Shell& each : All().shells)
        if (shell && each.group == shell->group) widths += (widths.empty() ? "" : ",") + std::to_string(each.screen.Columns());
    return std::format("\"shellWidths\":[{}],\"shells\":{},\"shellNames\":[{}],\"shellHasKeys\":{},\"shellAtEnd\":{},\"shellColumns\":{},\"shellMissingSigns\":{},\"shellProgram\":{},\"shellFolder\":{},\"shellNotice\":{},\"shellProblem\":{},\"shellFound\":[{},{}],\"shellSelected\":{},\"shell\":{}", widths, All().shells.size(), names, TerminalHasKeys(), shell && shell->followsEnd, shell ? shell->screen.Columns() : 0, MissingSigns(),
                       Quoted(shell ? PathText(shell->kind.program) : ""), Quoted(shell ? PathText(shell->folder) : ""), Quoted(shell ? shell->notice : ""), Quoted(shell ? shell->problem : ""), All().foundAt, All().foundCount, Quoted(shell ? SelectedText(*shell) : ""), Quoted(text));
}

void ReadTerminals(App& app) {
    ReadShells(app);
    ReadScriptOutput(app);
}

void DrawTerminal(App& app) {
    ReadTerminals(app);
    Terminals& all = All();
    constexpr int kFirstFrame = 1;
    const int frame = ImGui::GetFrameCount();
    const bool isOpened = std::exchange(all.drawnFrame, frame) + 1 < frame;
    if (all.shells.empty() && !HasScriptOutput()) Open(app, UsualShell());
    // A panel that was open when the editor closed leaves the keys to the document. A script can open one from the second frame on.
    if (isOpened) all.wantsFocus = frame > kFirstFrame;
    if (!Shown() && !HasScriptOutput() && !all.shells.empty()) all.shown = all.shells.front().id;
    const bool hasList = all.shells.size() + (HasScriptOutput() ? 1 : 0) > 1;
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x - Px(hasList ? kListWidth : metric::kAction) - ImGui::GetStyle().ItemSpacing.x);
    ImVec2 corner = ImGui::GetCursorPos();
    if (const Shell* shell = Shown()) corner.x = DrawGroup(app, *shell, width) - ImGui::GetStyle().ScrollbarSize;
    else all.wantsFocus = false, DrawScriptOutput(app, width);
    ImGui::SameLine();
    DrawList(app, hasList);
    if (Shell* shell = Shown(); shell && all.isFinding) DrawFind(*shell, corner);
    AskPaste();
}

} // namespace next

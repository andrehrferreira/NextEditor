#pragma once
#include "machines/container.h"
#include "platform/later.h"
#include "terminal/container_place.h"
#include "terminal/shell_console.h"
#include "terminal/shell_kinds.h"
#include "terminal/terminal.h"
#include "terminal/terminal_screen.h"
#include <filesystem>
#include <imgui.h>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <vector>

/// The shells of the terminal panel, for the files that draw, keep and type into them.
namespace next {

namespace fs = std::filesystem;

/// The terminal of Windows draws again at once. One that did not has nothing to draw.
constexpr double kLongestRedraw = 2;

using Place = TerminalPlace;

/// What a shell of the session before left.
struct Before {
    std::vector<std::string> lines;
    fs::path folder;
    /// What has its program, which goes on. Empty when it ended with its window.
    std::string keeper;
    /// Says what happened when that keeper is gone.
    std::string gone;
    /// Where it was in a container.
    ContainerPlace inside;
};

/// What a shell in a container has besides.
struct InContainer {
    /// Makes the container, or does something with it. The terminal comes after it, in this same shell.
    std::optional<ContainerWork> work;
    ContainerDeed deed = ContainerDeed::Open;
    /// Shows what the commands of the file still do in a container whose terminal is open.
    bool isRest = false;
    ContainerPlace place;
    /// A shell of the session before says where it is, and that file can have been written by others. Nothing is stopped there before
    /// Docker said that the container is of this project.
    bool isOurs = false;
    Later<KnownContainer> asking;
};

struct Shell {
    Shell(int columns, int rows, size_t kept) : screen(columns, rows, kept), columns(columns), rows(rows) {}

    ShellConsole console;
    TerminalScreen screen;
    /// The one of its program, until the person gives it another.
    std::string name;
    ShellKind kind;
    InContainer box;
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
    /// Containers that this window was in, by their number, with what stops at its end.
    std::map<std::string, ContainerPlace> containers;
};

// shells.cpp
Terminals& All();
Shell* Shown();
fs::path StartFolder(const App& app);
void FollowFolder(Shell& shell);
void StartWork(const App& app, Shell& shell, ContainerDeed deed);
void Open(const App& app, const ShellKind& kind, const Shell* beside = nullptr, const Before& before = {});
void CloseShell(int id);
void HideWhenEmpty(App& app);
void Take(Shell& shell, std::string_view text);
void ReadShells(App& app);

// shell_keys.cpp
std::string SelectedText(const Shell& shell);
void AskPaste();
void OpenFind();
void TakeKeys(Shell& shell);
void TakeMouse(App& app, Shell& shell, ImVec2 origin, ImVec2 cell);

} // namespace next

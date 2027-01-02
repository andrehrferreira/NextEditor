#include "app/commands.h"
#include "app/app.h"
#include "app/panels.h"
#include "browser/browser.h"
#include "code/editor_code.h"
#include "code/editor_picture.h"
#include "code/editor_preview.h"
#include "platform/host.h"
#include "services_page/services_page.h"
#include "settings/settings.h"
#include "settings/vscode_import.h"
#include "settings/workspace_file.h"
#include "terminal/terminal.h"
#include "ui/icons.h"
#include "ui/key_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <iterator>
#include <optional>
#include <ranges>
#include <utility>

namespace next {
namespace {

bool HasDocument(const App& app) { return app.HasDocument(); }

/// The same key brings a panel of the block below to the front, and hides the block again.
Command PanelCommand(const char* id, const char* title, const char* image, ImGuiKeyChord keys, BottomTab tab) {
    return {id, title, image, keys,
            [tab](App& app) {
                if (IsInFront(app, tab)) app.panels.bottom = false;
                else app.ShowBottom(tab);
            },
            {}, [tab](const App& app) { return IsInFront(app, tab); }};
}

/// One of the blocks around the document.
Command BlockCommand(const char* id, const char* title, const char* image, ImGuiKeyChord keys, bool Panels::* block) {
    return {id, title, image, keys, [block](App& app) { app.panels.*block = !(app.panels.*block); }, {}, [block](const App& app) { return app.panels.*block; }};
}

Command SideCommand(const char* id, const char* title, const char* image, ImGuiKeyChord keys, SideView view) {
    return {id, title, image, keys,
            [view](App& app) {
                // Asked for again, the search takes the keyboard instead of closing.
                if (view == SideView::Search) app.ShowSide(view), app.focusSearch = true;
                else app.ToggleSide(view);
            },
            {}, [view](const App& app) { return app.panels.side && app.panels.view == view; }};
}

/// The page shows what happens to each repository.
void StartPush(App& app) {
    app.ShowSide(SideView::Changes);
    if (const std::string problem = app.push.Start(app, false); !problem.empty()) app.Notify(LogLevel::Warning, "Git", problem);
}

/// Command that the editor of the active document answers.
Command DocumentCommand(const char* id, const char* title, const char* image, ImGuiKeyChord keys, void (Editor::*run)(App&), bool (*available)(const Editor&)) {
    return {id, title, image, keys, [run](App& app) { (app.ActiveEditor()->*run)(app); },
            [available](const App& app) { return app.CurrentEditor() && available(*app.CurrentEditor()); }, {}};
}

/// The file of text in front, null when there is none that can be changed.
const CodeEditor* TextInFront(const App& app) {
    const auto* code = dynamic_cast<const CodeEditor*>(app.CurrentEditor());
    return code && code->CanSave() ? code : nullptr;
}

/// A language server answers this for the text in front.
bool IsHelped(const App& app, CodeQuestion::Kind kind) {
    const CodeEditor* code = TextInFront(app);
    return code && code->View().Helps(kind);
}

/// Command that changes lines of the text in front.
Command LineCommand(const char* id, const char* title, const char* image, ImGuiKeyChord keys, void (*run)(TextBuffer&)) {
    return {id, title, image, keys, [run](App& app) { run(static_cast<CodeEditor*>(app.ActiveEditor())->Buffer()); }, [](const App& app) { return TextInFront(app) != nullptr; }, {}, 0, true};
}

/// Command for what the text in front shows: its blocks and its cursors.
Command ViewCommand(const char* id, const char* title, const char* image, ImGuiKeyChord keys, ImGuiKeyChord then, void (*run)(CodeEditor&)) {
    return {id, title, image, keys, [run](App& app) { run(*static_cast<CodeEditor*>(app.ActiveEditor())); }, [](const App& app) { return TextInFront(app) != nullptr; }, {}, then, true};
}

void SelectAllSame(App& app) {
    if (!static_cast<CodeEditor*>(app.ActiveEditor())->SelectAllSame()) app.Notify(LogLevel::Warning, "Code", std::format("Only the first {} places with this text are selected", TextBuffer::kMostCarets));
}

void ToggleComment(App& app) {
    auto* code = static_cast<CodeEditor*>(app.ActiveEditor());
    code->Buffer().ToggleComment(code->Speech().lineComment);
}

bool HasComments(const App& app) {
    const CodeEditor* code = TextInFront(app);
    return code && code->Speech().lineComment;
}

/// Shows the tab at this distance from the active one in its group, around the ends.
Command TabCommand(const char* id, const char* title, const char* image, ImGuiKeyChord keys, size_t (*step)(size_t count)) {
    return {id, title, image, keys,
            [step](App& app) {
                const std::vector<size_t> tabs = app.TabsOf(app.activeGroup);
                const size_t at = static_cast<size_t>(std::ranges::find(tabs, app.activeDocument) - tabs.begin());
                app.Activate(tabs[(at + step(tabs.size())) % tabs.size()]);
                app.selectDocumentTab = true;
            },
            [](const App& app) { return app.HasDocument() && app.TabsOf(app.activeGroup).size() > 1; }, {}};
}

/// Takes the keyboard to the group at this place, the ones of the main window first, as Ctrl+1 in VS Code. The one after the last is made.
Command GroupCommand(const char* id, const char* title, ImGuiKeyChord keys, size_t place) {
    return {id, title, icon::kPanelsTopLeft, keys,
            [place](App& app) {
                const std::vector<int> groups = app.AllGroups();
                if (place < groups.size()) app.FocusGroup(groups[place]);
                else if (place == groups.size()) app.FocusGroup(groups.back()), app.NewGroup(Side::Right);
            },
            {}, {}};
}

/// The groups for files and conversations of all windows, from the left and from the top.
std::vector<int> GroupsForTabs(const App& app) {
    std::vector<int> groups = app.AllGroups();
    std::erase_if(groups, [&](int group) { return app.IsOfPanels(group); });
    return groups;
}

/// Moves the active tab to the group at this distance from its own, around the ends, as dragging it to that group does.
Command MoveTabCommand(const char* id, const char* title, const char* image, size_t (*step)(size_t count)) {
    return {id, title, image, 0,
            [step](App& app) {
                const std::vector<int> groups = GroupsForTabs(app);
                const size_t at = static_cast<size_t>(std::ranges::find(groups, app.activeGroup) - groups.begin());
                app.MoveTab(app.activeDocument, groups[(at + step(groups.size())) % groups.size()]);
            },
            [](const App& app) { return app.HasDocument() && !app.IsOfPanels(app.activeGroup) && GroupsForTabs(app).size() > 1; }, {}};
}

/// Where a command writes a setting: in the file where it comes from, which is the one of the user unless the folder has its own.
SettingLayer LayerOf(std::string_view id) { return GetSettings().Origin(id) == SettingLayer::Project ? SettingLayer::Project : SettingLayer::Editor; }

void ToggleWordWrap(App&) {
    constexpr const char* kId = "code.word-wrap";
    GetSettings().Of(LayerOf(kId))[kId] = !GetSettings().On(kId);
}

/// The size of the whole interface one step of zoom up or down, as in VS Code, where each one is 20 percent; 0 goes back to
/// the default.
void Zoom(int direction) {
    constexpr const char* kId = "appearance.scale";
    Settings& settings = GetSettings();
    const Setting& scale = *settings.Find(kId);
    const SettingLayer layer = LayerOf(kId);
    if (direction == 0) return void(settings.Of(layer).erase(kId));
    const double now = settings.Number(kId);
    std::optional<double> next;
    for (int step = -8; step <= 8; ++step) {
        const double level = std::clamp(std::round(100 * std::pow(1.2, step) / scale.step) * scale.step, scale.minimum, scale.maximum);
        if (direction > 0 ? level > now + 0.5 && !next : level < now - 0.5) next = level;
    }
    if (next) settings.Of(layer)[kId] = *next;
}

/// The picture that the mouse is over takes the zoom while it has the keyboard. Everywhere else it is of the whole window.
void ZoomHere(App& app, int direction) {
    if (PictureEditor* picture = dynamic_cast<PictureEditor*>(app.ActiveEditor()); picture && picture->TakesZoom()) picture->Zoom(direction);
    else Zoom(direction);
}

void SaveAll(App& app) {
    for (size_t i = 0; i < app.documents.size(); ++i)
        if (const std::shared_ptr<Editor> editor = app.documents[i].editor; editor && editor->IsDirty() && editor->CanSave()) editor->Save(app);
}

std::vector<Command> BuildCommands() {
    constexpr int kCtrl = ImGuiMod_Ctrl, kShift = ImGuiMod_Shift, kAlt = ImGuiMod_Alt;
    return {
        {"file.new", "New File", icon::kFileText, kCtrl | ImGuiKey_N, [](App& app) { app.NewFile(); }, {}, {}},
        {"file.new-window", "New Window", icon::kPlus, kCtrl | kShift | ImGuiKey_N, [](App& app) { app.NewWindow(); }, {}, {}},
        {"file.close-folder", "Close Folder", icon::kX, kCtrl | ImGuiKey_K, [](App& app) { app.CloseFolder(); }, [](const App& app) { return app.HasFolder(); }, {}, ImGuiKey_F},
        {"file.open", "Open File...", icon::kFileText, kCtrl | ImGuiKey_O, [](App& app) { app.host.PickFile(app.pickedFile, L"All files", L"*.*"); }, [](const App& app) { return !app.pickedFile.IsWorking() && !app.host.IsHidden(); }, {}},
        {"file.open-folder", "Open Folder...", icon::kFolderOpen, kCtrl | kShift | ImGuiKey_O, [](App& app) { app.host.PickFolder(app.pickedFolder); }, [](const App& app) { return !app.pickedFolder.IsWorking() && !app.host.IsHidden(); }, {}},
        {"file.open-workspace", "Open Workspace...", icon::kFolderOpen, 0, [](App& app) { app.host.PickFile(app.pickedFile, L"Workspaces", L"*.next-workspace;*.code-workspace"); }, [](const App& app) { return !app.pickedFile.IsWorking() && !app.host.IsHidden(); }, {}},
        {"file.save-workspace", "Save Workspace As...", icon::kSave, 0, [](App& app) { app.host.PickPlace(app.pickedWorkspace, ProposedWorkspace(app.folder), L"Workspaces", L"*.next-workspace"); }, [](const App& app) { return app.HasFolder() && !app.pickedWorkspace.IsWorking(); }, {}},
        DocumentCommand("file.save", "Save", icon::kSave, kCtrl | ImGuiKey_S, &Editor::Save, [](const Editor& editor) { return editor.CanSave() && editor.IsDirty(); }),
        {"file.save-as", "Save As...", icon::kSave, kCtrl | kShift | ImGuiKey_S, [](App& app) { app.SaveAs(app.ActiveDocument()->Name()); }, [](const App& app) { return TextInFront(app) != nullptr; }, {}},
        {"file.save-all", "Save All", icon::kSave, kCtrl | kAlt | ImGuiKey_S, SaveAll, [](const App& app) { return !app.Unsaved().empty(); }, {}},
        {"file.close", "Close Editor", icon::kX, kCtrl | ImGuiKey_W, [](App& app) { app.CloseDocument(app.activeDocument); }, HasDocument, {}},
        {"file.reopen", "Reopen Closed Editor", icon::kHistory, kCtrl | kShift | ImGuiKey_T, [](App& app) { app.ReopenDocument(); }, {}, {}},
        {"file.exit", "Exit", icon::kX, 0, [](App& app) { app.host.RequestClose(); }, {}, {}},
        DocumentCommand("edit.undo", "Undo", icon::kUndo2, kCtrl | ImGuiKey_Z, &Editor::Undo, [](const Editor& editor) { return editor.UndoLabel() != nullptr; }),
        DocumentCommand("edit.redo", "Redo", icon::kRedo2, kCtrl | ImGuiKey_Y, &Editor::Redo, [](const Editor& editor) { return editor.RedoLabel() != nullptr; }),
        LineCommand("edit.copy-line-up", "Copy Line Up", icon::kCopy, kAlt | kShift | ImGuiKey_UpArrow, [](TextBuffer& text) { text.CopyLines(-1); }),
        LineCommand("edit.copy-line-down", "Copy Line Down", icon::kCopy, kAlt | kShift | ImGuiKey_DownArrow, [](TextBuffer& text) { text.CopyLines(1); }),
        LineCommand("edit.move-line-up", "Move Line Up", icon::kArrowUp, kAlt | ImGuiKey_UpArrow, [](TextBuffer& text) { text.MoveLines(-1); }),
        LineCommand("edit.move-line-down", "Move Line Down", icon::kArrowDown, kAlt | ImGuiKey_DownArrow, [](TextBuffer& text) { text.MoveLines(1); }),
        {"edit.comment", "Toggle Line Comment", icon::kMessageSquare, kCtrl | ImGuiKey_Slash, ToggleComment, HasComments, {}, 0, true},
        LineCommand("edit.join-lines", "Join Lines", icon::kCornerDownRight, 0, [](TextBuffer& text) { text.JoinLines(); }),
        LineCommand("edit.sort-ascending", "Sort Lines Ascending", icon::kArrowDownAZ, 0, [](TextBuffer& text) { text.SortLines(false); }),
        LineCommand("edit.sort-descending", "Sort Lines Descending", icon::kArrowDownZA, 0, [](TextBuffer& text) { text.SortLines(true); }),
        ViewCommand("edit.cursor-above", "Add Cursor Above", icon::kArrowUp, kCtrl | kAlt | ImGuiKey_UpArrow, 0, [](CodeEditor& code) { code.AddCursors(-1); }),
        ViewCommand("edit.cursor-below", "Add Cursor Below", icon::kArrowDown, kCtrl | kAlt | ImGuiKey_DownArrow, 0, [](CodeEditor& code) { code.AddCursors(1); }),
        ViewCommand("edit.select-next", "Add Selection to Next Find Match", icon::kTextSelect, kCtrl | ImGuiKey_D, 0, [](CodeEditor& code) { code.SelectNext(); }),
        {"edit.select-same", "Select All Occurrences of Find Match", icon::kTextSelect, kCtrl | kShift | ImGuiKey_L, SelectAllSame, [](const App& app) { return TextInFront(app) != nullptr; }, {}, 0, true},
        ViewCommand("edit.fold", "Fold", icon::kChevronRight, kCtrl | kShift | ImGuiKey_LeftBracket, 0, [](CodeEditor& code) { code.Fold(true); }),
        ViewCommand("edit.unfold", "Unfold", icon::kChevronDown, kCtrl | kShift | ImGuiKey_RightBracket, 0, [](CodeEditor& code) { code.Fold(false); }),
        ViewCommand("edit.fold-all", "Fold All", icon::kChevronRight, kCtrl | ImGuiKey_K, kCtrl | ImGuiKey_0, [](CodeEditor& code) { code.FoldAll(true); }),
        ViewCommand("edit.unfold-all", "Unfold All", icon::kChevronDown, kCtrl | ImGuiKey_K, kCtrl | ImGuiKey_J, [](CodeEditor& code) { code.FoldAll(false); }),
        {"view.files", "Go to File...", icon::kSearch, kCtrl | ImGuiKey_P, [](App& app) { app.openPalette = ""; }, {}, {}},
        {"view.commands", "Command Palette...", icon::kSquareTerminal, kCtrl | kShift | ImGuiKey_P, [](App& app) { app.openPalette = ">"; }, {}, {}},
        TabCommand("view.next-tab", "Next Editor", icon::kArrowDown, kCtrl | ImGuiKey_Tab, [](size_t) { return size_t{1}; }),
        TabCommand("view.previous-tab", "Previous Editor", icon::kArrowUp, kCtrl | kShift | ImGuiKey_Tab, [](size_t count) { return count - 1; }),
        BlockCommand("view.side", "Toggle Primary Side Bar", icon::kPanelLeft, kCtrl | ImGuiKey_B, &Panels::side),
        BlockCommand("view.bottom", "Toggle Panel", icon::kPanelBottom, kCtrl | ImGuiKey_J, &Panels::bottom),
        {"view.zoom-in", "Zoom In", icon::kPlus, kCtrl | ImGuiKey_Equal, [](App& app) { ZoomHere(app, 1); }, {}, {}},
        {"view.zoom-out", "Zoom Out", icon::kMinus, kCtrl | ImGuiKey_Minus, [](App& app) { ZoomHere(app, -1); }, {}, {}},
        {"view.zoom-reset", "Reset Zoom", icon::kRotateCcw, kCtrl | ImGuiKey_0, [](App& app) { ZoomHere(app, 0); }, {}, {}},
        {"view.word-wrap", "Toggle Word Wrap", icon::kFileText, kAlt | ImGuiKey_Z, ToggleWordWrap, {}, [](const App&) { return GetSettings().On("code.word-wrap"); }},
        {"view.split-right", "Split Editor Right", icon::kPanelRight, kCtrl | ImGuiKey_Backslash, [](App& app) { app.SplitActive(Side::Right); }, {}, {}},
        {"view.split-down", "Split Editor Down", icon::kPanelBottom, 0, [](App& app) { app.SplitActive(Side::Down); }, {}, {}},
        {"view.close-group", "Close Editor Group", icon::kX, 0, [](App& app) { app.CloseGroup(app.activeGroup); },
         [](const App& app) { return app.AllGroups().size() > 1 || !app.TabsOf(app.activeGroup).empty(); }, {}},
        {"view.move-new-window", "Move Editor into New Window", icon::kPanelsTopLeft, 0, [](App& app) { app.MoveTabToNewWindow(app.activeDocument); }, [](const App& app) { return app.HasDocument(); }, {}},
        {"view.close-window", "Close Window with These Tabs", icon::kX, 0,
         [](App& app) {
             const auto own = std::ranges::find_if(app.windows, [&](const TabWindow& window) { return FindGroup(window.groups, app.activeGroup) != nullptr; });
             if (own != app.windows.end()) app.CloseWindow(own->number);
         },
         [](const App& app) { return !app.IsInMain(app.activeGroup); }, {}},
        {"view.move-main-window", "Move Editor into Main Window", icon::kPanelsTopLeft, 0, [](App& app) { app.MoveTab(app.activeDocument, app.mainGroup); },
         [](const App& app) { return app.HasDocument() && !app.IsInMain(app.activeGroup); }, {}},
        MoveTabCommand("view.move-next-group", "Move Editor into Next Group", icon::kPanelRight, [](size_t) { return size_t{1}; }),
        MoveTabCommand("view.move-previous-group", "Move Editor into Previous Group", icon::kPanelLeft, [](size_t count) { return count - 1; }),
        GroupCommand("view.group-1", "Focus First Editor Group", kCtrl | ImGuiKey_1, 0),
        GroupCommand("view.group-2", "Focus Second Editor Group", kCtrl | ImGuiKey_2, 1),
        GroupCommand("view.group-3", "Focus Third Editor Group", kCtrl | ImGuiKey_3, 2),
        {"tools.agent", "Toggle Agent", icon::kBot, kCtrl | kAlt | ImGuiKey_B, [](App& app) { app.chat.Toggle(app); }, {}, [](const App& app) { return app.chat.IsInCenter(app); }},
        SideCommand("side.files", "Explorer", icon::kFiles, kCtrl | kShift | ImGuiKey_E, SideView::Files),
        SideCommand("side.search", "Search", icon::kSearch, kCtrl | kShift | ImGuiKey_F, SideView::Search),
        SideCommand("side.changes", "Source Control", icon::kGitBranch, kCtrl | kShift | ImGuiKey_G, SideView::Changes),
        SideCommand("side.pulls", "Pull Requests", icon::kGitPullRequest, 0, SideView::Pulls),
        {"side.assets", "Assets", icon::kPackage, 0, [](App& app) { app.ToggleSide(SideView::Assets); }, [](const App&) { return GetSettings().On("team.enabled"); },
         [](const App& app) { return app.panels.side && app.panels.view == SideView::Assets; }},
        PanelCommand("panel.problems", "Problems", icon::kCircleAlert, kCtrl | kShift | ImGuiKey_M, BottomTab::Problems),
        PanelCommand("panel.output", "Output", icon::kScrollText, kCtrl | kShift | ImGuiKey_U, BottomTab::Output),
        PanelCommand("panel.terminal", "Terminal", icon::kSquareTerminal, kCtrl | ImGuiKey_GraveAccent, BottomTab::Terminal),
        {"terminal.new", "Terminal: New Terminal", icon::kPlus, kCtrl | kShift | ImGuiKey_GraveAccent, NewTerminal, {}, {}},
        {"terminal.split", "Terminal: Split Terminal", icon::kSquareSplitHorizontal, kCtrl | kShift | ImGuiKey_5, SplitTerminal, {}, {}},
        {"terminal.find", "Terminal: Find", icon::kSearch, 0, FindInTerminal, [](const App&) { return HasTerminal(); }, {}},
        {"terminal.clear", "Terminal: Clear", icon::kEraser, 0, ClearTerminal, [](const App&) { return HasTerminal(); }, {}},
        {"terminal.kill", "Terminal: Kill Terminal", icon::kTrash2, 0, KillTerminal, [](const App&) { return HasTerminal(); }, {}},
        {"bots.open", "Bots: Open...", icon::kZap, 0, [](App& app) { app.bots.Show(); }, {}, {}},
        {"phone.connect", "Phone: Connect...", icon::kSmartphone, 0, [](App& app) { app.phone.Show(); }, {}, {}},
        {"container.open", "Container: New Terminal in the Container", icon::kBox, 0, [](App& app) { app.containers.Open(app); }, [](const App& app) { return app.containers.HasFile(app); }, {}},
        {"container.ports", "Container: Ports...", icon::kPlug, 0, [](App& app) { app.containers.ShowPorts(app); }, [](const App& app) { return app.containers.HasFile(app); }, {}},
        {"container.rebuild", "Container: Rebuild...", icon::kHammer, 0, [](App& app) { app.containers.Ask(app, ContainerDeed::Rebuild); }, [](const App& app) { return app.containers.HasFile(app); }, {}},
        {"container.stop", "Container: Stop...", icon::kSquare, 0, [](App& app) { app.containers.Ask(app, ContainerDeed::Stop); }, [](const App& app) { return app.containers.HasFile(app); }, {}},
        {"container.take-away", "Container: Take Away...", icon::kTrash2, 0, [](App& app) { app.containers.Ask(app, ContainerDeed::TakeAway); }, [](const App& app) { return app.containers.HasFile(app); }, {}},
        {"container.use-image", "Container: Use an Image...", icon::kBox, 0, [](App& app) { app.containers.UseImage(app); }, [](const App& app) { return app.containers.CanUseImage(app); }, {}},
        {"tools.plugins", "Plugins", icon::kPuzzle, kCtrl | kShift | ImGuiKey_X, [](App& app) { app.OpenDocument("Plugins"); }, {}, {}},
        {"tools.team", "Team", icon::kUsers, 0, [](App& app) { app.OpenDocument(kTeamDocument); }, {}, {}},
        {"tools.services", "AI Services", icon::kSparkles, 0, [](App& app) { app.OpenDocument(kServicesDocument); }, {}, {}},
        {"mods.new", "Mods: New Mod", icon::kFilePlus, 0, [](App& app) { app.mods.Make(app); }, [](const App& app) { return !app.mods.Folder(app).empty(); }, {}},
        {"mods.folder", "Mods: Open Folder", icon::kFolderOpen, 0, [](App& app) { app.mods.OpenFolder(app); }, [](const App& app) { return !app.mods.Folder(app).empty(); }, {}},
        {"mods.reload", "Mods: Reload All", icon::kRefreshCw, 0, [](App& app) { app.mods.ReloadAll(); }, [](const App& app) { return !app.mods.all.empty(); }, {}},
        {"tools.board", "Board", icon::kListTodo, 0, [](App& app) { app.OpenDocument(kBoardDocument); }, [](const App&) { return GetSettings().On("agent.board"); }, {}},
        {"tools.learning", "Learning and Memory", icon::kLightbulb, 0, [](App& app) { app.OpenDocument("Learning"); }, {}, {}},
        {"code.go-to-definition", "Go to Definition", icon::kCornerDownRight, ImGuiKey_F12, [](App& app) { static_cast<CodeEditor*>(app.ActiveEditor())->View().AskAtCursor(CodeQuestion::Kind::Definition); },
         [](const App& app) { return IsHelped(app, CodeQuestion::Kind::Definition); }, {}, 0, true},
        {"code.find-references", "Find All References", icon::kSearch, kShift | ImGuiKey_F12, [](App& app) { static_cast<CodeEditor*>(app.ActiveEditor())->View().AskAtCursor(CodeQuestion::Kind::References); },
         [](const App& app) { return IsHelped(app, CodeQuestion::Kind::References); }, {}, 0, true},
        {"code.rename", "Rename Symbol", icon::kPencil, ImGuiKey_F2, [](App& app) { app.servers.rename.Open(app); },
         [](const App& app) { return IsHelped(app, CodeQuestion::Kind::Rename); }, {}, 0, true},
        {"code.format", "Format Document", icon::kTextSelect, kShift | kAlt | ImGuiKey_F, [](App& app) { static_cast<CodeEditor*>(app.ActiveEditor())->View().AskAtCursor(CodeQuestion::Kind::Format); },
         [](const App& app) { return IsHelped(app, CodeQuestion::Kind::Format); }, {}, 0, true},
        {"code.restart-servers", "Language Servers: Restart", icon::kRefreshCw, 0, [](App& app) { app.servers.Restart(); }, [](const App&) { return GetSettings().On("code.language-servers"); }, {}},
        {"tools.settings", "Settings", icon::kSettings, kCtrl | ImGuiKey_Comma, [](App& app) { app.OpenDocument("Settings"); }, {}, {}},
        {"tools.import-vscode", "Import Settings from VS Code", icon::kDownload, 0, ImportFromVsCode, [](const App&) { return !GetSettings().Path(SettingLayer::Editor).empty(); }, {}},
        {"git.push-all", "Git: Push All", icon::kArrowUp, 0, StartPush, [](const App& app) { return app.git.IsRepository() && !app.push.IsRunning(); }, {}},
        {"git.push-stop", "Git: Stop Push", icon::kCircleStop, 0, [](App& app) { app.push.Stop(); }, [](const App& app) { return app.push.IsRunning(); }, {}},
        {"ssh.unlock", "Unlock SSH Key...", icon::kLockKeyholeOpen, 0, [](App& app) { app.ssh.AskToUnlock(); }, [](const App& app) { return app.ssh.IsOpen(); }, {}},
        {"ssh.lock", "Lock SSH Key", icon::kLockKeyhole, 0, [](App& app) { app.ssh.Lock(app); }, [](const App& app) { return app.ssh.IsUnlocked(); }, {}},
        {"tools.reports", "Show the Reports", icon::kFolderOpen, 0, [](App& app) { app.host.OpenFolder(app.reports); }, {}, {}},
        {"browser.connect", "Browser: Connect Chrome", icon::kGlobe, 0, browser::Connect, {}, {}},
        {"app.restart", "Restart Editor", icon::kRotateCcw, 0, [](App& app) { app.updates.Restart(app); }, {}, {}},
        {"app.upgrade", "Upgrade to the New Release", icon::kDownload, 0, [](App& app) { app.releases.Upgrade(app); }, [](const App& app) { return app.releases.Found() && !app.releases.IsDownloading(); }, {}},
        {"app.look-for-release", "Look for a New Release", icon::kGlobe, 0, [](App& app) { app.releases.Look(app); }, {}, {}},
        {"agent.focus", "Agent: Focus Input", icon::kMessageSquare, kAlt | ImGuiKey_Y, [](App& app) { app.chat.Focus(app); }, {}, {}},
        {"agent.new", "Agent: New Conversation", icon::kPlus, kAlt | kShift | ImGuiKey_Y, [](App& app) { app.chat.New(), app.chat.Focus(app); }, {}, {}},
        {"agent.trust", "Agent: Trust This Folder", icon::kCheck, 0, [](App& app) { app.chat.AskTrust(); }, [](const App& app) { return app.HasFolder() && !app.chat.IsTrusted(); }, {}},
        {"agent.mention", "Agent: Mention Selection", icon::kFileText, kAlt | ImGuiKey_K, [](App& app) { app.chat.Mention(app); }, HasDocument, {}},
        {"agent.fix", "Agent: Fix Problems", icon::kBug, 0, [](App& app) { app.chat.Fix(app); }, {}, {}},
        {"markdown.preview", "Markdown: Open Preview", icon::kEye, kCtrl | kShift | ImGuiKey_V, TogglePreview, CanPreview, {}},
        {"markdown.preview-side", "Markdown: Open Preview to the Side", icon::kEye, kCtrl | ImGuiKey_K, OpenPreviewBeside, CanPreview, {}, ImGuiKey_V},
    };
}

} // namespace

const std::vector<Command>& Commands() {
    static const std::vector<Command> commands = BuildCommands();
    return commands;
}

const Command* FindCommand(std::string_view id) {
    const auto found = std::ranges::find_if(Commands(), [&](const Command& command) { return id == command.id; });
    return found == Commands().end() ? nullptr : &*found;
}

namespace {

std::string ShortcutId(const Command& command) { return std::string("shortcut.") + command.id; }

/// "Ctrl+Shift+E", as the settings keep it. Nothing when a part is not a key.
ImGuiKeyChord ParseKeys(const std::string& text) {
    ImGuiKeyChord keys = ImGuiKey_None;
    for (const auto part : std::views::split(text, '+')) {
        const ImGuiKey found = KeyNamed(std::string_view(part.begin(), part.end()));
        if (found == ImGuiKey_None) return ImGuiKey_None;
        keys |= found;
    }
    return keys;
}

struct Steps {
    ImGuiKeyChord keys = ImGuiKey_None;
    /// Pressed after them, as the V of "Ctrl+K V". None for most.
    ImGuiKeyChord then = ImGuiKey_None;
};

Steps ParseSteps(const std::string& text) {
    const size_t space = text.find(' ');
    if (space == std::string::npos) return {ParseKeys(text), ImGuiKey_None};
    const Steps steps{ParseKeys(text.substr(0, space)), ParseKeys(text.substr(space + 1))};
    return steps.then ? steps : Steps();
}

/// Keys of each command, in the order of Commands(). Read again only when a setting changed.
const std::vector<Steps>& KeysInUse() {
    static std::vector<Steps> keys;
    static int version = -1;
    if (version == GetSettings().Version()) return keys;
    version = GetSettings().Version();
    keys.clear();
    for (const Command& command : Commands()) keys.push_back(ParseSteps(GetSettings().Text(ShortcutId(command))));
    return keys;
}

} // namespace

bool IsAvailable(const App& app, const Command& command) { return !command.available || command.available(app); }

bool RunCommand(App& app, std::string_view id) {
    const Command* command = FindCommand(id);
    if (!command) return app.pythonTools.Run(app, id) || app.plugins.RunCommand(app, id) || app.mods.RunCommand(app, id);
    if (!IsAvailable(app, *command)) return false;
    WriteLog("info", "Command", id);
    command->run(app);
    return true;
}

namespace {

/// The first step that was pressed and waits for the second one.
ImGuiKeyChord g_firstStep = ImGuiKey_None;
/// The letter of the second step can come a frame after its key, and is not for the text.
int g_quietFrames = 0;

/// True while the keys belong to a command of two steps.
bool HandleSecondStep(App& app) {
    if (g_firstStep || g_quietFrames > 0) ImGui::GetIO().InputQueueCharacters.resize(0);
    g_quietFrames = std::max(g_quietFrames - 1, 0);
    if (!g_firstStep) return false;
    const ImGuiKeyChord pressed = PressedKeys();
    if (!pressed) return !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || (g_firstStep = ImGuiKey_None);
    const ImGuiKeyChord first = std::exchange(g_firstStep, ImGuiKey_None);
    g_quietFrames = 2;
    for (size_t i = 0; i < Commands().size(); ++i)
        if (KeysInUse()[i].keys == first && KeysInUse()[i].then == pressed) RunCommand(app, Commands()[i].id);
    ImGui::SetKeyOwner(static_cast<ImGuiKey>(pressed & ~ImGuiMod_Mask_), ImGui::GetID("##second-step"), ImGuiInputFlags_LockThisFrame);
    return true;
}

} // namespace

void HandleShortcuts(App& app) {
    if (app.leaving) return; // the question comes first
    if (app.isRecordingKeys) return void(app.isRecordingKeys = false); // the screen of settings asks again in each frame
    if (HandleSecondStep(app)) return;
    const std::vector<Command>& commands = Commands();
    const CodeEditor* code = TextInFront(app);
    const bool isInText = code && code->HasKeys();
    for (size_t i = 0; i < commands.size(); ++i) {
        const Command& command = commands[i];
        const auto [keys, then] = KeysInUse()[i];
        if (!keys || (command.isOfText && !isInText)) continue;
        const bool isPlainKey = (keys & ImGuiMod_Mask_) == 0 && !(keys >= ImGuiKey_F1 && keys <= ImGuiKey_F12);
        if (TerminalHasKeys() && !PassesTerminal(command.id, keys)) continue; // the shell has its own
        if (isPlainKey && ImGui::GetIO().WantTextInput) continue;
        // ImGui takes Alt and a letter as writing while a field is open, and Ctrl+Alt too, as AltGr. Here they are keys of commands,
        // as in VS Code, so that Ctrl+Alt+B also works from the message of a conversation.
        const ImGuiInputFlags repeat = command.isOfText ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None;
        const bool isAltKey = (keys & ImGuiMod_Alt) && ImGui::GetIO().WantTextInput;
        const bool isPressed = isAltKey ? ImGui::IsKeyChordPressed(keys, repeat) : ImGui::Shortcut(keys, ImGuiInputFlags_RouteGlobal | repeat);
        if (!isPressed || !IsAvailable(app, command)) continue;
        if (then) g_firstStep = keys;
        else RunCommand(app, command.id);
    }
    // The other keys of the zoom in VS Code: + is Shift and = on most keyboards, and the keypad has its own.
    constexpr std::pair<const char*, ImGuiKeyChord> kMoreZoomKeys[] = {
        {"view.zoom-in", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal}, {"view.zoom-in", ImGuiMod_Ctrl | ImGuiKey_KeypadAdd},
        {"view.zoom-out", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Minus}, {"view.zoom-out", ImGuiMod_Ctrl | ImGuiKey_KeypadSubtract},
        {"view.zoom-reset", ImGuiMod_Ctrl | ImGuiKey_Keypad0}};
    for (const auto& [id, keys] : kMoreZoomKeys)
        if (ImGui::Shortcut(keys, ImGuiInputFlags_RouteGlobal)) RunCommand(app, id);
}

void CommandMenuItem(App& app, std::string_view id, const char* title) {
    const Command* command = FindCommand(id);
    if (!command) return;
    const bool checked = command->checked && command->checked(app);
    if (MenuEntry(title ? title : command->title, command->icon, KeysText(*command).c_str(), checked, IsAvailable(app, *command)))
        RunCommand(app, command->id);
}

void CommandButton(App& app, const char* id) {
    const Command* command = FindCommand(id);
    if (!command) return;
    const std::string tooltip = TitleWithKeys(id);
    const bool checked = command->checked && command->checked(app);
    if (IconButton(id, command->icon, tooltip.c_str(), checked, IsAvailable(app, *command))) RunCommand(app, command->id);
}

void DrawCommandRow(App& app, std::initializer_list<const char*> ids, ImVec2 from, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, (Px(metric::kAction) - ImGui::GetFontSize()) * 0.5f));
    for (const char* id : ids) {
        if (!FindCommand(id)) continue;
        ImGui::SetCursorPos({from.x, from.y + (height - ImGui::GetFrameHeight()) * 0.5f});
        CommandButton(app, id);
        from.x += Px(kCommandWidth);
    }
    ImGui::PopStyleVar();
}

std::string ShownKeys(const std::string& kept) {
    const auto [keys, then] = ParseSteps(kept);
    return !keys ? kept : LabelOfKeys(keys) + (then ? " " + LabelOfKeys(then) : std::string());
}

std::string KeysText(const Command& command) { return ShownKeys(GetSettings().Text(ShortcutId(command))); }

bool IsShortcut(ImGuiKeyChord keys) {
    for (size_t i = 0; i < Commands().size(); ++i)
        if (KeysInUse()[i].keys == keys && !Commands()[i].isOfText) return true;
    return false;
}

std::string TitleWithKeys(std::string_view id) {
    const Command* command = FindCommand(id);
    const std::string keys = command ? KeysText(*command) : "";
    return !command ? "" : keys.empty() ? command->title : std::string(command->title) + "  (" + keys + ")";
}

ImGuiKeyChord PressedKeys() {
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadStart; ++key) {
        if (key >= ImGuiKey_LeftCtrl && key <= ImGuiKey_RightSuper) continue;
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false)) return ImGui::GetIO().KeyMods | key;
    }
    return ImGuiKey_None;
}

SettingSection ShortcutSettings() {
    SettingSection section{"Keyboard shortcuts", {}};
    for (const Command& command : Commands()) {
        Setting setting;
        setting.id = ShortcutId(command);
        setting.title = command.title;
        setting.type = SettingType::Keys;
        setting.standard = (command.keys ? NameOfKeys(command.keys) : std::string()) + (command.then ? " " + NameOfKeys(command.then) : std::string());
        section.settings.push_back(std::move(setting));
    }
    return section;
}

} // namespace next

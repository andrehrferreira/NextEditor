#pragma once
#include "agent/assistant.h"
#include "agent/board.h"
#include "app/editor.h"
#include "app/groups.h"
#include "code/copy_picture.h"
#include "git/git.h"
#include "git/push_all.h"
#include "git/ssh_vault.h"
#include "mods/mods.h"
#include "platform/crash_report.h"
#include "platform/later.h"
#include "platform/log_level.h"
#include "plugins/plugins.h"
#include "pulls/pulls.h"
#include "remote/host_link.h"
#include "remote/python_tools.h"
#include "remote/remote.h"
#include "rulebook/rulebook.h"
#include "services_page/key_box.h"
#include "services_page/question.h"
#include "update/update.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace next {

class Host;

/// What the side bar shows.
enum class SideView { Files, Search, Changes, Pulls };
/// Panels of the block below the document.
enum class BottomTab { Problems, Output, Terminal };

/// Start of the name of the tab of a conversation of the agent, such as "agent:3".
inline constexpr std::string_view kAgentDocument = "agent:";
/// The same for a panel of a mod, such as "mod:tools/My panel".
inline constexpr std::string_view kPanelDocument = "mod:";
/// The same for a file of Markdown as it is read, such as "preview:docs/plan.md".
inline constexpr std::string_view kPreviewDocument = "preview:";

/// Something open in a tab. The kind of file decides which editor it gets.
struct Document {
    /// Name in the tab.
    std::string file;
    const char* icon = "";
    /// Kind of editor in words, for the search.
    const char* kind = "";
    /// For files: path from the open folder with "/", or a whole path when it is outside of it. Empty for the others.
    std::string path;
    /// Makes the editor when the document is first shown.
    std::function<std::shared_ptr<Editor>(App&)> create;
    std::shared_ptr<Editor> editor;
    /// What the session of before knew about it, as JSON, until its editor is made.
    std::string kept;
    /// Number of the group whose tabs it is in.
    int group = 1;

    /// What tells it apart from the others: the path of a file, the name of the rest.
    const std::string& Name() const { return path.empty() ? file : path; }
    /// It is a conversation of the agent.
    bool IsChat() const { return path.empty() && file.starts_with(kAgentDocument); }
    /// It is a panel of a mod, which the person looks at beside the work.
    bool IsPanel() const { return path.empty() && file.starts_with(kPanelDocument); }
    /// It is a preview of the file Previewed().
    bool IsPreview() const { return path.empty() && file.starts_with(kPreviewDocument); }
    std::string Previewed() const { return file.substr(kPreviewDocument.size()); }
};

/// Where the tab of a panel was when it left the window, so that it comes back there.
struct PanelPlace {
    /// The groups as they were with it.
    GroupNode groups;
    int group = 0;
    /// Names of the tabs of its group, in their order, with its own.
    std::vector<std::string> tabs;
    bool wasFront = false;
    /// The person closed it, so it waits for the person. The others wait only for their mod.
    bool isClosed = false;
};

/// Message that shows for a moment over the window.
struct Toast {
    LogLevel level = LogLevel::Info;
    std::string text;
    float seconds = 0;
};

struct LogLine {
    std::string time;
    LogLevel level = LogLevel::Info;
    std::string source;
    std::string text;
    /// Place in a file that the message is about. A click opens it.
    std::string file;
    int line = 0;
    /// Counts from the first message of this session.
    long long number = 0;
};

/// What waits until the person decides about the work that is not saved, or that goes on.
struct Leaving {
    std::function<void(App&)> then;
    /// Name of the only document that goes away, empty when the whole editor does.
    std::string only;
    /// The question is about what works in this window, and the one about what is not saved comes after it.
    bool isAboutWork = false;

    /// What the person is asked, for who has to wait for the answer.
    const char* Question() const { return isAboutWork ? "if the window closes while Claude works" : "what to do with the unsaved work"; }
};

/// What is open around the document, with the sizes at 100 percent scale.
struct Panels {
    bool operator==(const Panels&) const = default;

    bool side = true;
    bool bottom = false;
    SideView view = SideView::Files;
    BottomTab tab = BottomTab::Terminal;
    float sideWidth = 280;
    float bottomHeight = 260;
};

/// All the state of the editor. Panels read and change it; nothing here draws.
class App {
public:
    /// `root` is the folder with the files that come with the editor. `folder` is the one that is open, empty for none.
    App(Host& host, std::filesystem::path root, std::filesystem::path folder);
    ~App();

    /// Advances the plugins, the agent and git. Call before the panels are drawn.
    void BeginFrame(float seconds);

    // ─── The folder ──────────────────────────────────────────────────────
    bool HasFolder() const { return !folder.empty(); }
    /// Name of the open folder, "NextEditor" without one.
    std::string ProjectName() const;
    /// Opens another folder in a new window and closes this one. Asks first about what is not saved.
    void OpenFolder(const std::filesystem::path& next);
    /// File that comes with the editor, by its path from there, such as "python/nexteditor_mcp.py".
    std::filesystem::path ProgramFile(std::string_view relative) const { return m_root / relative; }
    /// Whole path of a document or of a path from the open folder. A whole path stays as it is.
    std::filesystem::path Resolve(std::string_view path) const;
    /// The opposite: from the open folder when the file is in it, and the whole path otherwise. Always with "/".
    std::string Relative(const std::filesystem::path& file) const;
    /// Text of a file as it is on the disk, empty when it cannot be read.
    std::string ReadText(std::string_view path) const;
    /// Tells the explorer, the search and git that files changed now, without waiting until they look again.
    void ScanNow();
    /// Changes with each ScanNow.
    int FilesVersion() const { return m_filesVersion; }

    /// Runs `then` now, or after the person saves or gives up what is not saved.
    /// `only` is the name of the one document that goes away.
    void Leave(std::function<void(App&)> then, const std::string& only = {});
    /// Names of what is not saved, or only this one when it has a name.
    std::vector<std::string> Unsaved(const std::string& only = {}) const;

    // ─── Blocks around the document ──────────────────────────────────────
    void ShowSide(SideView view) { panels.view = view, panels.side = true; }
    /// Closes the side bar when it already shows this.
    void ToggleSide(SideView view);
    void ShowBottom(BottomTab tab) { panels.tab = tab, panels.bottom = true; }

    // ─── Documents ───────────────────────────────────────────────────────
    /// Shows a document by its name ("Settings", "Plugins", "agent:3") or the path of a file. Returns false when there is none.
    /// `group` is for the session, which knows where each tab was.
    bool OpenDocument(std::string_view name, std::optional<int> group = {});
    /// Opens a tab for a file that is not on the disk any more, whose text the session still has.
    bool OpenMissing(const std::string& path, int group);
    /// Opens a file of text, at a line when it is above 0. Lines count from 1.
    void OpenText(const std::string& path, int line = 0);
    /// Closes a tab. Asks first when it is not saved.
    void CloseDocument(size_t index);
    void ReopenDocument();
    /// The file of a tab has another path now. What is not saved and the place of the cursor stay.
    void MoveDocument(size_t index, const std::string& path);
    /// The tab of this editor of pictures shows another one from now on, with the same editor. False when that picture has a tab
    /// already, which comes to the front instead, or when it is gone.
    bool ShowInstead(const Editor& editor, const std::string& picture);
    /// What its tab reads: the title of a conversation or of a panel, the name of the rest.
    std::string TitleOf(const Document& document) const;
    bool HasDocument() const { return activeDocument < documents.size(); }
    /// Null when no tab is open.
    Document* ActiveDocument() { return HasDocument() ? &documents[activeDocument] : nullptr; }
    const Document* ActiveDocument() const { return HasDocument() ? &documents[activeDocument] : nullptr; }
    /// The editor of the active document, made on first use. Null when no tab is open.
    Editor* ActiveEditor();
    /// The editor of any tab, made on first use.
    Editor* EditorOf(size_t index);
    /// The same without making it.
    const Editor* CurrentEditor() const { return HasDocument() ? documents[activeDocument].editor.get() : nullptr; }
    bool IsDirty(const Document& document) const { return document.editor && document.editor->IsDirty(); }
    /// Call after a document wrote its file, with the path of the document. The plugins and git take the new version.
    void FileSaved(const std::string& path);

    // ─── Groups of tabs ──────────────────────────────────────────────────
    /// Indexes of the tabs of a group, in their order.
    std::vector<size_t> TabsOf(int group) const;
    /// Brings a tab to the front of its group, and makes that group the active one.
    void Activate(size_t index);
    /// Makes a group the active one, with the tab that was in front of it.
    void FocusGroup(int group);
    /// A new empty group beside the active one, which becomes the active group. Returns its number.
    int NewGroup(Side side);
    /// Divides the active group: its tab in front goes to a new group beside it. A group with only that tab gets an empty one
    /// beside it, or a new conversation when the tab is one.
    void SplitActive(Side side);
    /// Moves a tab to another group, before the tab `before` of it, or at its end.
    void MoveTab(size_t index, int group, std::optional<size_t> before = {});
    /// Moves a tab to a new group beside `beside`.
    void MoveTabToNewGroup(size_t index, int beside, Side side);
    /// Closes the tabs of a group, but not those that are not saved, and the group when it is empty.
    void CloseGroup(int group);
    /// Keeps the groups and the active tab in step after the tabs changed: every tab in a group that exists, and each group with a
    /// tab in front.
    void SettleGroups();
    /// Takes a group out when it has no tab. The last one for files and conversations stays, also beside panels.
    void DropEmptyGroup(int group);
    /// A group with nothing but panels of mods, where files and conversations do not open.
    bool IsOfPanels(int group) const;
    /// When the active group is one of those, a group for files and conversations becomes the active one.
    void LeavePanels();

    // ─── Panels of mods ──────────────────────────────────────────────────
    // Nothing here takes the keyboard or the active group of the person.
    /// Gives a panel its tab: where it was the last time, or beside the conversation when it is new.
    void PlacePanel(const std::string& name);
    /// Takes its tab out of the window and remembers where it was.
    void RemovePanel(const std::string& name, bool isClosed);
    /// Brings its tab to the front of its group, also one that the person had closed.
    void ShowPanel(const std::string& name);
    bool HasTab(std::string_view name) const;
    /// Its tab is in front of its group.
    bool IsFront(std::string_view name) const;
    /// The active document, or the one that the person works with while a panel is the active one.
    const Document* FileInFront() const;

    // ─── Messages ────────────────────────────────────────────────────────
    void Log(LogLevel level, std::string source, std::string text, std::string file = {}, int line = 0);
    /// A log line that also shows over the window for a moment.
    void Notify(LogLevel level, std::string source, std::string text, std::string file = {}, int line = 0);
    /// Number of the next message.
    long long NextMessage() const { return m_messages; }

    Host& host;
    /// The open folder, empty for none.
    const std::filesystem::path folder;
    Git git;
    /// The push of the repository with its submodules.
    PushAll push;
    /// Pull requests of GitHub and GitLab.
    Pulls pulls;
    /// Passphrases of SSH keys for git, typed once.
    SshVault ssh;
    /// Where the person types the key of an AI service.
    ServiceKeyBox serviceKey;
    /// What the person is asked before an AI service is paid.
    ServiceQuestion serviceQuestion;
    Plugins plugins;
    /// Python that runs inside of the editor.
    Mods mods;
    Assistant chat;
    /// Scripts and agents that control this editor.
    Remote remote;
    /// The one process for all the windows.
    HostLink link;
    /// Scripts of the folder in the menu.
    PythonTools pythonTools;
    /// Directives and lessons of the folder, for every agent.
    Rulebook rulebook;
    /// What waits for the person and what comes next.
    Board board;
    /// Newer builds of the editor, and the restart into them.
    Updates updates;

    /// The tabs of all the groups. Those of one group are in their order here.
    std::vector<Document> documents;
    /// The tab in front of the active group, or the end of the list when that group is empty.
    size_t activeDocument = 0;
    /// The groups of the window and their places.
    GroupNode groups;
    int activeGroup = 1;
    /// Changes each time that a group comes or goes, so that a drawing of the groups knows that its tree is not the same.
    int groupsVersion = 0;
    /// Width of all the groups together at 100 percent scale, as it was drawn last. 0 before the first time.
    float groupsWidth = 0;
    /// Where the panels were that have no tab now, by name.
    std::map<std::string, PanelPlace> panelPlaces;
    std::vector<LogLine> log;
    std::vector<Toast> toasts;
    /// Report of the crash that closed the editor before, until the person has seen it.
    std::optional<CrashSummary> crash;
    /// The windows that did not close were looked for.
    bool hasLookedBack = false;
    /// Folder of the logs and the crash reports.
    std::filesystem::path reports;
    /// Folders opened before, the last one first.
    std::vector<std::filesystem::path> recent;
    Panels panels;
    /// Folders of the explorer whose insides are shown.
    std::set<std::string> openFolders;

    /// Set while the person has to decide about unsaved work, or about work that goes on.
    std::optional<Leaving> leaving;
    /// What the person is choosing in the dialogs of Windows.
    Later<std::filesystem::path> pickedFolder;
    Later<std::filesystem::path> pickedFile;
    /// The picture that the person copied, until it is in the clipboard.
    CopyPicture copiedPicture;

    // Requests from commands that the screens answer on the next frame.
    /// The next keys are for the screen of settings, not for the commands.
    bool isRecordingKeys = false;
    /// Opens the palette with this text: empty for files, ">" for commands.
    std::optional<std::string> openPalette;
    /// Section that the screen of settings shows next.
    std::string settingSection;
    /// The active tab has to be brought into view.
    bool selectDocumentTab = false;
    bool focusSearch = false;

private:
    void AddDocument(Document document, std::optional<int> group = {});
    /// Takes an empty group out, unless it is the last one.
    void DropGroup(int group);
    /// A number that no group has, nor had one that a panel remembers.
    int FreeGroup() const;
    /// The panel has no place from before, or no group of it is left.
    void PlaceNewPanel(const std::string& name);
    void AddPanel(const std::string& name, int group, size_t place, bool isFront);
    /// Before a tab leaves its group, the one after it comes to the front, or the one before when it was the last.
    void ShowTabBeside(size_t index);
    /// Takes a tab out, and its group when it was the only one.
    void TakeTab(size_t index);
    /// Puts changed settings to use, and says when one of their files is broken.
    void WatchSettings();

    std::filesystem::path m_root;
    /// Paths of the tabs that were closed, the last one at the end.
    std::vector<std::string> m_closed;
    std::string m_settingProblems;
    int m_filesVersion = 0;
    long long m_messages = 0;
};

} // namespace next

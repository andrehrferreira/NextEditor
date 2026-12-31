#include "app/app.h"
#include "agent/board_page.h"
#include "agent/editor_agent.h"
#include "app/session.h"
#include "browser/browser.h"
#include "code/editor_code.h"
#include "code/editor_picture.h"
#include "code/editor_preview.h"
#include "git/editor_diff.h"
#include "mods/editor_panel.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "plugins/editor_plugins.h"
#include "pulls/pulls_screen.h"
#include "services_page/services_page.h"
#include "rulebook/editor_learning.h"
#include "settings/editor_settings.h"
#include "settings/workspace_file.h"
#include "terminal/terminal.h"
#include "ui/file_icons.h"
#include "ui/icons.h"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <imgui.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMaxToasts = 4;
constexpr size_t kMaxClosed = 20;
/// Of the width of all the groups, for a new column with a panel of a mod.
constexpr float kPanelPart = 0.25f;
/// What a panel needs to be read, and what the groups beside it keep. With less, the panel is a tab behind the others.
constexpr float kNarrowestPanel = 280, kNarrowestWork = 320;

std::string ClockText() {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    char text[16] = {};
    std::strftime(text, sizeof text, "%H:%M:%S", std::localtime(&now));
    return text;
}

template <typename T>
std::shared_ptr<Editor> Make(App& app) {
    return std::make_shared<T>(app);
}

/// The pages of the editor itself, by the name in their tab.
std::optional<Document> OwnDocument(const App& app, std::string_view name) {
    if (name == "Settings") return Document{"Settings", icon::kSettings, "Page", "", Make<SettingsEditor>, nullptr, {}};
    if (name == kServicesDocument) return Document{std::string(name), icon::kSparkles, "Page", "", [](App&) -> std::shared_ptr<Editor> { return std::make_shared<ServicesPage>(); }, nullptr, {}};
    if (name == kBoardDocument) return Document{std::string(name), icon::kListTodo, "Page", "", [](App&) -> std::shared_ptr<Editor> { return std::make_shared<BoardPage>(); }, nullptr, {}};
    if (name == "Plugins") return Document{"Plugins", icon::kPuzzle, "Page", "", Make<PluginsEditor>, nullptr, {}};
    if (name == kRepositoriesDocument) return Document{std::string(name), icon::kGitPullRequest, "Page", "", [](App&) -> std::shared_ptr<Editor> { return std::make_shared<RepositoriesPage>(); }, nullptr, {}};
    if (name.starts_with(kPullDocument))
        return Document{std::string(name), icon::kGitPullRequest, "Pull request", "", [key = std::string(name.substr(kPullDocument.size()))](App&) -> std::shared_ptr<Editor> { return std::make_shared<PullPage>(key); }, nullptr, {}};
    if (name == "Learning") return Document{"Learning", icon::kLightbulb, "Page", "", [](App& app) -> std::shared_ptr<Editor> { return std::make_shared<LearningEditor>(app.rulebook); }, nullptr, {}};
    if (name.starts_with(kAgentDocument) && app.chat.Find(name))
        return Document{std::string(name), icon::kBot, "Agent", "", [chat = std::string(name)](App&) -> std::shared_ptr<Editor> { return std::make_shared<AgentEditor>(chat); }, nullptr, {}};
    if (name.starts_with(kPanelDocument))
        return Document{std::string(name), icon::kZap, "Panel", "", [panel = std::string(name)](App&) -> std::shared_ptr<Editor> { return std::make_shared<PanelEditor>(panel); }, nullptr, {}};
    if (name.starts_with(kPreviewDocument)) {
        const std::string path(name.substr(kPreviewDocument.size()));
        std::error_code problem;
        if (app.HasTab(path) || fs::is_regular_file(app.Resolve(path), problem)) return Document{std::string(name), icon::kEye, "Preview", "", [path](App&) -> std::shared_ptr<Editor> {
            if (IsSvg(path)) return std::make_shared<PictureEditor>(path);
            return std::make_shared<PreviewEditor>(path);
        }, nullptr, {}};
    }
    if (name.starts_with(kDiffDocument)) {
        std::string_view rest = name.substr(kDiffDocument.size());
        if (rest.starts_with(kDiffCommitPrefix)) {
            rest.remove_prefix(kDiffCommitPrefix.size());
            const size_t colon = rest.find(':');
            if (colon != std::string_view::npos && colon > 0 && colon + 1 < rest.size()) {
                const std::string commitHash(rest.substr(0, colon));
                const std::string path(rest.substr(colon + 1));
                return Document{std::string(name), icon::kGitBranch, "Diff", "", [path, commitHash](App& owner) -> std::shared_ptr<Editor> { return std::make_shared<DiffEditor>(owner, path, false, commitHash); }, nullptr, {}};
            }
        }
        const bool isStaged = rest.starts_with(kDiffStagedPrefix);
        if (isStaged) rest.remove_prefix(kDiffStagedPrefix.size());
        const std::string path(rest);
        if (!path.empty())
            return Document{std::string(name), icon::kGitBranch, "Diff", "", [path, isStaged](App& owner) -> std::shared_ptr<Editor> { return std::make_shared<DiffEditor>(owner, path, isStaged); }, nullptr, {}};
    }
    return {};
}

Document CodeDocument(const std::string& path) {
    return {path.substr(IsUntitled(path) ? kUntitled.size() : path.find_last_of('/') + 1), IconOf(path).image, "File", path, [path](App& app) -> std::shared_ptr<Editor> {
        if (IsPicture(path) && !IsSvg(path)) return std::make_shared<PictureEditor>(path);
        return std::make_shared<CodeEditor>(app, path);
    }, nullptr, {}};
}

} // namespace

App::App(Host& hostRef, fs::path root, fs::path opened) : host(hostRef), folder(std::move(opened)), m_root(std::move(root)) {
    WatchStorage(); // before the first program starts
    host.SetTitle(HasFolder() ? ProjectName() + " - NextEditor" : "NextEditor");
    ssh.Open(*this); // before the first program starts, so that each one has its address
    if (HasFolder()) Log(LogLevel::Info, "Editor", "Folder " + PathText(folder) + " opened"), git.Open(folder);
    remote.Open(*this);
    browser::Refresh(*this);
    plugins.OpenProject(*this); // they find the editor through the channel
    mods.Open(*this);
}

App::~App() = default;

// ─── The folder ─────────────────────────────────────────────────────────────

std::string App::ProjectName() const {
    if (!HasFolder()) return "NextEditor";
    return folder.has_filename() ? PathText(folder.filename()) : PathText(folder); // a drive has no name of its own
}

bool App::OpenNext(const std::string& argument) {
    std::vector<std::string> arguments = updates.Carried();
    arguments.push_back(argument);
    if (OpenProgram(OwnProgram(), arguments)) return true;
    Notify(LogLevel::Error, "Editor", "Another window of the editor could not be opened");
    return false;
}

void App::LeaveFor(const std::string& argument) {
    Leave([argument](App& app) {
        if (app.OpenNext(argument)) app.isReplaced = true, app.host.CloseNow();
    });
}

void App::OpenFolder(const fs::path& next) { LeaveFor(PathText(next)); }

void App::CloseFolder() { LeaveFor("--new-window"); }

void App::OpenWorkspace(const fs::path& file) {
    if (const WorkspaceFile workspace = ReadWorkspace(file); !workspace.problem.empty()) return Notify(LogLevel::Error, "Workspace", workspace.problem);
    OpenFolder(file); // the new window reads it
}

void App::OpenChosen(const fs::path& file) { IsWorkspaceFile(file) ? OpenWorkspace(file) : OpenText(Relative(file)); }

void App::SaveWorkspace(const fs::path& file) {
    if (file.extension() != kWorkspaceEnding) return Notify(LogLevel::Error, "Workspace", "The name of a workspace file ends with .next-workspace");
    if (const std::string problem = WriteWorkspace(file, folder, GetSettings().WorkspaceText()); !problem.empty()) return Notify(LogLevel::Error, "Workspace", PathText(file) + " could not be written: " + problem);
    workspace = file;
    Notify(LogLevel::Info, "Workspace", PathText(file) + " opens this project");
}

void App::TakeWorkspace(const WorkspaceFile& opened) {
    workspace = opened.path;
    if (opened.others.empty()) return;
    std::string names;
    for (const std::string& other : opened.others) names += (names.empty() ? "" : ", ") + other;
    Notify(LogLevel::Warning, "Workspace", std::format("{} has {} folders, and a window has one. {} is open, and these are not: {}", PathText(workspace.filename()), opened.others.size() + 1, ProjectName(), names));
}

fs::path App::Resolve(std::string_view path) const { return folder / PathFrom(std::string(path)); }

std::string App::Relative(const fs::path& file) const {
    if (!HasFolder()) return PathText(file);
    const fs::path inside = file.lexically_normal().lexically_relative(folder.lexically_normal());
    return inside.empty() || *inside.begin() == ".." ? PathText(file) : PathText(inside);
}

std::string App::ReadText(std::string_view path) const { return ReadFile(Resolve(path)); }

void App::ScanNow() {
    ++m_filesVersion;
    git.Refresh();
}

std::vector<std::string> App::Unsaved(const std::string& only) const {
    std::vector<std::string> names;
    for (const Document& document : documents)
        if (IsDirty(document) && (only.empty() || document.Name() == only)) names.push_back(document.Name());
    return names;
}

void App::Leave(std::function<void(App&)> then, const std::string& only) {
    if (Unsaved(only).empty()) then(*this);
    else leaving = Leaving{std::move(then), only};
}

void App::ToggleSide(SideView view) {
    if (panels.side && panels.view == view) panels.side = false;
    else ShowSide(view);
}

// ─── Frame ──────────────────────────────────────────────────────────────────

void App::WatchSettings() {
    Settings& settings = GetSettings();
    settings.Update(ImGui::GetTime(), !ImGui::IsAnyItemActive());
    std::string problems;
    for (const SettingLayer layer : {SettingLayer::Editor, SettingLayer::Project})
        if (!settings.Problem(layer).empty()) problems += PathText(settings.Path(layer)) + " cannot be read, so the values from before stay. ";
    if (problems != m_settingProblems && !problems.empty()) Notify(LogLevel::Error, "Settings", problems);
    m_settingProblems = problems;
    WatchStorage();
}

void App::WatchStorage() {
    m_storage.Keep(folder, GetSettings().Text("storage.temp-folder"), GetSettings().Text("storage.build-folder"));
    if (const std::string problem = m_storage.TakeProblem(); !problem.empty()) Log(LogLevel::Warning, "Storage", "Programs start without the folder of the setting: " + problem);
}

void App::BeginFrame(float seconds) {
    WatchSettings();
    storagePage.Update(*this);
    git.Update(ImGui::GetTime());
    push.Update(*this, ImGui::GetTime());
    pulls.Update(*this, ImGui::GetTime());
    ssh.Update(*this);
    pythonTools.Update(*this);
    ReadTerminals(*this);
    rulebook.Update(*this);
    registerOffer.Update(*this);
    updates.Update(ImGui::GetTime());
    releases.Update(*this, ImGui::GetTime());
    chat.Update(*this);
    supervisor.Update(*this);
    if (GetSettings().On("agent.board")) board.Update(*this);
    plugins.Update(*this, seconds);
    mods.Update(*this);
    servers.Update(*this);
    if (const std::optional<fs::path> picked = pickedFolder.Take(); picked && !picked->empty()) OpenFolder(*picked);
    if (const std::optional<fs::path> picked = pickedFile.Take(); picked && !picked->empty()) OpenChosen(*picked);
    if (const std::optional<fs::path> picked = pickedWorkspace.Take(); picked && !picked->empty()) SaveWorkspace(*picked);
    AskForPlaces();
    if (const std::vector<fs::path> dropped = host.TakeDropped(); !dropped.empty() && !chat.TakeDropped(*this, dropped))
        for (const fs::path& file : dropped) {
            std::error_code problem;
            if (!fs::is_directory(file, problem)) dropped.size() == 1 ? OpenChosen(file) : OpenText(Relative(file));
            else if (dropped.size() == 1) OpenFolder(file);
        }
    copiedPicture.Update(*this);
    for (Toast& toast : toasts) toast.seconds -= seconds;
    std::erase_if(toasts, [](const Toast& toast) { return toast.seconds <= 0; });
}

// ─── Documents ──────────────────────────────────────────────────────────────

void App::AddDocument(Document document, std::optional<int> group) {
    // A new tab goes beside the active one of its group, as in VS Code. A file opened while a chat or a panel is in front goes to
    // the group of the file worked on before, so that it does not cover the chat beside it.
    if (group) activeGroup = *group;
    SettleGroups();
    if (const Document* front = ActiveDocument(); !group && front && (front->IsChat() || front->IsPanel()) && !document.IsChat())
        if (const Document* worked = chat.WorkedOn(*this)) activeGroup = worked->group;
    if (!group) LeavePanels();
    SettleGroups();
    document.group = activeGroup;
    const size_t place = HasDocument() ? activeDocument + 1 : documents.size();
    documents.insert(documents.begin() + static_cast<std::ptrdiff_t>(place), std::move(document));
    Activate(place);
}

void App::NewFile() {
    int number = 1;
    while (HasTab(std::format("{}Untitled-{}", kUntitled, number))) ++number;
    AddDocument(CodeDocument(std::format("{}Untitled-{}", kUntitled, number)));
    ActiveEditor(); // it has no file that another part could read before it is drawn
    selectDocumentTab = true;
}

void App::SaveAs(const std::string& name) {
    if (!std::ranges::contains(m_withoutPlace, name)) m_withoutPlace.push_back(name);
}

void App::AskForPlaces() {
    if (const std::optional<fs::path> place = m_pickedPlace.Take()) {
        const std::string name = m_withoutPlace.front();
        m_withoutPlace.erase(m_withoutPlace.begin());
        if (place->empty()) m_withoutPlace.clear(); // the person gave up
        else SaveTo(name, *place);
    }
    if (m_pickedPlace.IsWorking()) return;
    std::erase_if(m_withoutPlace, [&](const std::string& name) { return !HasTab(name); });
    if (m_withoutPlace.empty()) return;
    const std::string& name = m_withoutPlace.front();
    const fs::path proposed = IsUntitled(name) ? chat.Folder() / PathFrom(name.substr(kUntitled.size()) + ".txt") : Resolve(name);
    host.PickPlace(m_pickedPlace, proposed, L"All files", L"*.*");
}

void App::SaveTo(const std::string& name, const fs::path& place) {
    const std::string path = Relative(place);
    const auto isThere = [&](const Document& document) {
        std::error_code problem;
        return document.path == path || (!document.path.empty() && !IsUntitled(document.path) && fs::equivalent(Resolve(document.path), place, problem));
    };
    const auto found = std::ranges::find(documents, name, &Document::Name), other = std::ranges::find_if(documents, isThere);
    CodeEditor* code = found == documents.end() ? nullptr : dynamic_cast<CodeEditor*>(found->editor.get());
    if (!code) return;
    if (other == found) return code->Save(*this);
    if (other != documents.end()) return Notify(LogLevel::Warning, "Code", std::format("{} was not saved: {} is open in another tab", found->file, path));
    if (const std::string problem = WriteWhole(place, code->TextForDisk()); !problem.empty()) return Notify(LogLevel::Error, "Code", std::format("{} was not saved: {}", found->file, problem));
    code->Buffer().MarkSaved(); // first, or the new editor takes it for a text over an older version of the file
    MoveDocument(static_cast<size_t>(found - documents.begin()), path);
    if (leaving && leaving->only == name) leaving->only = path, leaving->then = [path](App& app) { app.CloseDocument(static_cast<size_t>(std::ranges::find(app.documents, path, &Document::Name) - app.documents.begin())); };
    selectDocumentTab = true;
    Log(LogLevel::Info, "Code", path + " saved");
    FileSaved(path);
}

bool App::OpenMissing(const std::string& path, int group) {
    AddDocument(CodeDocument(path), group);
    return true;
}

bool App::OpenDocument(std::string_view name, std::optional<int> group) {
    const auto found = std::ranges::find_if(documents, [&](const Document& document) { return document.Name() == name; });
    if (found == documents.end()) {
        if (!group && name.starts_with(kPanelDocument)) return mods.ShowPanel(name);
        std::optional<Document> added = OwnDocument(*this, name);
        std::error_code problem;
        if (!added && fs::is_regular_file(Resolve(name), problem)) added = CodeDocument(std::string(name));
        if (!added) return false;
        AddDocument(std::move(*added), group);
    } else {
        Activate(static_cast<size_t>(found - documents.begin()));
    }
    selectDocumentTab = true;
    return true;
}

void App::OpenText(const std::string& path, int line) {
    // A drawing is looked at. Who wants its text has it in a tab already, or asks for a line of it.
    const std::string drawing = std::string(kPreviewDocument) + path;
    if (line <= 0 && IsSvg(path) && !HasTab(path) && OpenDocument(drawing)) return;
    if (!OpenDocument(path)) return Notify(LogLevel::Error, "Editor", path + " does not exist");
    if (CodeEditor* code = dynamic_cast<CodeEditor*>(ActiveEditor()); code && line > 0) code->GoToLine(line);
}

void App::CloseDocument(size_t index) {
    if (index >= documents.size()) return;
    const std::string name = documents[index].Name();
    Leave([name](App& app) {
        const auto found = std::ranges::find_if(app.documents, [&](const Document& document) { return document.Name() == name; });
        if (found == app.documents.end()) return;
        if (found->IsChat()) app.chat.Close(name); // the conversation ends with its tab
        else app.m_closed.push_back(name);
        if (app.m_closed.size() > kMaxClosed) app.m_closed.erase(app.m_closed.begin());
        if (found->IsPanel()) app.RemovePanel(name, true);
        else app.TakeTab(static_cast<size_t>(found - app.documents.begin()));
        app.selectDocumentTab = true;
    }, name);
}

void App::ReopenDocument() {
    while (!m_closed.empty()) {
        const std::string name = std::move(m_closed.back());
        m_closed.pop_back();
        if (OpenDocument(name)) return; // a file that is gone is left out
    }
}

void App::MoveDocument(size_t index, const std::string& path) {
    Document moved = CodeDocument(path);
    moved.kept = documents[index].kept;
    moved.group = documents[index].group;
    if (GroupNode* node = NodeOf(moved.group); node && node->active == documents[index].Name()) node->active = moved.Name();
    if (const CodeEditor* code = dynamic_cast<const CodeEditor*>(documents[index].editor.get())) {
        const std::shared_ptr<CodeEditor> editor = std::make_shared<CodeEditor>(*this, path);
        editor->Restore(code->Keep());
        moved.editor = editor;
    } else if (const PictureEditor* picture = dynamic_cast<const PictureEditor*>(documents[index].editor.get()); picture && IsPicture(path)) {
        const std::shared_ptr<PictureEditor> editor = std::make_shared<PictureEditor>(path);
        editor->Restore(picture->Keep());
        moved.editor = editor;
    }
    const std::string before = std::string(kPreviewDocument) + std::exchange(documents[index], std::move(moved)).path;
    const auto preview = std::ranges::find(documents, before, &Document::Name);
    if (preview == documents.end() || HasTab(std::string(kPreviewDocument) + path)) return;
    Document other = *OwnDocument(*this, std::string(kPreviewDocument) + path);
    other.group = preview->group;
    if (GroupNode* node = NodeOf(other.group); node && node->active == before) node->active = other.Name();
    *preview = std::move(other);
}

bool App::ShowInstead(const Editor& editor, const std::string& picture) {
    const std::string name = IsSvg(picture) ? std::string(kPreviewDocument) + picture : picture;
    const auto tab = std::ranges::find_if(documents, [&](const Document& document) { return document.editor.get() == &editor; });
    if (HasTab(name)) return OpenDocument(name), false;
    std::optional<Document> next = IsSvg(picture) ? OwnDocument(*this, name) : CodeDocument(picture);
    if (tab == documents.end() || !next) return false;
    next->group = tab->group, next->editor = tab->editor;
    if (GroupNode* node = NodeOf(tab->group); node && node->active == tab->Name()) node->active = name;
    *tab = std::move(*next); // in its place, because the window can be at its drawing
    return selectDocumentTab = true;
}

Editor* App::ActiveEditor() { return HasDocument() ? EditorOf(activeDocument) : nullptr; }

Editor* App::EditorOf(size_t index) {
    if (index >= documents.size()) return nullptr;
    Document& document = documents[index];
    if (!document.editor) {
        document.editor = document.create(*this);
        if (!document.kept.empty()) RestoreEditor(document.kept, *document.editor), document.kept.clear();
    }
    return document.editor.get();
}

// ─── Groups of tabs ─────────────────────────────────────────────────────────

std::vector<size_t> App::TabsOf(int group) const {
    std::vector<size_t> tabs;
    for (size_t i = 0; i < documents.size(); ++i)
        if (documents[i].group == group) tabs.push_back(i);
    return tabs;
}

void App::Activate(size_t index) {
    if (index >= documents.size()) return;
    activeGroup = documents[index].group;
    if (GroupNode* node = NodeOf(activeGroup)) node->active = documents[index].Name();
    SettleGroups();
}

void App::FocusGroup(int group) {
    if (!NodeOf(group)) return;
    activeGroup = group;
    SettleGroups();
}

int App::NewGroup(Side side) {
    SettleGroups();
    const int added = FreeGroup();
    SplitGroup(TreeOf(activeGroup), activeGroup, added, side);
    ++groupsVersion;
    FocusGroup(added);
    return added;
}

void App::SplitActive(Side side) {
    SettleGroups();
    if (HasDocument() && TabsOf(activeGroup).size() > 1) return MoveTabToNewGroup(activeDocument, activeGroup, side);
    const bool isChat = HasDocument() && documents[activeDocument].IsChat();
    NewGroup(side);
    if (isChat) chat.New(), chat.Focus(*this);
}

void App::MoveTab(size_t index, int group, std::optional<size_t> before) {
    if (index >= documents.size() || !NodeOf(group)) return;
    const int from = documents[index].group;
    if (from != group) ShowTabBeside(index);
    Document moved = std::move(documents[index]);
    documents.erase(documents.begin() + static_cast<std::ptrdiff_t>(index));
    if (before && *before > index) --*before;
    moved.group = group;
    const std::vector<size_t> tabs = TabsOf(group);
    const size_t place = before && *before <= documents.size() ? *before : tabs.empty() ? documents.size() : tabs.back() + 1;
    documents.insert(documents.begin() + static_cast<std::ptrdiff_t>(place), std::move(moved));
    if (from != group) DropEmptyGroup(from);
    Activate(place);
    selectDocumentTab = focusMovedTab = true;
}

void App::MoveTabToNewGroup(size_t index, int beside, Side side) {
    if (index >= documents.size()) return;
    const std::string name = documents[index].Name();
    FocusGroup(beside);
    const int added = NewGroup(side);
    MoveTab(static_cast<size_t>(std::ranges::find(documents, name, &Document::Name) - documents.begin()), added);
}

void App::ShowTabBeside(size_t index) {
    const int group = documents[index].group;
    GroupNode* node = NodeOf(group);
    if (!node || node->active != documents[index].Name()) return;
    const std::vector<size_t> tabs = TabsOf(group);
    const size_t at = static_cast<size_t>(std::ranges::find(tabs, index) - tabs.begin());
    node->active = tabs.size() < 2 ? "" : documents[tabs[at + 1 < tabs.size() ? at + 1 : at - 1]].Name();
}

void App::TakeTab(size_t index) {
    const int group = documents[index].group;
    ShowTabBeside(index);
    documents.erase(documents.begin() + static_cast<std::ptrdiff_t>(index));
    DropEmptyGroup(group);
    SettleGroups();
}

int App::FreeGroup() const {
    int last = std::ranges::max(AllGroups());
    for (const auto& [name, place] : panelPlaces) last = std::max(last, place.group);
    return last + 1;
}

bool App::IsOfPanels(int group) const {
    const std::vector<size_t> tabs = TabsOf(group);
    return !tabs.empty() && std::ranges::all_of(tabs, [&](size_t tab) { return documents[tab].IsPanel(); });
}

void App::LeavePanels() {
    if (!IsOfPanels(activeGroup)) return;
    const std::vector<int> all = GroupsOf(groups);
    if (const auto other = std::ranges::find_if(all, [&](int group) { return !IsOfPanels(group); }); other != all.end()) FocusGroup(*other);
}

void App::CloseGroup(int group) {
    const std::vector<size_t> tabs = TabsOf(group);
    if (tabs.empty()) return DropGroup(group), SettleGroups();
    for (size_t i = tabs.size(); i-- > 0;)
        if (!IsDirty(documents[tabs[i]])) CloseDocument(tabs[i]); // the person decides about the others in their tabs
}

void App::DropEmptyGroup(int group) {
    if (!IsInMain(group)) return TabsOf(group).empty() ? DropGroup(group) : void();
    const std::vector<int> all = GroupsOf(groups);
    if (TabsOf(group).empty() && std::ranges::any_of(all, [&](int each) { return each != group && !IsOfPanels(each); })) DropGroup(group);
}

void App::DropGroup(int group) {
    GroupNode& tree = TreeOf(group);
    const std::vector<int> all = GroupsOf(tree);
    const auto at = std::ranges::find(all, group);
    const bool isWindow = &tree != &groups && all.size() == 1; // it goes away with its last group
    if ((all.size() < 2 && !isWindow) || at == all.end()) return;
    const int beside = isWindow ? mainGroup : at == all.begin() ? all[1] : *(at - 1);
    if (isWindow) std::erase_if(windows, [&](const TabWindow& window) { return &window.groups == &tree; });
    else RemoveGroup(tree, group);
    ++groupsVersion;
    for (Document& document : documents)
        if (document.group == group) document.group = beside;
    if (activeGroup == group) activeGroup = beside, LeavePanels();
}

GroupNode* App::NodeOf(int group) { return FindGroup(TreeOf(group), group); }

GroupNode& App::TreeOf(int group) {
    const auto found = std::ranges::find_if(windows, [&](const TabWindow& window) { return FindGroup(window.groups, group) != nullptr; });
    return found == windows.end() ? groups : found->groups;
}

std::vector<int> App::AllGroups() const {
    std::vector<int> all = GroupsOf(groups);
    for (const TabWindow& window : windows) all.append_range(GroupsOf(window.groups));
    return all;
}

TabWindow* App::WindowOf(int number) {
    const auto found = std::ranges::find(windows, number, &TabWindow::number);
    return found == windows.end() ? nullptr : &*found;
}

void App::MoveTabToNewWindow(size_t index, std::optional<std::pair<float, float>> corner) {
    if (index >= documents.size()) return;
    const int from = documents[index].group;
    if (!IsInMain(from) && TreeOf(from).IsGroup() && TabsOf(from).size() == 1) return; // it has a window for itself already
    TabWindow window;
    for (const TabWindow& each : windows) window.number = std::max(window.number, each.number);
    ++window.number;
    window.groups.group = FreeGroup();
    if (corner) window.left = corner->first, window.top = corner->second;
    const int added = window.groups.group;
    windows.push_back(std::move(window));
    ++groupsVersion;
    MoveTab(index, added);
}

void App::CloseWindow(int number) {
    const TabWindow* window = WindowOf(number);
    if (!window) return;
    const std::vector<int> all = GroupsOf(window->groups);
    std::vector<std::string> names;
    for (const Document& document : documents)
        if (std::ranges::contains(all, document.group)) names.push_back(document.Name());
    for (const std::string& name : names) {
        const auto tab = std::ranges::find(documents, name, &Document::Name);
        if (tab == documents.end()) continue;
        const size_t index = static_cast<size_t>(tab - documents.begin());
        const Conversation* talk = tab->IsChat() ? chat.Find(name) : nullptr;
        const bool isBusy = talk && (talk->IsWorking() || talk->IsBlocked() || !talk->Questions().empty() || talk->Lines().Background().Working() > 0);
        if (isBusy || IsDirty(*tab)) MoveTab(index, mainGroup);
        else CloseDocument(index);
    }
    for (const int group : all) DropEmptyGroup(group);
    SettleGroups();
}

void App::SettleGroups() {
    const std::vector<int> all = AllGroups();
    if (!IsInMain(mainGroup)) mainGroup = GroupsOf(groups).front();
    if (!std::ranges::contains(all, activeGroup)) activeGroup = all.front();
    for (Document& document : documents)
        if (!std::ranges::contains(all, document.group)) document.group = activeGroup;
    for (const int group : all) {
        GroupNode& node = *NodeOf(group);
        const std::vector<size_t> tabs = TabsOf(group);
        if (!std::ranges::any_of(tabs, [&](size_t tab) { return documents[tab].Name() == node.active; })) node.active = tabs.empty() ? "" : documents[tabs.front()].Name();
    }
    for (TabWindow& window : windows)
        if (!FindGroup(window.groups, window.lastGroup)) window.lastGroup = GroupsOf(window.groups).front();
    const auto own = std::ranges::find_if(windows, [&](const TabWindow& window) { return FindGroup(window.groups, activeGroup) != nullptr; });
    (own == windows.end() ? mainGroup : own->lastGroup) = activeGroup;
    const std::string& active = NodeOf(activeGroup)->active;
    const auto found = std::ranges::find_if(documents, [&](const Document& document) { return document.group == activeGroup && document.Name() == active; });
    activeDocument = static_cast<size_t>(found - documents.begin());
}

// ─── Panels of mods ─────────────────────────────────────────────────────────

bool App::HasTab(std::string_view name) const { return std::ranges::contains(documents, name, &Document::Name); }

bool App::IsFront(std::string_view name) const {
    const auto found = std::ranges::find(documents, name, &Document::Name);
    const GroupNode* node = found == documents.end() ? nullptr : NodeOf(found->group);
    return node && node->active == name;
}

void App::AddPanel(const std::string& name, int group, size_t place, bool isFront) {
    Document document = *OwnDocument(*this, name);
    document.group = group;
    documents.insert(documents.begin() + static_cast<std::ptrdiff_t>(place), std::move(document));
    if (isFront) NodeOf(group)->active = name;
    SettleGroups();
}

void App::PlaceNewPanel(const std::string& name) {
    const std::vector<int> all = GroupsOf(groups);
    const auto putBehind = [&](int group) {
        const std::vector<size_t> tabs = TabsOf(group);
        AddPanel(name, group, tabs.empty() ? documents.size() : tabs.back() + 1, tabs.empty());
    };
    if (const auto panels = std::ranges::find_if(all, [&](int each) { return IsOfPanels(each); }); panels != all.end()) return putBehind(*panels);
    auto talk = std::ranges::find(documents, chat.TabName(chat.Active()), &Document::Name);
    if (talk == documents.end()) talk = std::ranges::find_if(documents, &Document::IsChat);
    const int wanted = talk == documents.end() ? activeGroup : talk->group, added = FreeGroup();
    const int beside = IsInMain(wanted) ? wanted : mainGroup;
    const float lowest = kNarrowestPanel * ImGui::GetStyle().FontScaleMain, width = std::max(groupsWidth * kPanelPart, lowest);
    GroupNode tree = groups;
    AddGroupAtRight(tree, beside, added, width / groupsWidth);
    const auto widthOf = [&](const GroupNode& in, int group) { return WidthOf(in, group) * groupsWidth + 1; }; // less than a pixel is nothing
    const bool hasRoom = widthOf(tree, added) >= lowest && std::ranges::all_of(all, [&](int each) { return widthOf(tree, each) >= std::min(kNarrowestWork, widthOf(groups, each)); });
    if (!hasRoom) return putBehind(beside);
    groups = std::move(tree);
    ++groupsVersion;
    AddPanel(name, added, documents.size(), true);
}

void App::PlacePanel(const std::string& name) {
    if (HasTab(name)) return;
    const auto known = panelPlaces.extract(name);
    if (!known || !known.mapped().group) return PlaceNewPanel(name);
    const PanelPlace& before = known.mapped();
    if (!NodeOf(before.group)) {
        const std::vector<int> around = GroupsOf(before.groups);
        const auto left = std::ranges::find_if(around, [&](int group) { return NodeOf(group) != nullptr; });
        if (!PutGroupBack(TreeOf(left == around.end() ? mainGroup : *left), before.groups, before.group)) return PlaceNewPanel(name);
        ++groupsVersion;
    }
    // Among the tabs that are still there: before the first one that came after it, or else after the last one that came before it.
    const std::vector<size_t> tabs = TabsOf(before.group);
    const auto orderOf = [&](std::string_view tab) { return std::ranges::find(before.tabs, tab) - before.tabs.begin(); };
    const auto own = orderOf(name), end = std::ssize(before.tabs);
    size_t place = tabs.empty() ? documents.size() : tabs.back() + 1;
    const auto next = std::ranges::find_if(tabs, [&](size_t tab) { return orderOf(documents[tab].Name()) > own && orderOf(documents[tab].Name()) < end; });
    const auto previous = std::ranges::find_last_if(tabs, [&](size_t tab) { return orderOf(documents[tab].Name()) < own; });
    if (next != tabs.end()) place = *next;
    else if (!previous.empty()) place = previous.front() + 1;
    // It does not cover what the person works with now.
    AddPanel(name, before.group, place, tabs.empty() || (before.wasFront && before.group != activeGroup));
}

void App::RemovePanel(const std::string& name, bool isClosed) {
    const auto found = std::ranges::find(documents, name, &Document::Name);
    if (found == documents.end()) return void(panelPlaces[name].isClosed = isClosed);
    PanelPlace place{TreeOf(found->group), found->group, {}, IsFront(name), isClosed};
    for (const size_t tab : TabsOf(found->group)) place.tabs.push_back(documents[tab].Name());
    TakeTab(static_cast<size_t>(found - documents.begin()));
    panelPlaces[name] = std::move(place);
}

void App::ShowPanel(const std::string& name) {
    PlacePanel(name);
    const auto found = std::ranges::find(documents, name, &Document::Name);
    NodeOf(found->group)->active = name;
    SettleGroups();
}

const Document* App::FileInFront() const {
    const Document* front = ActiveDocument();
    return front && (front->IsPanel() || front->IsPreview()) ? chat.WorkedOn(*this) : front;
}

std::string App::TitleOf(const Document& document) const {
    if (document.IsChat()) return chat.TabTitle(document.Name());
    if (document.path.empty() && document.file.starts_with(kPullDocument)) return pulls.TabTitle(document.file);
    if (document.IsPreview()) return "Preview " + document.file.substr(document.file.find_last_of("/:") + 1);
    return document.IsPanel() ? PanelTitle(document.Name()) : document.file;
}

void App::FileSaved(const std::string& path) {
    plugins.FileSaved(*this, path);
    mods.FileSaved(path);
    servers.FileSaved(path);
    ScanNow();
}

// ─── Messages ───────────────────────────────────────────────────────────────

void App::Log(LogLevel level, std::string source, std::string text, std::string file, int line) {
    constexpr const char* kLevels[] = {"info", "warning", "error"};
    WriteLog(kLevels[static_cast<int>(level)], source, text);
    log.push_back({ClockText(), level, std::move(source), std::move(text), std::move(file), line, m_messages++});
    const auto kept = static_cast<size_t>(GetSettings().Number("messages.kept"));
    if (log.size() > kept) log.erase(log.begin(), log.end() - static_cast<std::ptrdiff_t>(kept));
}

void App::Notify(LogLevel level, std::string source, std::string text, std::string file, int line) {
    toasts.push_back({level, text, GetSettings().Number("messages.seconds")});
    if (toasts.size() > kMaxToasts) toasts.erase(toasts.begin());
    Log(level, std::move(source), std::move(text), std::move(file), line);
}

} // namespace next

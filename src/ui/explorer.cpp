#include "app/app.h"
#include "app/entry.h"
#include "app/panels.h"
#include "code/editor_code.h"
#include "platform/files.h"
#include "platform/host.h"
#include "settings/workspace_file.h"
#include "ui/file_icons.h"
#include "ui/file_work.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <map>

namespace next {
namespace {

namespace fs = std::filesystem;

struct Entry {
    std::string name;
    std::string path;
    bool isFolder = false;
};

/// Seconds that a folder already read stays as it is.
constexpr double kReadAgain = 2;

/// The inside of one folder. Another thread reads it.
struct FolderInside {
    std::vector<Entry> entries;
    Later<std::vector<Entry>> reading;
    double nextRead = 0;
    int version = -1;
    bool isRead = false;
};

/// What the person is typing in the tree: the name of a new file or folder, or another name for one.
struct Naming {
    enum class Kind { File, Folder, Rename } kind = Kind::File;
    /// Folder of the new one.
    std::string folder;
    /// The one that gets another name.
    std::string path;
    std::string name;
    bool isNew = true;
};

struct Row {
    const Entry* entry = nullptr;
    int depth = 0;
    /// The row is the field where a name is typed.
    bool isField = false;
};

struct ExplorerState {
    std::map<std::string, FolderInside> folders;
    std::optional<Naming> naming;
    std::string selected;
    /// Document that was active when the tree last went to it.
    std::string followed;
    bool revealSelected = false;
    /// Waits for the person to confirm.
    std::string deleting;
    /// Folder that takes what is dragged now, for the words beside the mouse.
    std::optional<std::string> dropFolder;
    /// Frames in which the tree takes the keyboard back from a file that a click opened, so that Ctrl+C is for the file.
    int keepsKeys = 0;
};

/// Frames until a file that opens has asked for the keyboard.
constexpr int kKeepKeys = 4;

bool ComesFirst(const Entry& a, const Entry& b) {
    if (a.isFolder != b.isFolder) return a.isFolder;
    return std::ranges::lexicographical_compare(a.name, b.name, {}, [](unsigned char letter) { return std::tolower(letter); }, [](unsigned char letter) { return std::tolower(letter); });
}

std::vector<Entry> ReadFolder(const fs::path& folder, const std::string& path) {
    std::vector<Entry> entries;
    std::error_code problem;
    for (fs::directory_iterator item(folder, fs::directory_options::skip_permission_denied, problem), end; !problem && item != end; item.increment(problem)) {
        const std::string name = PathText(item->path().filename());
        std::string whole = path;
        if (!whole.empty()) whole += '/';
        whole += name;
        std::error_code unknown;
        if (name != ".git") entries.push_back({name, whole, item->is_directory(unknown)});
    }
    std::ranges::sort(entries, ComesFirst);
    return entries;
}

const std::vector<Entry>& Inside(const App& app, ExplorerState& state, const std::string& path) {
    FolderInside& inside = state.folders[path];
    if (std::optional<std::vector<Entry>> read = inside.reading.Take()) inside.entries = std::move(*read), inside.isRead = true;
    const double now = ImGui::GetTime();
    if (!inside.reading.IsWorking() && (now >= inside.nextRead || inside.version != app.FilesVersion())) {
        inside.nextRead = now + kReadAgain;
        inside.version = app.FilesVersion();
        inside.reading.Start([folder = app.Resolve(path), path] { return ReadFolder(folder, path); });
    }
    return inside.entries;
}

void AddRows(App& app, ExplorerState& state, const std::string& folder, int depth, std::vector<Row>& rows) {
    const std::vector<Entry>& entries = Inside(app, state, folder);
    if (state.naming && state.naming->kind != Naming::Kind::Rename && state.naming->folder == folder) rows.push_back({nullptr, depth, true});
    for (const Entry& entry : entries) {
        rows.push_back({&entry, depth, state.naming && state.naming->kind == Naming::Kind::Rename && state.naming->path == entry.path});
        if (entry.isFolder && app.openFolders.contains(entry.path)) AddRows(app, state, entry.path, depth + 1, rows);
    }
}

std::string FolderOf(const std::string& path) { return path.contains('/') ? path.substr(0, path.rfind('/')) : ""; }

/// Folder where a new file goes: the selected one, or the one of the selected file.
std::string TargetFolder(const App& app, const ExplorerState& state) {
    std::error_code problem;
    return state.selected.empty() || fs::is_directory(app.Resolve(state.selected), problem) ? state.selected : FolderOf(state.selected);
}

void BeginNaming(App& app, ExplorerState& state, Naming::Kind kind, const std::string& folder) {
    if (!folder.empty()) app.openFolders.insert(folder);
    state.naming = Naming{kind, folder, "", "", true};
}

/// Makes or renames what was typed.
void EndNaming(App& app, ExplorerState& state) {
    const Naming naming = *state.naming;
    state.naming.reset();
    const std::string path = naming.folder.empty() ? naming.name : naming.folder + "/" + naming.name;
    if (naming.name.empty() || path == naming.path) return;
    std::error_code problem;
    const fs::path file = app.Resolve(path);
    const bool isSameFile = !naming.path.empty() && fs::equivalent(app.Resolve(naming.path), file, problem); // only the case of the letters changes
    if (fs::exists(file, problem) && !isSameFile) return app.Notify(LogLevel::Error, "Explorer", path + " already exists");
    problem.clear();
    if (naming.kind == Naming::Kind::Folder) fs::create_directories(file, problem);
    if (naming.kind == Naming::Kind::Rename) fs::rename(app.Resolve(naming.path), file, problem);
    if (naming.kind == Naming::Kind::File) {
        fs::create_directories(file.parent_path(), problem);
        if (!problem && !std::ofstream(file, std::ios::binary)) problem = std::make_error_code(std::errc::permission_denied);
    }
    if (problem) return app.Notify(LogLevel::Error, "Explorer", path + " was not made: " + problem.message());
    if (naming.kind == Naming::Kind::Rename) MoveDocuments(app, naming.path, path), MoveOpenFolders(app, naming.path, path);
    app.ScanNow();
    state.selected = path;
    if (naming.kind == Naming::Kind::File) app.OpenText(path);
}

void DrawNameField(App& app, ExplorerState& state) {
    Naming& naming = *state.naming;
    if (naming.isNew) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(4), (Px(metric::kRow) - ImGui::GetFontSize()) * 0.5f));
    const bool isEntered = ImGui::InputText("##name", &naming.name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    ImGui::PopStyleVar();
    const bool isLeft = ImGui::IsItemDeactivated();
    naming.isNew = false;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) state.naming.reset();
    else if (isEntered || isLeft) EndNaming(app, state);
    if (!isEntered) return;
    for (const ImGuiKey key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter}) ImGui::SetKeyOwner(key, ImGui::GetID("##name"), ImGuiInputFlags_LockThisFrame); // a file that opens has the keyboard in this frame
}

/// The folder takes a file or a folder of the tree that is dropped on the last item. Ctrl makes a copy of it.
void TakeDrop(App& app, ExplorerState& state, const std::string& folder) {
    if (!ImGui::BeginDragDropTarget()) return;
    const ImGuiPayload* dragged = ImGui::AcceptDragDropPayload("path", ImGuiDragDropFlags_AcceptBeforeDelivery);
    if (dragged) state.dropFolder = folder;
    if (dragged && dragged->IsDelivery()) GetFileWork().Drop(app.Resolve(static_cast<const char*>(dragged->Data)), app.Resolve(folder), ImGui::GetIO().KeyCtrl);
    ImGui::EndDragDropTarget();
}

void DrawDragged(const App& app, const ExplorerState& state, const Entry& entry) {
    ImGui::TextUnformatted(entry.name.c_str());
    if (!state.dropFolder) return;
    Muted(((ImGui::GetIO().KeyCtrl ? "Copy to " : "Move to ") + (state.dropFolder->empty() ? app.ProjectName() : *state.dropFolder)).c_str());
}

/// The keys of the selected file, while the tree has the keyboard.
void TakeKeys(App& app, ExplorerState& state) {
    const std::filesystem::path file = app.Resolve(state.selected);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V)) GetFileWork().Paste(app.Resolve(TargetFolder(app, state)));
    if (state.selected.empty()) return;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) GetFileWork().ToClipboard({file}, false);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_X)) GetFileWork().ToClipboard({file}, true);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiMod_Shift | ImGuiKey_C)) ImGui::SetClipboardText(PathText(file).c_str());
    if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) state.naming = Naming{Naming::Kind::Rename, FolderOf(state.selected), state.selected, state.selected.substr(state.selected.rfind('/') + 1), true};
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) state.deleting = state.selected;
}

/// The tree shows what was copied or moved into it.
void ShowArrived(App& app, ExplorerState& state) {
    const std::optional<std::string> path = GetFileWork().TakeArrived();
    if (!path) return;
    state.selected = *path, state.revealSelected = true;
    for (size_t slash = path->find('/'); slash != std::string::npos; slash = path->find('/', slash + 1)) app.openFolders.insert(path->substr(0, slash));
}

/// A large copy tells how far it is, and can be stopped.
void DrawCopying() {
    const std::string name = GetFileWork().Copying();
    if (name.empty()) return;
    const std::string text = std::format("Copying {}... {} files", name, GetFileWork().CopiedFiles());
    ImGui::AlignTextToFramePadding();
    ClippedText(text.c_str(), ImGui::GetContentRegionAvail().x - Px(metric::kAction + metric::kGap), color::kMuted);
    ImGui::SameLine();
    AlignRight(Px(metric::kAction));
    if (IconButton("stop-copy", icon::kX, "Stop Copying")) GetFileWork().Stop();
}

/// The path must be a copy, because the list that it is from can be read anew here.
/// As in VS Code, a click shows the file and leaves the keyboard in the tree, and a double click goes on to write in it.
void OpenRow(App& app, ExplorerState& state, const std::string& path) {
    app.OpenText(path);
    const bool isDouble = ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] > 1;
    state.keepsKeys = isDouble ? 0 : kKeepKeys;
    if (CodeEditor* code = isDouble ? dynamic_cast<CodeEditor*>(app.ActiveEditor()) : nullptr) code->Focus();
}

void DrawRowMenu(App& app, ExplorerState& state, const Entry& entry) {
    if (!BeginContextMenu()) return;
    const std::string folder = entry.isFolder ? entry.path : FolderOf(entry.path);
    if (!entry.isFolder && MenuEntry("Open")) app.OpenText(std::string(entry.path));
    if (!entry.isFolder && IsWorkspaceFile(PathFrom(entry.path)) && MenuEntry("Open Project")) app.OpenWorkspace(app.Resolve(entry.path));
    if (MenuEntry("New File...")) BeginNaming(app, state, Naming::Kind::File, folder);
    if (MenuEntry("New Folder...")) BeginNaming(app, state, Naming::Kind::Folder, folder);
    ImGui::Separator();
    const std::filesystem::path file = app.Resolve(entry.path);
    if (MenuEntry("Cut", nullptr, "Ctrl+X")) GetFileWork().ToClipboard({file}, true);
    if (MenuEntry("Copy", nullptr, "Ctrl+C")) GetFileWork().ToClipboard({file}, false);
    if (MenuEntry("Paste", nullptr, "Ctrl+V")) GetFileWork().Paste(app.Resolve(folder));
    if (MenuEntry("Duplicate")) GetFileWork().Duplicate(file);
    ImGui::Separator();
    if (MenuEntry(kSystemWords.reveal)) app.host.OpenFolder(app.Resolve(folder));
    if (MenuEntry("Copy Path", nullptr, "Shift+Alt+C")) ImGui::SetClipboardText(PathText(file).c_str());
    if (MenuEntry("Copy Relative Path")) ImGui::SetClipboardText(entry.path.c_str());
    ImGui::Separator();
    if (MenuEntry("Rename...", nullptr, "F2")) state.naming = Naming{Naming::Kind::Rename, FolderOf(entry.path), entry.path, entry.name, true};
    if (MenuEntry("Delete", nullptr, "Delete")) state.deleting = entry.path;
    ImGui::EndPopup();
}

/// The colour of a mark of git, the same for a file and for a folder with that change inside.
ImU32 TintOf(char mark) { return mark == '?' || mark == 'A' ? color::kGreen : mark == 'U' ? color::kRed : mark == '!' ? color::kFaint : mark ? color::kGold : color::kText; }

void DrawRow(App& app, ExplorerState& state, const Row& row) {
    const float indent = Px(metric::kIndent) * static_cast<float>(row.depth), height = Px(metric::kRow);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    if (row.isField) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent + 2 * Px(metric::kTwistie) - Px(4));
        return DrawNameField(app, state);
    }
    const Entry& entry = *row.entry;
    ImGui::PushID(entry.path.c_str());
    const bool isPressed = ImGui::Selectable("##row", state.selected == entry.path, 0, {0, height});
    const float right = ImGui::GetItemRectMax().x;
    NameItem(entry.name);
    if (state.revealSelected && state.selected == entry.path) ImGui::SetScrollHereY(0.5f), state.revealSelected = false;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) state.selected = entry.path;
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) { // the box of the agent takes it
        ImGui::SetDragDropPayload("path", entry.path.c_str(), entry.path.size() + 1);
        DrawDragged(app, state, entry);
        ImGui::EndDragDropSource();
    }
    TakeDrop(app, state, entry.isFolder ? entry.path : FolderOf(entry.path));
    const bool isOpen = entry.isFolder && app.openFolders.contains(entry.path);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f;
    float x = from.x + indent;
    if (entry.isFolder) draw->AddText({x, y}, color::kMuted, isOpen ? icon::kChevronDown : icon::kChevronRight);
    x += Px(metric::kTwistie);
    const FileIcon image = entry.isFolder ? FileIcon{isOpen ? icon::kFolderOpen : icon::kFolder, color::kMuted} : IconOf(entry.name);
    draw->AddText({x, y}, image.tint, image.image);
    const char mark = app.git.MarkOf(app.Resolve(entry.path));
    draw->AddText({x + Px(metric::kTwistie), y}, GetFileWork().IsCut(app.Resolve(entry.path)) ? color::kFaint : TintOf(mark), entry.name.c_str());
    // A folder with changes inside has a dot at the end of its row, as in VS Code.
    if (entry.isFolder && mark && mark != '!') draw->AddCircleFilled({right - Px(metric::kMargin), from.y + height * 0.5f}, Px(3), TintOf(mark));
    if (isPressed) {
        state.selected = entry.path;
        if (!entry.isFolder) state.followed = entry.path, OpenRow(app, state, std::string(entry.path));
        else if (isOpen) app.openFolders.erase(entry.path);
        else app.openFolders.insert(entry.path);
    }
    DrawRowMenu(app, state, entry);
    ImGui::PopID();
}

/// The tree goes to the file that the person looks at.
void FollowDocument(App& app, ExplorerState& state) {
    const std::string path = app.HasDocument() ? app.ActiveDocument()->path : "";
    if (path.empty() || path == state.followed) return;
    state.followed = path;
    if (fs::path(PathFrom(path)).is_absolute()) return; // it is outside of the folder
    state.selected = path;
    state.revealSelected = true;
    for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1)) app.openFolders.insert(path.substr(0, slash));
}

void DrawDeletion(App& app, ExplorerState& state) {
    if (state.deleting.empty()) return;
    constexpr const char* kTitle = "Delete?";
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(480), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool isOver = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("%s goes to %s.", state.deleting.c_str(), kSystemWords.bin);
        ImGui::Spacing();
        if (TextButton(icon::kTrash2, kSystemWords.moveToBin, true)) {
            const std::string problem = app.host.MoveToBin(app.Resolve(state.deleting));
            if (!problem.empty()) app.Notify(LogLevel::Error, "Explorer", state.deleting + " was not deleted: " + problem);
            else MoveDocuments(app, state.deleting, ""), app.ScanNow();
            isOver = true;
        }
        ImGui::SameLine();
        isOver |= TextButton(icon::kX, "Cancel") || ImGui::Shortcut(ImGuiKey_Escape);
        if (isOver) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (isOver) state.deleting.clear();
}

} // namespace

void DrawExplorer(App& app) {
    static ExplorerState state;
    if (!app.HasFolder()) {
        ImGui::TextWrapped("You have not yet opened a folder.");
        ImGui::Spacing();
        if (TextButton(icon::kFolderOpen, "Open Folder", true, -1) && !app.pickedFolder.IsWorking()) app.host.PickFolder(app.pickedFolder);
        return;
    }
    const float width = ImGui::GetContentRegionAvail().x;
    PushText(GetFonts().bold, metric::kSmallText);
    ImGui::AlignTextToFramePadding();
    ClippedText(app.ProjectName().c_str(), width - 4 * Px(metric::kAction + metric::kGap), color::kText);
    ImGui::PopFont();
    ImGui::SameLine();
    AlignRight(4 * Px(metric::kAction) + 3 * Px(metric::kGap));
    if (IconButton("new-file", icon::kFilePlus, "New File...")) BeginNaming(app, state, Naming::Kind::File, TargetFolder(app, state));
    ImGui::SameLine();
    if (IconButton("new-folder", icon::kFolderPlus, "New Folder...")) BeginNaming(app, state, Naming::Kind::Folder, TargetFolder(app, state));
    ImGui::SameLine();
    if (IconButton("refresh", icon::kRefreshCw, "Refresh Explorer")) app.ScanNow();
    ImGui::SameLine();
    if (IconButton("collapse", icon::kChevronUp, "Collapse Folders in Explorer")) app.openFolders.clear();

    DrawCopying();
    FollowDocument(app, state);
    ShowArrived(app, state);
    if (!ImGui::GetDragDropPayload()) state.dropFolder.reset();
    ImGui::BeginChild("##tree");
    if (state.keepsKeys > 0) --state.keepsKeys, ImGui::SetWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    std::vector<Row> rows;
    AddRows(app, state, "", 0, rows);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()), Px(metric::kRow));
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].isField || (state.revealSelected && rows[i].entry && rows[i].entry->path == state.selected)) clipper.IncludeItemByIndex(static_cast<int>(i));
    // A row can change the lists that the others come from, so it is the last one of this frame then.
    const std::set<std::string> openBefore = app.openFolders;
    const int version = app.FilesVersion();
    bool isStale = false;
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            if (isStale) {
                ImGui::Dummy({1, Px(metric::kRow)});
                continue;
            }
            DrawRow(app, state, rows[static_cast<size_t>(i)]);
            isStale = version != app.FilesVersion() || openBefore != app.openFolders;
        }
    ImGui::PopStyleVar();
    // Below the last row is the open folder itself.
    const ImVec2 below = ImGui::GetCursorPos();
    if (const ImVec2 rest = ImGui::GetContentRegionAvail(); rest.y > 1) {
        ImGui::Dummy(rest);
        if (ImGui::IsItemClicked()) state.selected.clear();
        TakeDrop(app, state, "");
        if (BeginContextMenu("##folder")) {
            if (MenuEntry("New File...")) BeginNaming(app, state, Naming::Kind::File, "");
            if (MenuEntry("New Folder...")) BeginNaming(app, state, Naming::Kind::Folder, "");
            ImGui::Separator();
            if (MenuEntry("Paste", nullptr, "Ctrl+V")) GetFileWork().Paste(app.folder);
            ImGui::EndPopup();
        }
    }
    if (ImGui::IsWindowFocused() && !state.naming) TakeKeys(app, state);
    if (rows.empty()) ImGui::SetCursorPos(below);
    if (rows.empty() && state.folders[""].isRead) EmptyState(icon::kFolder, "This folder is empty", "New File makes the first one");
    ImGui::EndChild();
    DrawDeletion(app, state);
}

} // namespace next

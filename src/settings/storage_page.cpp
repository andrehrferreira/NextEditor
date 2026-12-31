#include "settings/storage_page.h"
#include "app/app.h"
#include "app/hands.h"
#include "app/panels.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/json_text.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <imgui.h>
#include <iterator>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr float kWidest = 900;
constexpr float kSize = 90;
/// Under this size a folder is behind "smaller ones", when there are more than some of them.
constexpr uint64_t kSmall = 1 << 20;
constexpr size_t kFewSmall = 3;
/// A file that is younger than this is said in the question.
constexpr int64_t kFresh = 24 * 60 * 60;
/// So that the second press of a double click does not answer.
constexpr double kMayAnswer = 0.4;
/// How long the end of the editor waits for a move that puts all back.
constexpr auto kLongestEnd = std::chrono::seconds(5);
constexpr const char* kOnlyPerson = "Only the person moves and cleans folders, and an agent uses the mouse or the keys of this window now";

constexpr const char* kKinds[] = {"folder", "moved", "interrupted", "old", "rest", "cache", "shared"};

constexpr std::pair<std::string_view, const char*> kWhat[] = {
    {".zig-cache", "Cache of Zig builds"}, {"zig-cache", "Cache of Zig builds"}, {"zig-out", "Results of Zig builds"}, {"node_modules", "Packages of Node.js"},
    {"__pycache__", "Compiled files of Python"}, {".pytest_cache", "Cache of tests in Python"}, {".mypy_cache", "Cache of a Python tool"}, {".ruff_cache", "Cache of a Python tool"},
    {".tox", "Test environments of Python"}, {"deriveddatacache", "Cache of Unreal Engine"}, {"intermediate", "Files between two builds of Unreal Engine"}, {".gradle", "Cache of Gradle"},
    {".cache", "Cache of tools"}, {".next", "Cache of web builds"}, {".nuxt", "Cache of web builds"}, {".turbo", "Cache of web builds"}, {".parcel-cache", "Cache of web builds"},
    {".svelte-kit", "Cache of web builds"}, {"tmp", "Temporary files"}, {"temp", "Temporary files"}, {".tmp", "Temporary files"}, {".temp", "Temporary files"},
    {"build", "Results of builds"}, {"out", "Results of builds"}, {"dist", "Results of builds"}, {"target", "Results of builds"}, {"obj", "Results of builds"},
    {"cmake-build-debug", "Results of builds"}, {"cmake-build-release", "Results of builds"},
};

std::string WhatIs(const StorageRow& row) {
    if (row.kind == StorageKind::Shared) return "Downloads and caches for all projects";
    if (row.kind == StorageKind::Cache) return row.name == "temp" ? "Temporary files of programs from the editor" : row.name == "python" ? "Compiled files of Python" : "Cache of programs from the editor";
    std::string leaf = PathText(row.place.filename());
    std::ranges::transform(leaf, leaf.begin(), [](char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32) : letter; });
    const auto known = std::ranges::find(kWhat, std::string_view(leaf), &std::pair<std::string_view, const char*>::first);
    return known == std::end(kWhat) ? "Named in More folders" : known->second;
}

std::string DiskOf(const fs::path& path) { return PathText(path.root_name()); }

/// Empty for a folder that is where everybody looks for it, in the project.
std::string WhereIs(const StorageRow& row) {
    const std::string disk = DiskOf(row.files);
    switch (row.kind) {
    case StorageKind::Folder: return "";
    case StorageKind::Moved: return "Moved to " + disk;
    case StorageKind::Interrupted: return "Put aside by a move";
    case StorageKind::Old: return "What a move left of the old folder";
    case StorageKind::Rest: return "Left by a move on " + disk + ", and the project does not use it";
    case StorageKind::Cache:
    case StorageKind::Shared: return "In the folder of the setting, on " + disk;
    }
    return "";
}

std::string AgeOf(int64_t time) {
    const int64_t minutes = std::max<int64_t>(0, (static_cast<int64_t>(std::time(nullptr)) - time) / 60);
    if (minutes < 60) return minutes < 1 ? "less than a minute" : std::format("{} min", minutes);
    if (minutes < 60 * 24) return std::format("{} h", minutes / 60);
    return minutes < 2 * 60 * 24 ? "1 day" : std::format("{} days", minutes / 60 / 24);
}

std::string FilesText(uint64_t files) { return files == 1 ? "1 file" : std::format("{} files", files); }

void Wrapped(const std::string& text, ImU32 tint, float size = metric::kText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

std::vector<std::string> NamesIn(std::string_view text) {
    std::vector<std::string> names;
    while (!text.empty()) {
        const size_t end = std::min(text.find(','), text.size());
        std::string_view name = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        while (name.starts_with(' ')) name.remove_prefix(1);
        while (name.ends_with(' ')) name.remove_suffix(1);
        if (!name.empty()) names.emplace_back(name);
    }
    return names;
}

/// The folders that the file of a project names, which is not open here. Nothing when it names none.
std::optional<std::string> NamedBy(const fs::path& project) {
    const Json all = Json::parse(ReadFile(project / ".nexteditor/settings.json"), nullptr, false);
    const auto named = all.is_object() ? all.find("storage.folders") : all.end();
    return all.is_object() && named != all.end() && named->is_string() ? std::optional(named->get<std::string>()) : std::nullopt;
}

const char* StepText(StorageStep step) {
    switch (step) {
    case StorageStep::Look: return "Counts what is inside";
    case StorageStep::Copy: return "Copies";
    case StorageStep::Compare: return "Compares the copy";
    case StorageStep::Aside:
    case StorageStep::Link: return "Makes the link";
    case StorageStep::Check: return "Compares once more";
    case StorageStep::Delete: return "Deletes";
    }
    return "";
}

bool IsSmall(const StorageRow& row) { return row.size.bytes < kSmall && row.size.problem.empty() && (row.kind == StorageKind::Folder || row.kind == StorageKind::Moved); }

} // namespace

/// Shared with the thread that counts, which can outlive the page.
struct StoragePage::Looking {
    std::atomic<bool> isStopped = false;
    std::mutex mutex;
    /// Each one that is counted is before those that are not, until all are.
    std::vector<StorageRow> rows;
    size_t counted = 0;
    bool isFound = false, isDone = false, isMissing = false, hasNews = false;
};

StoragePage::~StoragePage() {
    if (m_looking) m_looking->isStopped = true;
    if (!m_doing.IsWorking()) return;
    m_work->copy.isStopped = true;
    const auto end = std::chrono::steady_clock::now() + kLongestEnd;
    while (!m_doing.Take() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

const char* StoragePage::NameOf(Deed deed) { return deed == Deed::Move ? "Move" : deed == Deed::Clean ? "Clean" : "Put Back"; }

// ─── Work ───────────────────────────────────────────────────────────────────

void StoragePage::KeepScope(App& app) {
    StorageScope scope{m_project, PathFrom(GetSettings().Text("storage.temp-folder")), PathFrom(GetSettings().Text("storage.build-folder")), {}};
    // The file of another project is read on the thread that counts.
    const Setting* named = GetSettings().Find("storage.folders");
    scope.more = NamesIn(m_project == app.folder ? GetSettings().Text("storage.folders") : std::get<std::string>(GetSettings().ValueIn(SettingLayer::Editor, *named)));
    if (m_looking && scope == m_scope) return;
    const bool isSameProject = m_looking && scope.project == m_scope.project;
    m_scope = std::move(scope);
    std::vector<StorageRow> known;
    if (isSameProject) known.assign(m_rows.begin(), m_rows.begin() + static_cast<std::ptrdiff_t>(Counted()));
    else m_rows.clear(), m_last.reset();
    Look(app, std::move(known));
}

void StoragePage::Look(const App& app, std::vector<StorageRow> known) {
    if (m_looking) m_looking->isStopped = true;
    m_looking = std::make_shared<Looking>();
    m_isDone = m_isFound = m_isMissing = false, m_counted = 0;
    std::thread([looking = m_looking, scope = m_scope, isOther = m_project != app.folder, known = std::move(known)]() mutable {
        if (const std::optional<std::string> named = isOther ? NamedBy(scope.project) : std::nullopt) scope.more = NamesIn(*named);
        std::error_code missing;
        const bool isMissing = !fs::is_directory(scope.project, missing);
        std::vector<StorageRow> rows = FindStorage(scope, looking->isStopped);
        const size_t count = rows.size();
        {
            const std::scoped_lock lock(looking->mutex);
            looking->rows = rows, looking->isMissing = isMissing, looking->isFound = looking->hasNews = true;
        }
        for (size_t i = 0; i < count && !looking->isStopped; ++i) {
            const auto before = std::ranges::find_if(known, [&](const StorageRow& each) { return each.kind == rows[i].kind && each.name == rows[i].name && each.files == rows[i].files; });
            if (before != known.end()) rows[i].size = before->size, JudgeStorage(scope, rows[i]);
            else LookAtStorage(scope, rows[i], looking->isStopped);
            const std::scoped_lock lock(looking->mutex);
            looking->rows[i] = rows[i], looking->counted = i + 1, looking->hasNews = true;
        }
        std::ranges::stable_sort(rows, [](const StorageRow& one, const StorageRow& other) {
            const bool isFirst = one.kind == StorageKind::Interrupted, isOtherFirst = other.kind == StorageKind::Interrupted;
            return isFirst != isOtherFirst ? isFirst : one.size.bytes > other.size.bytes;
        });
        const std::scoped_lock lock(looking->mutex);
        looking->rows = std::move(rows), looking->isDone = looking->hasNews = true;
    }).detach();
}

void StoragePage::Do(const Question& question) {
    if (IsAgentInput() || isDriven || m_doing.IsWorking()) return;
    m_deed = question;
    m_last.reset();
    m_work = std::make_shared<StorageWork>();
    m_doing.Start([deed = question.deed, row = question.row, scope = question.scope, work = m_work] {
        return deed == Deed::Move ? MoveStorage(scope, row, *work) : deed == Deed::Clean ? CleanStorage(scope, row, *work) : PutStorageBack(scope, row);
    });
}

void StoragePage::Finish(App& app, const StorageResult& result) {
    const StorageRow& row = m_deed->row;
    const uint64_t deleted = m_work->deleted;
    const std::string freed = deleted ? std::format("{} are free again on {}", StorageText(deleted), DiskOf(row.files)) : "";
    std::string text;
    if (m_deed->deed == Deed::Move) text = result.isDone ? std::format("{} is moved to {}", row.name, PathText(row.target)) : std::format("{} was not moved", row.name);
    else if (m_deed->deed == Deed::Clean) text = result.isDone ? std::format("{} is clean", row.name) : deleted ? std::format("{} is only clean in part", row.name) : std::format("{} was not cleaned", row.name);
    else text = result.isDone ? std::format("{} is in its place again", row.name) : std::format("{} was not put back", row.name);
    if (!result.problem.empty()) text += ": " + result.problem;
    if (!freed.empty()) text += ". " + freed;
    m_last = Done{text, result.isDone && result.problem.empty()};
    const LogLevel level = m_last->isGood ? LogLevel::Info : LogLevel::Warning;
    if (ImGui::GetTime() - m_drawnAt > 1) app.Notify(level, "Storage", text); // nobody sees the page
    else app.Log(level, "Storage", text);

    // The sizes of the others stay, but what may be done with them can be another thing now.
    std::vector<StorageRow> known(m_rows.begin(), m_rows.begin() + static_cast<std::ptrdiff_t>(Counted()));
    std::erase_if(known, [&](const StorageRow& each) { return each.name == row.name; });
    Look(app, std::move(known));
}

void StoragePage::Update(App& app) {
    if (!m_looking) return;
    if (const std::optional<StorageResult> result = m_doing.Take()) Finish(app, *result);
    {
        const std::scoped_lock lock(m_looking->mutex);
        if (std::exchange(m_looking->hasNews, false)) {
            m_rows = m_looking->rows, m_counted = m_looking->counted, m_isFound = m_looking->isFound, m_isMissing = m_looking->isMissing;
            if (m_looking->isDone && !m_isDone) m_isDone = true, m_countedAt = std::time(nullptr);
        }
    }
    if (!m_isDone || m_doing.IsWorking()) app.host.WakeIn(0.1);
}

// ─── The page ───────────────────────────────────────────────────────────────

void StoragePage::Draw(App& app) {
    m_drawnAt = ImGui::GetTime();
    if (m_project.empty()) m_project = app.HasFolder() || app.recent.empty() ? app.folder : app.recent.front();
    ImGui::BeginChild("Folders", {std::min(ImGui::GetContentRegionAvail().x, Px(kWidest)), 0}, ImGuiChildFlags_AutoResizeY);
    PushText(GetFonts().bold, metric::kHeading);
    ImGui::TextUnformatted("Folders of a project");
    ImGui::PopFont();
    Wrapped("Caches, builds and temporary files, which programs can make again. Nothing is moved or deleted before you say yes.", color::kMuted);
    ImGui::Spacing();
    if (m_project.empty()) {
        Wrapped("Open a project to see its folders.", color::kFaint);
    } else {
        DrawProject(app);
        KeepScope(app);
        DrawWork();
        DrawRows();
    }
    ImGui::EndChild();
}

void StoragePage::DrawProject(App& app) {
    const auto nameOf = [](const fs::path& folder) { return PathText(folder.has_filename() ? folder.filename() : folder); };
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Project");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(Px(220));
    if (BeginSelect("##project", nameOf(m_project).c_str())) {
        std::vector<fs::path> folders = app.recent;
        if (app.HasFolder() && !std::ranges::contains(folders, app.folder)) folders.insert(folders.begin(), app.folder);
        for (const fs::path& folder : folders) {
            const std::string path = PathText(folder);
            if (ImGui::Selectable((nameOf(folder) + "##" + path).c_str(), folder == m_project)) m_project = folder;
            Tooltip(path.c_str());
        }
        ImGui::EndCombo();
    }
    NameItem("##project"); // a list of choices has no name by itself
    ImGui::SameLine(0, Px(metric::kGap));
    if (IconButton("count", icon::kRefreshCw, "Count again", false, m_isDone && !m_doing.IsWorking())) Look(app, {});
    ImGui::SameLine(0, Px(metric::kMargin));
    ImGui::AlignTextToFramePadding();
    if (m_isDone) {
        uint64_t all = 0;
        for (const StorageRow& row : m_rows) all += row.size.bytes;
        ClippedText(std::format("{} in {}, counted {} ago", StorageText(all), m_rows.size() == 1 ? "1 folder" : std::format("{} folders", m_rows.size()), AgeOf(m_countedAt)).c_str(), ImGui::GetContentRegionAvail().x, color::kMuted);
    } else {
        const std::string now = m_isFound && m_counted < m_rows.size() ? std::format("Counts {} of {}: {}", m_counted + 1, m_rows.size(), m_rows[m_counted].name) : "Looks for the folders";
        ClippedText(std::format("{}  {}", icon::kLoaderCircle, now).c_str(), ImGui::GetContentRegionAvail().x, color::kMuted);
    }
    Wrapped(PathText(m_project), color::kFaint, metric::kSmallText);
    ImGui::Spacing();
}

/// What goes on now with its Stop, or how the last one ended.
void StoragePage::DrawWork() {
    if (m_doing.IsWorking()) {
        const StorageStep step = m_work->step;
        const uint64_t all = m_deed->row.size.bytes, done = step == StorageStep::Copy ? m_work->copy.bytes.load() : m_work->deleted.load();
        const bool isStopped = m_work->copy.isStopped, isCounted = (step == StorageStep::Copy || step == StorageStep::Delete) && all > 0 && !isStopped;
        const char* const doing = isStopped ? "Stops, and leaves nothing half done" : m_deed->deed == Deed::PutBack ? "Puts it in its place again" : StepText(step);
        ImGui::BeginGroup();
        Wrapped(std::format("{} {}", NameOf(m_deed->deed), m_deed->row.name), color::kText);
        Wrapped(isCounted ? std::format("{}: {} of {}", doing, StorageText(done), StorageText(all)) : doing, color::kMuted, metric::kSmallText);
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x - Px(90), part = isCounted ? std::min(1.0f, static_cast<float>(static_cast<double>(done) / static_cast<double>(all))) : 0;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled({start.x, start.y + Px(9)}, {start.x + width, start.y + Px(17)}, color::kLine, Px(3));
        if (part > 0) draw->AddRectFilled({start.x, start.y + Px(9)}, {start.x + std::max(width * part, Px(3)), start.y + Px(17)}, color::kBlue, Px(3));
        ImGui::Dummy({width, Px(metric::kField)});
        ImGui::SameLine();
        ImGui::BeginDisabled(isStopped || m_deed->deed == Deed::PutBack);
        if (TextButton(icon::kCircleStop, "Stop")) m_work->copy.isStopped = true;
        ImGui::EndDisabled();
        ImGui::EndGroup();
        ImGui::Spacing();
    } else if (m_last) {
        Wrapped(std::format("{}  {}", m_last->isGood ? icon::kCircleCheck : icon::kCircleAlert, m_last->text), m_last->isGood ? color::kGreen : color::kGold);
        ImGui::Spacing();
    }
}

void StoragePage::DrawRows() {
    if (m_isDone && m_isMissing) return Wrapped("This folder is not there now. Its disk may be off.", color::kGold);
    if (m_isDone && m_rows.empty()) return Wrapped("No caches, builds or temporary folders were found here. More folders can be named in the setting above.", color::kFaint);
    if (m_scope.temporary.empty() && m_scope.builds.empty()) Wrapped("To move a folder, first choose above where temporary files and caches go. Clean works without it.", color::kMuted, metric::kSmallText);
    const auto small = std::ranges::count_if(m_rows, IsSmall);
    const bool hides = m_isDone && std::cmp_greater(small, kFewSmall);
    if (ImGui::BeginTable("##folders", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, Px(kSize));
        // With its width from the start: one that grows to its buttons shows them a frame late, and a click in that frame finds none.
        ImGui::TableSetupColumn("Buttons", ImGuiTableColumnFlags_WidthFixed, 2 * Px(kSize) - ImGui::GetStyle().ItemSpacing.x);
        for (size_t i = 0; i < m_rows.size(); ++i)
            if (!hides || m_showsSmall || !IsSmall(m_rows[i])) DrawRow(m_rows[i], i < Counted());
        ImGui::EndTable();
    }
    if (!hides) return;
    uint64_t bytes = 0;
    for (const StorageRow& row : m_rows) bytes += IsSmall(row) ? row.size.bytes : 0;
    if (TextButton(m_showsSmall ? icon::kChevronDown : icon::kChevronRight, std::format("{} smaller ones, {}", small, StorageText(bytes)).c_str())) m_showsSmall = !m_showsSmall;
    NameItem("Smaller ones");
}

void StoragePage::DrawRow(const StorageRow& row, bool isCounted) {
    ImGui::PushID(static_cast<int>(row.kind));
    ImGui::PushID(row.name.c_str());
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    Wrapped(row.name, color::kText);
    Tooltip(PathText(row.files).c_str());
    std::string detail = WhatIs(row);
    if (const std::string where = WhereIs(row); !where.empty()) detail += ". " + where;
    if (isCounted && row.size.newest) detail += std::format(". Last change {} ago", AgeOf(row.size.newest));
    Wrapped(detail, color::kMuted, metric::kSmallText);
    if (isCounted) {
        const bool isBack = row.kind == StorageKind::Interrupted;
        // Without a folder in the settings the page says it once, and not in each row.
        const std::string why = isBack ? (row.noBack.empty() ? "A move was interrupted, and programs do not find this folder until you put it back" : row.noBack) : !row.noClean.empty() ? row.noClean : row.kind == StorageKind::Folder && !row.target.empty() && !row.noMove.empty() ? "Not to move: " + row.noMove : "";
        if (!why.empty()) Wrapped(why, color::kGold, metric::kSmallText);
    }

    ImGui::TableNextColumn();
    const std::string size = isCounted ? StorageText(row.size.bytes) : "...";
    AlignRight(ImGui::CalcTextSize(size.c_str()).x);
    Tinted(size.c_str(), isCounted ? color::kText : color::kFaint);
    if (isCounted) Tooltip(FilesText(row.size.files).c_str());

    ImGui::TableNextColumn();
    if (isCounted && row.kind == StorageKind::Interrupted) {
        DrawButton(Deed::PutBack, row, row.noBack);
    } else if (isCounted) {
        // Only a folder in the project can go somewhere else.
        if (row.kind == StorageKind::Folder) DrawButton(Deed::Move, row, row.noMove);
        else ImGui::Dummy({Px(kSize) - ImGui::GetStyle().ItemSpacing.x, 0});
        ImGui::SameLine();
        DrawButton(Deed::Clean, row, row.noClean);
    }
    ImGui::PopID();
    ImGui::PopID();
}

void StoragePage::DrawButton(Deed deed, const StorageRow& row, const std::string& reason) {
    const bool isEmpty = deed == Deed::Clean && !row.size.files && !row.size.links && row.kind != StorageKind::Old && row.kind != StorageKind::Rest;
    const std::string why = !reason.empty() ? reason : isEmpty ? "It was empty when it was counted" : m_doing.IsWorking() ? "Wait for what goes on now, or stop it" : IsAgentInput() || isDriven ? kOnlyPerson : "";
    ImGui::BeginDisabled(!why.empty());
    if (TextButton(deed == Deed::Move ? icon::kArrowRight : deed == Deed::Clean ? icon::kTrash2 : icon::kUndo2, NameOf(deed), false, Px(kSize) - ImGui::GetStyle().ItemSpacing.x)) Ask(deed, row);
    ImGui::EndDisabled();
    NameItem(std::format("{} {}", NameOf(deed), row.name)); // before the tooltip, whose text is an item too
    if (!why.empty()) Tooltip(why.c_str());
}

// ─── The question ───────────────────────────────────────────────────────────

void StoragePage::Ask(Deed deed, const StorageRow& row) { m_question = Question{deed, row, m_scope, ImGui::GetTime()}; }

void StoragePage::DrawQuestion(App& app) {
    if (!m_question) return;
    const StorageRow& row = m_question->row;
    const Deed deed = m_question->deed;
    const std::string title = std::string(deed == Deed::Move ? "Move this folder?" : deed == Deed::Clean ? "Clean this folder?" : "Put this folder back?") + kStorageQuestion;
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    ImGui::SetNextWindowPos(FrontViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(560), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool goes = false, stays = false;
    if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        const std::string size = std::format("{} in {}", StorageText(row.size.bytes), FilesText(row.size.files)), from = DiskOf(row.files);
        Wrapped(PathText(row.files), color::kText);
        if (deed == Deed::Move) {
            Wrapped("to  " + PathText(row.target), color::kText);
            ImGui::Spacing();
            Wrapped("The files are copied, the copy is compared, and only then are they deleted here. A link stays in this place, so programs find them as before.", color::kMuted);
            ImGui::Spacing();
            const std::string to = DiskOf(row.target);
            Wrapped(from == to ? std::format("{}. Both places are on {}, so this frees no space", size, to) : std::format("{} will be free on {}, and in use on {}", size, from, to), from == to ? color::kGold : color::kText);
        } else if (deed == Deed::Clean) {
            ImGui::Spacing();
            const bool goesToo = row.kind == StorageKind::Old || row.kind == StorageKind::Rest;
            Wrapped(std::format("All that is inside is deleted, and does not go to the Recycle Bin. {}", goesToo ? "The folder goes too." : "The folder stays, empty."), color::kMuted);
            if (row.kind == StorageKind::Shared) Wrapped("All projects use it, so the next build of each one downloads its packages again.", color::kMuted);
            ImGui::Spacing();
            Wrapped(std::format("{} will be free on {}", size, from), color::kText);
            if (row.size.newest && std::time(nullptr) - row.size.newest < kFresh) Wrapped(std::format("Something in it changed {} ago, so a program or a person may still need it.", AgeOf(row.size.newest)), color::kGold);
        } else {
            Wrapped("to  " + PathText(row.place), color::kText);
            ImGui::Spacing();
            Wrapped("A move was interrupted before its end. The folder gets its name again, and nothing is copied or deleted.", color::kMuted);
        }
        ImGui::Spacing();
        const bool isNew = ImGui::GetTime() - m_question->shownAt < kMayAnswer;
        if (isNew) app.host.Wake(); // so that the button comes on by itself
        ImGui::BeginDisabled(isNew || IsAgentInput() || isDriven);
        goes = TextButton(deed == Deed::Move ? icon::kArrowRight : deed == Deed::Clean ? icon::kTrash2 : icon::kUndo2, NameOf(deed));
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        stays = TextButton(icon::kX, "Cancel", true);
        for (const ImGuiKey key : {ImGuiKey_Escape, ImGuiKey_Enter, ImGuiKey_KeypadEnter}) stays |= ImGui::Shortcut(key);
        goes &= !stays; // Enter deletes nothing, wherever the keyboard is
        if (goes || stays) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (!goes && !stays) return;
    const Question question = *std::exchange(m_question, {});
    if (goes) Do(question);
}

std::string StoragePage::State() const {
    if (!m_looking) return "";
    Json rows = Json::array();
    for (size_t i = 0; i < m_rows.size(); ++i) {
        const StorageRow& row = m_rows[i];
        rows.push_back({{"kind", kKinds[static_cast<size_t>(row.kind)]}, {"name", row.name}, {"counted", i < Counted()}, {"bytes", row.size.bytes}, {"noMove", row.noMove}, {"noClean", row.noClean}, {"noBack", row.noBack}});
    }
    const auto nameOf = [](const std::optional<Question>& question) { return question ? std::format("{} {}", NameOf(question->deed), question->row.name) : ""; };
    const bool mayAnswer = m_question && ImGui::GetTime() - m_question->shownAt >= kMayAnswer;
    return std::format("\"storageProject\":{},\"storageDone\":{},\"storageRows\":{},\"storageAsks\":{},\"storageMayAnswer\":{},\"storageWorks\":{},\"storageStep\":{},\"storageLast\":{}", Quoted(PathText(m_project)), m_isDone,
                       rows.dump(), Quoted(nameOf(m_question)), mayAnswer, Quoted(m_doing.IsWorking() ? nameOf(m_deed) : ""), Quoted(m_doing.IsWorking() ? StepText(m_work->step) : ""), Quoted(m_last ? m_last->text : ""));
}

} // namespace next

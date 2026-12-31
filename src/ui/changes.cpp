#include "app/app.h"
#include "app/commands.h"
#include "app/entry.h"
#include "app/panels.h"
#include "git/editor_diff.h"
#include "platform/files.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/file_icons.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_stdlib.h>
#include <map>

namespace next {
namespace {

struct ChangesState {
    std::string message;
    /// Files whose changes the person wants to lose, until they confirm.
    std::vector<GitChange> discarding;
    /// A commit was asked for, and the message stays until it is known that it worked.
    bool isCommitting = false;
    std::string newBranch;
    Later<std::vector<std::string>> loadingBranches;
    std::vector<std::string> branches;
    Later<std::vector<GitCommit>> loadingHistory;
    std::vector<GitCommit> history;
    /// What the history was read of. Another one means that it is old.
    struct HistoryOf {
        bool operator==(const HistoryOf&) const = default;
        std::filesystem::path root;
        std::string branch, commit;
        int ahead = 0, behind = 0, ended = 0;
    };
    HistoryOf historyOf;
    std::string expandedCommit;
    std::string loadingCommitHash;
    Later<std::vector<GitChange>> loadingCommitFiles;
    std::map<std::string, std::vector<GitChange>, std::less<>> commitFilesCache;
};

const char* NameOf(char status) {
    switch (status) {
    case 'A': return "Added";
    case 'D': return "Deleted";
    case 'R': return "Renamed";
    case 'C': return "Copied";
    case 'U': return "Conflict";
    case '?': return "Untracked";
    default: return "Modified";
    }
}

ImU32 TintOf(char status) { return status == 'A' || status == '?' || status == 'C' ? color::kGreen : status == 'D' || status == 'U' ? color::kRed : color::kGold; }

/// Path of a change as the documents know it: git counts from the root of the repository, which can be above the folder.
std::string DocumentPath(const App& app, const GitChange& change) { return app.Relative(app.git.State().root / PathFrom(change.path)); }

/// The box of the message. It is a window of its own, which covers what is drawn under it, so its color is drawn here and the
/// hint goes between the two.
void DrawMessage(std::string& message, const std::string& branch) {
    const ImVec2 from = ImGui::GetCursorScreenPos(), size(ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight() * 3 + Px(12)), padding = ImGui::GetStyle().FramePadding;
    const ImVec2 to(from.x + size.x, from.y + size.y);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, to, color::kField, ImGui::GetStyle().FrameRounding);
    if (message.empty()) {
        draw->PushClipRect(from, {to.x - padding.x, to.y}, true);
        draw->AddText({from.x + padding.x, from.y + padding.y}, color::kFaint, std::format("Message (commit on \"{}\")", branch).c_str());
        draw->PopClipRect();
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS);
    ImGui::InputTextMultiline("##message", &message, size, ImGuiInputTextFlags_WordWrap);
    ImGui::PopStyleColor();
}

/// Returns what the person did with the row, after it is drawn.
void DrawRow(App& app, ChangesState& state, const GitChange& change) {
    ImGui::PushID((change.path + (change.isStaged ? "#staged" : "")).c_str());
    const float height = Px(metric::kRow), width = ImGui::GetContentRegionAvail().x, action = Px(metric::kAction);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemAllowOverlap();
    const bool isPressed = ImGui::Selectable("##change", false, 0, {0, height});
    const std::string name = change.path.substr(change.path.rfind('/') + 1);
    NameItem(name);
    const bool isHovered = ImGui::IsMouseHoveringRect(from, {from.x + width, from.y + height}) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem); // a button that is held down stays
    Tooltip(std::format("{}{} - {}", change.from.empty() ? "" : change.from + " -> ", change.path, NameOf(change.status)).c_str());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f, end = from.x + width - (isHovered ? 3 * action + Px(24) : Px(24));
    const FileIcon image = IconOf(name);
    draw->PushClipRect(from, {end, from.y + height}, true);
    draw->AddText({from.x + Px(metric::kMargin), y}, image.tint, image.image);
    const float x = from.x + Px(metric::kMargin + metric::kTwistie);
    draw->AddText({x, y}, change.status == 'D' ? color::kFaint : color::kText, name.c_str());
    if (change.path.size() > name.size()) draw->AddText({x + ImGui::CalcTextSize(name.c_str()).x + Px(metric::kMargin), y}, color::kFaint, change.path.substr(0, change.path.size() - name.size() - 1).c_str());
    draw->PopClipRect();
    const char letter[] = {change.status == '?' ? 'U' : change.status == 'U' ? '!' : change.status, 0};
    draw->AddText({from.x + width - Px(16), y}, TintOf(change.status), letter);
    bool isHandled = false;
    if (isHovered) {
        const ImVec2 after = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({end, from.y + (height - action) * 0.5f});
        if (change.status != 'D' && IconButton("open", icon::kFileCode, "Open File")) app.OpenText(DocumentPath(app, change)), isHandled = true;
        ImGui::SetCursorScreenPos({end + action, from.y + (height - action) * 0.5f});
        if (!change.isStaged && IconButton("discard", icon::kUndo2, "Discard Changes")) state.discarding = {change}, isHandled = true;
        ImGui::SetCursorScreenPos({end + 2 * action, from.y + (height - action) * 0.5f});
        if (IconButton("stage", change.isStaged ? icon::kMinus : icon::kPlus, change.isStaged ? "Unstage Changes" : "Stage Changes")) {
            if (change.isStaged) app.git.Unstage({change.path});
            else app.git.Stage({change.path});
            isHandled = true;
        }
        ImGui::SetCursorScreenPos(after);
        ImGui::Dummy({0, 0});
    }
    if (isPressed && !isHandled) {
        const std::string docPath = DocumentPath(app, change);
        app.OpenDocument(std::string(kDiffDocument) + (change.isStaged ? std::string(kDiffStagedPrefix) : "") + docPath);
    }
    ImGui::PopID();
}

void DrawGroup(App& app, ChangesState& state, const char* title, const std::vector<GitChange>& changes, bool isStaged) {
    std::vector<GitChange> group;
    std::ranges::copy_if(changes, std::back_inserter(group), [&](const GitChange& change) { return change.isStaged == isStaged; });
    if (group.empty()) return;
    std::vector<std::string> paths;
    for (const GitChange& change : group) paths.push_back(change.path);
    ImGui::PushID(title);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const bool isOpen = Section(std::format("{} ({})###group", title, group.size()).c_str());
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({from.x + width - 2 * Px(metric::kAction), from.y});
    if (!isStaged && IconButton("discard-all", icon::kUndo2, "Discard All Changes")) state.discarding = group;
    ImGui::SetCursorScreenPos({from.x + width - Px(metric::kAction), from.y});
    if (IconButton("all", isStaged ? icon::kMinus : icon::kPlus, isStaged ? "Unstage All Changes" : "Stage All Changes")) {
        if (isStaged) app.git.Unstage(paths);
        else app.git.Stage(paths);
    }
    ImGui::SetCursorScreenPos(after);
    ImGui::Dummy({0, 0});
    if (isOpen) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(group.size()), Px(metric::kRow));
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) DrawRow(app, state, group[static_cast<size_t>(i)]);
    }
    ImGui::PopID();
}

// ─── The push ───────────────────────────────────────────────────────────────

/// One repository of the push: what it has to send, and why it was not sent.
void DrawRepository(const Repository& repository, const PushStep* step) {
    const bool isDone = step && step->outcome == PushOutcome::Sent, isActive = step && step->outcome == PushOutcome::Sending;
    const bool isWrong = !repository.problem.empty() || (step && (step->outcome == PushOutcome::Failed || step->outcome == PushOutcome::Held));
    const char* image = isWrong ? icon::kCircleX : isDone ? icon::kCheck : isActive ? icon::kLoaderCircle : repository.depth ? icon::kPackage : icon::kGitBranch;
    const ImU32 tint = isWrong ? color::kRed : isDone ? color::kGreen : isActive ? color::kBlue : color::kMuted;
    const int count = isDone ? step->repository.unsent : repository.unsent;
    const std::string commits = count ? Counted(static_cast<size_t>(count), "commit") + (isDone ? " sent" : "") : "";
    const float height = Px(metric::kRow), width = ImGui::GetContentRegionAvail().x, right = commits.empty() ? 0 : ImGui::CalcTextSize(commits.c_str()).x + Px(metric::kMargin);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f, x = from.x + Px(metric::kMargin + metric::kTwistie);
    ImGui::Dummy({width, height});
    NameItem(repository.name + (commits.empty() ? "" : ": " + commits));
    std::string detail = repository.target.empty() ? repository.name : repository.name + " to " + repository.Destination();
    for (const std::string& file : repository.uncommitted) detail += "\nnot committed: " + file;
    Tooltip(detail.c_str());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText({from.x + Px(metric::kMargin), y}, tint, image);
    draw->PushClipRect(from, {from.x + width - right - Px(metric::kMargin), from.y + height}, true);
    draw->AddText({x, y}, color::kText, repository.name.c_str());
    if (!repository.target.empty()) draw->AddText({x + ImGui::CalcTextSize(repository.name.c_str()).x + Px(metric::kMargin), y}, color::kFaint, repository.Destination().c_str());
    draw->PopClipRect();
    if (right > 0) draw->AddText({from.x + width - right, y}, color::kText, commits.c_str());

    const auto under = [&](const std::string& text, ImU32 textTint) {
        ImGui::SetCursorScreenPos({x, ImGui::GetCursorScreenPos().y});
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - (x - from.x) - Px(metric::kMargin));
        ImGui::PushStyleColor(ImGuiCol_Text, textTint);
        ImGui::TextUnformatted(text.c_str());
        NameItem(text);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    };
    if (isWrong) under(step && !step->text.empty() ? step->text : repository.problem, color::kRed);
    if (repository.uncommittedCount && repository.depth) under(Counted(repository.uncommittedCount, "change") + " not committed", color::kFaint); // those of the main one are in the lists under this
}

/// What a push of everything would send, repository by repository, and the button for it.
void DrawPush(App& app) {
    const bool isRunning = app.push.IsRunning();
    const PushReport& report = app.push.Report();
    const std::vector<PushStep>& steps = report.steps;
    std::vector<Repository> shown = app.push.Repositories();
    if (isRunning && !steps.empty()) {
        shown.clear();
        for (const PushStep& step : steps) shown.push_back(step.repository);
    }
    // After a push that did not send everything, those that went stay beside those that did not, until the rest went too.
    const bool isPartial = report.isOver && !report.isRehearsal && !report.IsGood() && std::ranges::any_of(shown, [](const Repository& each) { return each.unsent || !each.problem.empty(); });
    const auto went = [&](const Repository& each) {
        return isPartial && !each.unsent && each.problem.empty() && std::ranges::any_of(steps, [&](const PushStep& step) { return step.outcome == PushOutcome::Sent && step.repository.root == each.root; });
    };
    std::erase_if(shown, [&](const Repository& each) { return !each.unsent && each.problem.empty() && (!each.uncommittedCount || !each.depth) && !went(each); });
    if (shown.empty() && !isRunning) return;
    int unsent = 0;
    bool canGo = false;
    for (const Repository& each : shown) unsent += each.unsent, canGo = canGo || (each.unsent && each.problem.empty());
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    if (Section("Push###push"))
        for (const Repository& each : shown) {
            // What the last push said counts until the repository changes.
            const auto step = std::ranges::find_if(steps, [&](const PushStep& other) { return other.repository.name == each.name && (isRunning || went(each) || (other.repository == each && other.outcome != PushOutcome::Sent)); });
            DrawRepository(each, step == steps.end() ? nullptr : &*step);
        }
    ImGui::PopStyleVar();
    ImGui::Spacing();
    if (isRunning) {
        if (TextButton(icon::kCircleStop, "Stop Push", false, -1)) RunCommand(app, "git.push-stop");
        Tooltip("What git and its hooks say is in the Output");
        return;
    }
    ImGui::BeginDisabled(!canGo);
    if (TextButton(icon::kArrowUp, std::format("Push All ({})", unsent).c_str(), false, -1)) RunCommand(app, "git.push-all");
    ImGui::EndDisabled();
    Tooltip("Sends these commits, the submodules first. Never with force");
}

void Discard(App& app, const std::vector<GitChange>& changes) {
    std::vector<std::string> known;
    for (const GitChange& change : changes) {
        if (change.status != '?') known.push_back(change.path);
        else if (const std::string problem = app.host.MoveToBin(app.git.State().root / PathFrom(change.path)); !problem.empty()) app.Notify(LogLevel::Error, "Git", change.path + " was not deleted: " + problem);
    }
    if (!known.empty()) app.git.Discard(known);
    app.ScanNow();
}

void DrawDiscard(App& app, ChangesState& state) {
    if (state.discarding.empty()) return;
    constexpr const char* kTitle = "Discard changes?";
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(520), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool isOver = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        const size_t count = state.discarding.size();
        ImGui::TextWrapped("%s", count == 1 ? ("The changes in " + state.discarding.front().path + " are lost forever.").c_str() : std::format("The changes in {} files are lost forever.", count).c_str());
        if (std::ranges::contains(state.discarding, '?', &GitChange::status)) Muted(std::format("Files that git does not know yet go to {}.", kSystemWords.bin).c_str());
        ImGui::Spacing();
        if (TextButton(icon::kUndo2, "Discard", true)) Discard(app, state.discarding), isOver = true;
        ImGui::SameLine();
        isOver |= TextButton(icon::kX, "Cancel") || ImGui::Shortcut(ImGuiKey_Escape);
        if (isOver) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (isOver) state.discarding.clear();
}

void DrawBranchBar(App& app, ChangesState& state) {
    if (std::optional<std::vector<std::string>> loaded = state.loadingBranches.Take()) state.branches = std::move(*loaded);
    if (state.loadingBranches.IsWorking() || state.loadingHistory.IsWorking() || state.loadingCommitFiles.IsWorking() || app.git.IsWorking() || app.git.IsFetching()) app.host.Wake();
    const std::string& branch = app.git.State().branch;
    const std::string label = branch.empty() ? "Branch" : branch;
    if (TextButton(icon::kGitBranch, label.c_str())) {
        state.newBranch.clear();
        if (!state.loadingBranches.IsWorking()) {
            const std::filesystem::path root = app.git.State().root;
            state.loadingBranches.Start([root] { return Git::Branches(root); });
        }
        ImGui::OpenPopup("##branches");
    }
    Tooltip("Switch or create branch");
    ImGui::SameLine();
    if (app.git.IsFetching()) {
        if (TextButton(icon::kCircleStop, "Stop Pull")) app.git.StopPull();
        Tooltip("The commits of the remote are coming. No file has changed yet");
    } else {
        ImGui::BeginDisabled(app.git.IsWorking() || !app.git.State().hasUpstream);
        if (TextButton(icon::kArrowDown, "Pull")) app.git.Pull(GetSettings().Number("git.pull-minutes"));
        ImGui::EndDisabled();
        Tooltip("Pull changes from upstream");
    }

    if (!BeginMenuPopup("##branches")) return;
    ImGui::SetNextItemWidth(Px(170));
    const bool create = ImGui::InputTextWithHint("##new-branch", "New branch name", &state.newBranch, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((TextButton(icon::kPlus, "Create") || create) && !state.newBranch.empty()) {
        app.git.CreateBranch(state.newBranch);
        state.newBranch.clear();
        ImGui::CloseCurrentPopup();
    }
    if (!state.branches.empty()) ImGui::Separator();
    for (const std::string& name : state.branches) {
        const bool picked = MenuEntry(name.c_str(), name == branch ? icon::kCheck : icon::kGitBranch);
        NameItem(name);
        if (picked) {
            if (name != branch) app.git.SwitchBranch(name);
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

struct GraphRow {
    size_t lane = 0;
    std::vector<bool> lanesBefore;
    std::vector<bool> lanesAfter;
    std::vector<size_t> mergeFrom;
    std::vector<size_t> branchTo;
    size_t maxLane = 0;
};

ImU32 LaneColor(size_t lane) {
    static constexpr ImU32 kPalette[] = {
        IM_COL32(66, 165, 245, 255),  // blue
        IM_COL32(229, 192, 123, 255), // gold
        IM_COL32(209, 109, 158, 255), // magenta
        IM_COL32(115, 201, 145, 255), // green
        IM_COL32(86, 182, 194, 255),  // cyan
        IM_COL32(198, 120, 221, 255), // purple
    };
    return kPalette[lane % std::size(kPalette)];
}

std::vector<GraphRow> BuildGraphRows(const std::vector<GitCommit>& commits) {
    std::vector<GraphRow> rows(commits.size());
    std::vector<std::string> active;
    size_t globalMax = 0;
    const auto findOrAlloc = [&](const std::string& hash, size_t preferred) -> size_t {
        for (size_t i = 0; i < active.size(); ++i)
            if (active[i] == hash) return i;
        if (preferred < active.size() && active[preferred].empty()) {
            active[preferred] = hash;
            return preferred;
        }
        for (size_t i = 0; i < active.size(); ++i)
            if (active[i].empty()) {
                active[i] = hash;
                return i;
            }
        active.push_back(hash);
        return active.size() - 1;
    };
    for (size_t idx = 0; idx < commits.size(); ++idx) {
        const GitCommit& commit = commits[idx];
        GraphRow& row = rows[idx];
        row.lanesBefore.resize(active.size());
        for (size_t i = 0; i < active.size(); ++i) row.lanesBefore[i] = !active[i].empty();
        row.lane = findOrAlloc(commit.hash, 0);
        for (size_t i = 0; i < active.size(); ++i) {
            if (i != row.lane && active[i] == commit.hash) {
                row.mergeFrom.push_back(i);
                active[i].clear();
            }
        }
        if (commit.parents.empty()) {
            active[row.lane].clear();
        } else {
            active[row.lane] = commit.parents[0];
            for (size_t p = 1; p < commit.parents.size(); ++p) {
                const size_t slot = findOrAlloc(commit.parents[p], row.lane + 1);
                row.branchTo.push_back(slot);
            }
        }
        while (!active.empty() && active.back().empty()) active.pop_back();
        row.lanesAfter.resize(active.size());
        for (size_t i = 0; i < active.size(); ++i) row.lanesAfter[i] = !active[i].empty();
        globalMax = std::max({globalMax, row.lanesBefore.size(), row.lanesAfter.size(), row.lane + 1});
    }
    for (GraphRow& row : rows) row.maxLane = globalMax;
    return rows;
}

void DrawGraphColumn(ImDrawList* draw, const GraphRow& row, const GitCommit* commit, float x0, float yTop, float yBottom, float laneStep) {
    const float yMid = (yTop + yBottom) * 0.5f;
    const float lineW = std::max(1.5f, Px(1.6f));
    const auto laneX = [&](size_t lane) { return x0 + (static_cast<float>(lane) + 0.5f) * laneStep; };

    if (!commit) {
        for (size_t i = 0; i < row.lanesAfter.size(); ++i)
            if (row.lanesAfter[i]) draw->AddLine({laneX(i), yTop}, {laneX(i), yBottom}, LaneColor(i), lineW);
        return;
    }

    const size_t count = std::max(row.lanesBefore.size(), row.lanesAfter.size());
    for (size_t i = 0; i < count; ++i) {
        const bool before = i < row.lanesBefore.size() && row.lanesBefore[i];
        const bool after = i < row.lanesAfter.size() && row.lanesAfter[i];
        const float lx = laneX(i);
        if (i == row.lane) {
            if (before) draw->AddLine({lx, yTop}, {lx, yMid}, LaneColor(i), lineW);
            if (after) draw->AddLine({lx, yMid}, {lx, yBottom}, LaneColor(i), lineW);
        } else {
            const bool isMerged = std::ranges::contains(row.mergeFrom, i);
            const bool isBranched = std::ranges::contains(row.branchTo, i);
            if (before && after && !isMerged) {
                draw->AddLine({lx, yTop}, {lx, yBottom}, LaneColor(i), lineW);
            } else {
                if (before && !isMerged) draw->AddLine({lx, yTop}, {lx, yMid}, LaneColor(i), lineW);
                if (after && !isBranched) draw->AddLine({lx, yMid}, {lx, yBottom}, LaneColor(i), lineW);
            }
        }
    }

    const float cx = laneX(row.lane);
    for (size_t fromLane : row.mergeFrom) {
        const float fx = laneX(fromLane);
        draw->AddBezierCubic({fx, yTop}, {fx, yMid}, {cx, yTop}, {cx, yMid}, LaneColor(fromLane), lineW);
    }
    for (size_t toLane : row.branchTo) {
        const float tx = laneX(toLane);
        draw->AddBezierCubic({cx, yMid}, {cx, yBottom}, {tx, yMid}, {tx, yBottom}, LaneColor(toLane), lineW);
    }

    const ImU32 nodeCol = LaneColor(row.lane);
    const float r = Px(3.8f);
    if (commit->isHead) {
        draw->AddCircleFilled({cx, yMid}, r + Px(1.5f), color::kPanel);
        draw->AddCircle({cx, yMid}, r + Px(1.2f), nodeCol, 0, Px(1.8f));
        draw->AddCircleFilled({cx, yMid}, r * 0.45f, nodeCol);
    } else if (commit->parents.size() > 1) {
        draw->AddCircleFilled({cx, yMid}, r + Px(1.0f), color::kPanel);
        draw->AddCircle({cx, yMid}, r + Px(0.8f), nodeCol, 0, Px(1.5f));
        draw->AddCircleFilled({cx, yMid}, r * 0.55f, nodeCol);
    } else {
        draw->AddCircleFilled({cx, yMid}, r, nodeCol);
    }
}

void DrawCommitFileRow(App& app, const GraphRow& parentRow, const std::string& hash, const GitChange& file, float graphW, float laneStep) {
    ImGui::PushID((hash + ":" + file.path).c_str());
    const float height = Px(metric::kRow), width = ImGui::GetContentRegionAvail().x;
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const bool isPressed = ImGui::Selectable("##commit_file", false, 0, {width, height});
    const std::string name = file.path.substr(file.path.rfind('/') + 1);
    NameItem(name);
    Tooltip(std::format("{}{} - {}", file.from.empty() ? "" : file.from + " -> ", file.path, NameOf(file.status)).c_str());

    ImDrawList* draw = ImGui::GetWindowDrawList();
    DrawGraphColumn(draw, parentRow, nullptr, from.x + Px(metric::kMargin), from.y, from.y + height, laneStep);

    const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f;
    const FileIcon image = IconOf(name);
    const float iconX = from.x + graphW + Px(metric::kMargin);
    const float textX = iconX + Px(metric::kTwistie);
    const float end = from.x + width - Px(22);
    draw->PushClipRect({iconX, from.y}, {end, from.y + height}, true);
    draw->AddText({iconX, y}, image.tint, image.image);
    draw->AddText({textX, y}, file.status == 'D' ? color::kFaint : color::kText, name.c_str());
    if (file.path.size() > name.size()) {
        const std::string folder = file.path.substr(0, file.path.size() - name.size() - 1);
        draw->AddText({textX + ImGui::CalcTextSize(name.c_str()).x + Px(metric::kMargin), y}, color::kFaint, folder.c_str());
    }
    draw->PopClipRect();
    const char letter[] = {file.status, 0};
    draw->AddText({from.x + width - Px(16), y}, TintOf(file.status), letter);

    if (isPressed) {
        const std::string docPath = DocumentPath(app, file);
        app.OpenDocument(std::string(kDiffDocument) + std::string(kDiffCommitPrefix) + hash + ":" + docPath);
    }
    ImGui::PopID();
}

void DrawHistory(App& app, ChangesState& state) {
    if (std::optional<std::vector<GitCommit>> loaded = state.loadingHistory.Take()) state.history = std::move(*loaded); // the files of a commit never change, so those that were read stay
    if (std::optional<std::vector<GitChange>> loadedFiles = state.loadingCommitFiles.Take()) {
        if (!state.loadingCommitHash.empty()) state.commitFilesCache[state.loadingCommitHash] = std::move(*loadedFiles);
        state.loadingCommitHash.clear();
    }
    const GitState& git = app.git.State();
    const std::filesystem::path& root = git.root;
    ChangesState::HistoryOf now{root, git.branch, git.commit, git.ahead, git.behind, app.git.Ended()};
    if (state.historyOf != now && !state.loadingHistory.IsWorking()) {
        if (state.historyOf.root != root) state.history.clear(), state.commitFilesCache.clear(), state.loadingCommitFiles.Drop();
        state.historyOf = std::move(now);
        state.loadingHistory.Start([root] { return Git::History(root, "", 40); });
    }
    // The person can open another commit while the files of the one before are still read.
    if (!state.expandedCommit.empty() && !state.commitFilesCache.contains(state.expandedCommit) && !state.loadingCommitFiles.IsWorking()) {
        state.loadingCommitHash = state.expandedCommit;
        state.loadingCommitFiles.Start([root, hash = state.expandedCommit] { return Git::CommitFiles(root, hash); });
    }
    if (!Section("History###history")) return;
    if (state.history.empty()) return Muted("No commits yet.");

    const std::vector<GraphRow> graph = BuildGraphRows(state.history);
    const float laneStep = Px(12);
    const float graphW = Px(metric::kMargin) + static_cast<float>(std::max<size_t>(1, graph[0].maxLane)) * laneStep + Px(4);

    for (size_t i = 0; i < state.history.size(); ++i) {
        const GitCommit& commit = state.history[i];
        const GraphRow& row = graph[i];
        const bool isExpanded = state.expandedCommit == commit.hash;
        ImGui::PushID(commit.hash.c_str());
        const float height = Px(metric::kRow), width = ImGui::GetContentRegionAvail().x;
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const bool isPressed = ImGui::Selectable("##commit", isExpanded, 0, {width, height});
        NameItem(commit.subject);
        Tooltip(std::format("{} - {} ({}, {})", commit.hash, commit.subject, commit.author, commit.when).c_str());

        if (isPressed) state.expandedCommit = isExpanded ? "" : commit.hash;

        ImDrawList* draw = ImGui::GetWindowDrawList();
        DrawGraphColumn(draw, row, &commit, from.x + Px(metric::kMargin), from.y, from.y + height, laneStep);

        const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f;
        float rightEdge = from.x + width - Px(metric::kMargin);
        if (!commit.refs.empty()) {
            const std::string& badge = commit.refs.front();
            const float badgeTextW = ImGui::CalcTextSize(badge.c_str()).x;
            const float badgeW = std::min(badgeTextW + Px(12), Px(110));
            const ImVec2 bFrom(rightEdge - badgeW, from.y + Px(2));
            const ImVec2 bTo(rightEdge, from.y + height - Px(1));
            draw->AddRectFilled(bFrom, bTo, color::kSurface, Px(4));
            draw->AddRect(bFrom, bTo, LaneColor(row.lane), Px(4));
            draw->PushClipRect({bFrom.x + Px(4), bFrom.y}, {bTo.x - Px(4), bTo.y}, true);
            draw->AddText({bFrom.x + Px(6), y}, color::kText, badge.c_str());
            draw->PopClipRect();
            rightEdge = bFrom.x - Px(6);
        }

        const float textX = from.x + graphW;
        draw->PushClipRect({textX, from.y}, {rightEdge, from.y + height}, true);
        draw->AddText({textX, y}, color::kText, commit.subject.c_str());
        draw->PopClipRect();
        ImGui::PopID();

        if (isExpanded) {
            const auto found = state.commitFilesCache.find(commit.hash);
            if (found == state.commitFilesCache.end()) {
                const ImVec2 loadFrom = ImGui::GetCursorScreenPos();
                ImGui::Dummy({width, height});
                DrawGraphColumn(draw, row, nullptr, loadFrom.x + Px(metric::kMargin), loadFrom.y, loadFrom.y + height, laneStep);
                draw->AddText({loadFrom.x + graphW + Px(metric::kMargin), loadFrom.y + (height - ImGui::GetFontSize()) * 0.5f}, color::kFaint, "Loading files...");
            } else if (found->second.empty()) {
                const ImVec2 emptyFrom = ImGui::GetCursorScreenPos();
                ImGui::Dummy({width, height});
                DrawGraphColumn(draw, row, nullptr, emptyFrom.x + Px(metric::kMargin), emptyFrom.y, emptyFrom.y + height, laneStep);
                draw->AddText({emptyFrom.x + graphW + Px(metric::kMargin), emptyFrom.y + (height - ImGui::GetFontSize()) * 0.5f}, color::kFaint, "No file changes");
            } else {
                for (const GitChange& file : found->second) {
                    DrawCommitFileRow(app, row, commit.hash, file, graphW, laneStep);
                }
            }
        }
    }
}

} // namespace

void DrawChanges(App& app) {
    static ChangesState state;
    if (!app.HasFolder()) return EmptyState(icon::kFolder, "No folder is open", "Open one to see its changes");
    if (!app.git.IsRepository()) return EmptyState(icon::kGitBranch, "No git repository", "This folder is not in one");
    const std::vector<GitChange> changes = app.git.State().changes; // a copy: the buttons can change the list
    if (state.isCommitting && !app.git.IsWorking()) {
        state.isCommitting = false;
        if (app.git.Problem().empty()) state.message.clear();
    }
    DrawBranchBar(app, state);
    const bool hasStaged = std::ranges::contains(changes, true, &GitChange::isStaged);
    DrawMessage(state.message, app.git.State().branch);
    ImGui::BeginDisabled(state.message.find_first_not_of(" \r\n\t") == std::string::npos || !hasStaged || app.git.IsWorking());
    if (TextButton(icon::kCheck, "Commit", true, -1)) app.git.Commit(state.message), state.isCommitting = true;
    ImGui::EndDisabled();
    if (!hasStaged && !changes.empty()) Muted("Stage the files that go in the commit.");
    if (!app.git.Problem().empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, color::kRed);
        ImGui::TextWrapped("%s", app.git.Problem().c_str());
        NameItem(app.git.Problem());
        ImGui::PopStyleColor();
    }
    DrawPush(app);
    ImGui::BeginChild("##changes");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    DrawGroup(app, state, "Staged Changes", changes, true);
    DrawGroup(app, state, "Changes", changes, false);
    DrawHistory(app, state);
    ImGui::PopStyleVar();
    if (changes.empty()) EmptyState(icon::kCheck, "Nothing to commit", "Files that you change show up here");
    ImGui::EndChild();
    DrawDiscard(app, state);
}

} // namespace next

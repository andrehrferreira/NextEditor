#include "app/app.h"
#include "app/commands.h"
#include "app/entry.h"
#include "app/panels.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/file_icons.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_stdlib.h>

namespace next {
namespace {

struct ChangesState {
    std::string message;
    /// Files whose changes the person wants to lose, until they confirm.
    std::vector<GitChange> discarding;
    /// A commit was asked for, and the message stays until it is known that it worked.
    bool isCommitting = false;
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
    const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f, end = from.x + width - (isHovered ? 2 * action + Px(24) : Px(24));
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
        if (!change.isStaged && IconButton("discard", icon::kUndo2, "Discard Changes")) state.discarding = {change}, isHandled = true;
        ImGui::SetCursorScreenPos({end + action, from.y + (height - action) * 0.5f});
        if (IconButton("stage", change.isStaged ? icon::kMinus : icon::kPlus, change.isStaged ? "Unstage Changes" : "Stage Changes")) {
            if (change.isStaged) app.git.Unstage({change.path});
            else app.git.Stage({change.path});
            isHandled = true;
        }
        ImGui::SetCursorScreenPos(after);
        ImGui::Dummy({0, 0});
    }
    if (isPressed && !isHandled && change.status != 'D') app.OpenText(DocumentPath(app, change));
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

} // namespace

void DrawChanges(App& app) {
    static ChangesState state;
    if (!app.git.IsRepository()) return EmptyState(icon::kGitBranch, "No git repository", "This folder is not in one");
    const std::vector<GitChange> changes = app.git.State().changes; // a copy: the buttons can change the list
    if (state.isCommitting && !app.git.IsWorking()) {
        state.isCommitting = false;
        if (app.git.Problem().empty()) state.message.clear();
    }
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
    ImGui::PopStyleVar();
    if (changes.empty()) EmptyState(icon::kCheck, "Nothing to commit", "Files that you change show up here");
    ImGui::EndChild();
    DrawDiscard(app, state);
}

} // namespace next

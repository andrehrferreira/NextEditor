#include "pulls/pulls_screen.h"
#include "agent/draw_markdown.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "app/hands.h"
#include "pulls/merge.h"
#include "pulls/pulls.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cstdio>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <ranges>

namespace next {
namespace {

constexpr float kMostWidth = 1100;
constexpr float kTitleText = 20;
/// Where a text begins after an icon, for what goes under it.
constexpr float kUnderIcon = 23;
/// Lines of a file that are drawn, so that a file made by a program does not fill the page.
constexpr size_t kMostLines = 3000;

struct Look {
    const char* image;
    ImU32 tint;
    const char* text;
};

Look LookOf(PullChecks checks) {
    switch (checks) {
    case PullChecks::Green: return {icon::kCheck, color::kGreen, "Checks passed"};
    case PullChecks::Red: return {icon::kCircleX, color::kRed, "Checks failed"};
    case PullChecks::Running: return {icon::kClock, color::kGold, "Checks run"};
    case PullChecks::Skipped: return {icon::kMinus, color::kGold, "Checks were skipped"};
    default: return {icon::kMinus, color::kMuted, "No checks"};
    }
}

Look LookOf(ReviewState state) {
    switch (state) {
    case ReviewState::Working: return {icon::kLoaderCircle, color::kBlue, "In review"};
    case ReviewState::Clean: return {icon::kCheck, color::kGreen, "Reviewed, clean"};
    case ReviewState::Problems: return {icon::kCircleX, color::kRed, "Problems found"};
    case ReviewState::Failed: return {icon::kCircleX, color::kGold, "The review failed"};
    case ReviewState::Stopped: return {icon::kCircleStop, color::kMuted, "The review was stopped"};
    default: return {icon::kMinus, color::kMuted, "Not reviewed"};
    }
}

Look LookOf(MergeState state) {
    switch (state) {
    case MergeState::Waiting: return {icon::kClock, color::kGold, "Reviewed, waits for the merge"};
    case MergeState::Approving: return {icon::kLoaderCircle, color::kBlue, "Approving"};
    case MergeState::Merging: return {icon::kLoaderCircle, color::kBlue, "Merging"};
    case MergeState::Queued: return {icon::kClock, color::kGold, "In the merge queue"};
    case MergeState::Merged: return {icon::kCircleCheck, color::kGreen, "Merged"};
    default: return {icon::kCircleStop, color::kGold, "Not merged"};
    }
}

ImU32 TintOf(const std::string& severity) { return severity == "high" ? color::kRed : severity == "medium" ? color::kGold : color::kBlue; }
std::string PlaceOf(const ReviewProblem& problem) { return problem.file.empty() ? "The whole change" : problem.line ? std::format("{}:{}", problem.file, problem.line) : problem.file; }

/// A button for what only the person may start: it spends their account, or writes in their name. While an agent uses the mouse it
/// does nothing, wherever the button of the mouse went down. `why` says why it is off.
bool PersonButton(const char* image, const char* text, const std::string& tooltip, bool isPrimary = false, const std::string& why = {}) {
    const bool isOff = IsAgentInput() || !why.empty();
    ImGui::BeginDisabled(isOff);
    const bool isPressed = TextButton(image, text, isPrimary && !isOff);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", !why.empty() ? why.c_str() : isOff ? "An agent uses the mouse of this window now" : tooltip.c_str());
    return isPressed && !isOff;
}

/// Opens what somebody else wrote only when it is an address of the web, and never a file or a program.
void OpenOnWeb(App& app, const std::string& link) {
    if (link.starts_with("https://") || link.starts_with("http://")) OpenLink(app, link);
}

void DrawRow(App& app, const PullRequest& pull) {
    ImGui::PushID(pull.number);
    const float height = Px(metric::kRow) * 2, width = ImGui::GetContentRegionAvail().x;
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const std::string document = std::string(kPullDocument) + pull.Key();
    const bool isPressed = ImGui::Selectable("##pull", app.HasDocument() && app.ActiveDocument()->file == document, 0, {0, height});
    NameItem(pull.title);
    const Look look = LookOf(pull.checks);
    Tooltip(std::format("{}\n{} into {}\n{}\n{}", pull.title, pull.branch, pull.target, look.text, MergeText(pull.merge)).c_str());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float line = Px(metric::kRow), gap = (line - ImGui::GetFontSize()) * 0.5f, x = from.x + Px(metric::kMargin + metric::kTwistie), end = from.x + width - Px(24);
    const bool isNew = app.pulls.IsNew(pull);
    draw->AddText({from.x + Px(metric::kMargin), from.y + gap}, isNew ? color::kBlue : color::kMuted, isNew ? icon::kCircleDot : icon::kGitPullRequest);
    const auto text = [&](const std::string& words, float top, ImU32 tint) {
        ImGui::PushStyleColor(ImGuiCol_Text, tint);
        ImGui::RenderTextEllipsis(draw, {x, top}, {end, top + line}, end, words.c_str(), nullptr, nullptr);
        ImGui::PopStyleColor();
    };
    text(pull.title, from.y + gap, color::kText);
    const PullReview* review = app.pulls.ReviewOf(pull.Key());
    const char* const state = !review ? "" : !Pulls::IsCurrent(*review, pull) ? "Changed after its review" : review->merge.state != MergeState::None ? LookOf(review->merge.state).text : LookOf(review->state).text;
    text(std::format("#{} by {}{}{}", pull.number, pull.author, review ? ", " : "", state), from.y + line + gap - Px(3), color::kFaint);
    if (pull.checks != PullChecks::None) draw->AddText({from.x + width - Px(20), from.y + gap}, look.tint, look.image);
    if (isPressed) app.OpenDocument(document);
    ImGui::PopID();
}

void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    NameItem(text);
    ImGui::PopStyleColor();
}

} // namespace

// ─── The list ───────────────────────────────────────────────────────────────

void DrawPulls(App& app) {
    Pulls& pulls = app.pulls;
    if (pulls.Chosen().empty()) {
        if (TextButton(icon::kPlus, "Choose Repositories", true, -1)) app.OpenDocument(kRepositoriesDocument);
        return EmptyState(icon::kGitPullRequest, "No repository chosen", "Choose some to see their pull requests");
    }
    if (TextButton(icon::kSettings, "Repositories")) app.OpenDocument(kRepositoriesDocument);
    ImGui::SameLine();
    if (IconButton("refresh", icon::kRefreshCw, "Ask the servers now", false, !pulls.IsAsking())) pulls.Refresh();
    ImGui::BeginChild("##pulls");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    for (const ForgeRepository& repository : pulls.Chosen()) {
        const auto problem = pulls.Problems().find(repository.Key());
        const auto count = std::ranges::count(pulls.List(), repository, &PullRequest::repository);
        if (!count && problem == pulls.Problems().end()) continue;
        ImGui::PushID(repository.Key().c_str());
        if (Section(std::format("{} ({})###repository", repository.path, count).c_str())) {
            if (problem != pulls.Problems().end()) Wrapped(problem->second, color::kRed);
            for (const PullRequest& pull : pulls.List())
                if (pull.repository == repository) DrawRow(app, pull);
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    if (pulls.List().empty() && pulls.Problems().empty()) {
        if (pulls.Asked()) EmptyState(icon::kCheck, "Nothing waits for you", "Drafts are left out");
        else EmptyState(icon::kLoaderCircle, "Asking the servers", "");
    }
    ImGui::EndChild();
}

// ─── The page of one ────────────────────────────────────────────────────────

void PullPage::DrawHead(const PullRequest& pull, bool isOpen) {
    PushText(nullptr, kTitleText);
    Wrapped(pull.title, color::kText);
    ImGui::PopFont();
    Wrapped(std::format("{}#{} by {}: {} into {}, commit {}", pull.repository.path, pull.number, pull.author, pull.branch, pull.target, pull.commit.substr(0, 8)), color::kMuted);
    const Look look = LookOf(pull.checks);
    Wrapped(Labeled(look.image, look.text), look.tint);
    if (isOpen) Wrapped(MergeText(pull.merge), color::kMuted);
    else Wrapped("It is not open any more.", color::kGold);
    ImGui::Spacing();
}

void PullPage::DrawReview(App& app, const PullRequest& pull, bool isOpen) {
    const std::string key = pull.Key();
    const PullReview* const found = app.pulls.ReviewOf(key);
    const PullReview review = found ? *found : PullReview(); // a copy: a button can change what is known
    const std::string* const step = app.pulls.StepOf(key);
    m_shown = ToJson(review);
    m_shown["step"] = step ? *step : "";
    const MergeWork* const work = app.pulls.MergeOf(key);
    const MergeWork* const merge = work && !work->OnlyTakesBack() ? work : nullptr;
    const std::string held = isOpen && !step && !merge && review.merge.state != MergeState::Merged ? Pulls::HeldReview(app) : "";
    if (step) {
        if (PersonButton(icon::kCircleStop, "Stop", "Ends the review. It has no result then")) app.pulls.Stop(key);
        ImGui::SameLine();
    } else if (merge) {
        if (PersonButton(icon::kCircleStop, "Stop", "It is not merged then", false, merge->CanStop() ? "" : "The server does it now")) app.pulls.Stop(key);
        ImGui::SameLine();
    } else if (review.merge.state != MergeState::Merged) {
        const bool isRead = !m_reading.IsWorking() && m_content.pull.commit == pull.commit;
        const std::string why = !isOpen ? "It is not open any more" : !isRead ? "The changes of its last commit are not on this page yet" : app.pulls.WhyNoReview(app, key);
        const std::string commit = pull.commit.substr(0, 8), payer = app.chat.shared.accounts.InUse().name;
        const std::string tooltip = std::format("Claude looks at the commit {}, and the result comes here. It only reads. The account {} of this project pays for it", commit, payer);
        if (review.state == ReviewState::Clean && Pulls::IsCurrent(review, pull)) {
            if (PersonButton(icon::kGitPullRequest, "Approve and Merge", std::format("Approves the commit {} in your name and merges it into {}", commit, pull.target), true, why)) app.pulls.StartMerge(m_content.pull);
        } else if (PersonButton(icon::kGitPullRequest, "Review and Merge", tooltip + ". When it is clean, the commit is approved in your name and merged", true, why.empty() ? held : why)) {
            app.pulls.StartReview(app, m_content.pull, true);
        }
        ImGui::SameLine();
        if (PersonButton(icon::kBot, found ? "Review Again" : "Review Only", tooltip, false, why.empty() ? held : why)) app.pulls.StartReview(app, m_content.pull, false);
        ImGui::SameLine();
    }
    if (TextButton(icon::kExternalLink, "Open in the Browser")) OpenOnWeb(app, pull.url);
    if (!held.empty()) Wrapped(held, color::kGold);
    if (isOpen && !step && !review.merge.IsActive() && review.merge.state != MergeState::Merged)
        Wrapped(std::format("{} approves it at {} in your name, and merges it. It does so only when the review is clean and the checks passed, and only with the commit {}.", review.state == ReviewState::Clean && Pulls::IsCurrent(review, pull) ? "Approve and Merge" : "Review and Merge also", pull.repository.host, pull.commit.substr(0, 8)), color::kMuted);
    ImGui::Spacing();
    if (!found) return;

    const Look look = LookOf(review.state);
    Wrapped(Labeled(look.image, std::format("{}: commit {}", look.text, review.commit.substr(0, 8))), look.tint);
    if (step) Wrapped(*step + "...", color::kMuted);
    else if (review.state == ReviewState::Working) Wrapped("In another window of the editor", color::kMuted);
    if (review.state != ReviewState::Working && !Pulls::IsCurrent(review, pull))
        Wrapped(review.commit == pull.commit ? std::format("This result is old: it goes into {} now, and not into {}.", pull.target, review.target) : std::format("This result is old: the last commit is {} now.", pull.commit.substr(0, 8)), color::kGold);
    if (review.merge.state != MergeState::None) {
        const Look last = LookOf(review.merge.state);
        const std::string words = review.merge.why.empty() ? last.text : std::format("{}: {}", last.text, review.merge.why);
        Wrapped(Labeled(last.image, words), last.tint);
        if (review.merge.IsActive() && !merge) Wrapped("In another window of the editor", color::kMuted);
    } else if (review.merge.isWanted && !step && review.state != ReviewState::Working) {
        Wrapped("Not approved and not merged, because the review was not clean.", color::kGold);
    }
    if (review.merge.approvedCommit == review.commit && !review.commit.empty()) Wrapped(std::format("You approved the commit {} through the editor.", review.commit.substr(0, 8)), color::kMuted);
    if (!review.merge.note.empty()) Wrapped(review.merge.note, color::kGold);
    if (!review.why.empty()) Wrapped(review.why, color::kText);
    if (!review.summary.empty()) Wrapped(review.summary, color::kText);
    if (!review.unseen.empty()) Wrapped(review.unseen, color::kGold);
    for (const ReviewProblem& problem : review.problems) {
        ImGui::Spacing();
        Wrapped(Labeled(icon::kCircleX, std::format("{} ({})", PlaceOf(problem), problem.severity)), TintOf(problem.severity));
        ImGui::Indent(Px(kUnderIcon));
        Wrapped(problem.text, color::kText);
        ImGui::Unindent(Px(kUnderIcon));
    }
    if (review.sent) Wrapped(Labeled(icon::kCheck, std::format("{} sent in your name", review.sent == 1 ? std::string("One comment") : std::format("{} comments", review.sent))), color::kGreen);
    if (!review.sendProblem.empty()) Wrapped(review.sendProblem, color::kRed);
    if (!review.draft.empty() && !step) DrawDraft(app, pull, review);
    ImGui::Spacing();
}

void PullPage::DrawDraft(App& app, const PullRequest& pull, const PullReview& review) {
    const std::string key = pull.Key();
    const float width = std::min(ImGui::GetContentRegionAvail().x, Px(kMostWidth));
    ImGui::Spacing();
    if (!Section(std::format("Comments, a draft ({})###draft", review.draft.size()).c_str())) return;
    Wrapped(std::format("Nobody else sees them before you press Send Comments. They go in your name, on the commit {}.", review.commit.substr(0, 8)), color::kMuted);
    std::vector<ReviewProblem> draft = review.draft;
    std::optional<size_t> leaves;
    bool hasChanged = false;
    ImGui::PushID(review.id.c_str());
    ImGui::BeginDisabled(review.isSending);
    for (size_t i = 0; i < draft.size(); ++i) {
        ReviewProblem& each = draft[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        Tinted(PlaceOf(each).c_str(), TintOf(each.severity));
        ImGui::SameLine();
        if (IconButton("out", icon::kTrash2, "Leave this comment out") && !IsAgentInput()) leaves = i;
        const float inside = width - ImGui::GetStyle().FramePadding.x * 2;
        const float height = std::max(ImGui::CalcTextSize(each.text.c_str(), nullptr, false, inside).y, ImGui::GetTextLineHeight() * 2) + ImGui::GetStyle().FramePadding.y * 2 + ImGui::GetTextLineHeight();
        hasChanged |= ImGui::InputTextMultiline("##comment", &each.text, {width, height}, ImGuiInputTextFlags_WordWrap);
        NameItem(std::format("Comment {}", i + 1));
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    if (leaves) draft.erase(draft.begin() + static_cast<std::ptrdiff_t>(*leaves));
    const bool isEmpty = std::ranges::any_of(draft, [](const ReviewProblem& each) { return each.text.find_first_not_of(" \t\r\n") == std::string::npos; });
    const std::string busy = review.isSending || app.pulls.IsSending() ? "Comments are on their way" : "";
    const bool isSent = PersonButton(icon::kSend, review.isSending ? "Sending..." : "Send Comments", std::format("Writes them at {} in your name. It approves and refuses nothing", pull.repository.host), true, !busy.empty() ? busy : isEmpty ? "A comment has no text. Write it, or leave it out" : "");
    ImGui::SameLine();
    if (PersonButton(icon::kTrash2, "Discard", "Gives all of these comments up", false, busy)) draft.clear(), hasChanged = true;
    if (hasChanged || leaves) app.pulls.EditDraft(key, std::move(draft));
    else if (isSent) app.pulls.SendDraft(pull);
}

void PullPage::Draw(App& app) {
    const PullRequest* const found = app.pulls.Find(m_key);
    const std::optional<PullRequest> listed = found ? std::optional(*found) : std::nullopt; // a copy: what follows can read the list again
    if (listed) app.pulls.MarkSeen(*listed);
    if (listed && listed->commit != m_commit && listed->commit != m_content.pull.commit) { // the first time, and when somebody sent more
        m_commit = listed->commit;
        m_reading.Start([programs = app.pulls.Programs(), pull = *listed] { return ReadPull(programs, pull); });
    }
    if (std::optional<PullContent> content = m_reading.Take()) {
        m_content = std::move(*content);
        if (listed && m_content.pull.commit != listed->commit) app.pulls.Refresh(); // it is newer than the list
        m_body = ReadMarkdown(m_content.body);
        m_files = FilesOf(m_content.diff);
    }
    if (!listed && !m_content.pull.number) return EmptyState(icon::kGitPullRequest, "Not in the list", "It was merged or closed, or its repository is not chosen any more");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(24), Px(16)));
    ImGui::BeginChild("##pull", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    const float width = std::min(ImGui::GetContentRegionAvail().x, Px(kMostWidth));
    DrawHead(listed ? *listed : m_content.pull, listed.has_value());
    DrawReview(app, listed ? *listed : m_content.pull, listed.has_value());
    if (m_reading.IsWorking()) Muted("Reading the changes...");
    if (!m_content.problem.empty()) Wrapped(m_content.problem, color::kRed);
    if (!m_content.missing.empty()) Wrapped(m_content.missing + ". Open it in the browser to see all.", color::kGold);
    m_page.Begin();
    m_page.StartPart(0);
    if (!m_body.empty()) OpenOnWeb(app, DrawMarkdown(m_page, m_body, width));
    else if (!m_reading.IsWorking() && m_content.problem.empty()) Muted("It has no description.");
    ImGui::Spacing();
    for (size_t i = 0; i < m_files.size(); ++i) {
        const ChangedFile& file = m_files[i];
        ImGui::PushID(static_cast<int>(i));
        const std::string name = (file.from.empty() ? "" : file.from + " -> ") + file.path;
        const bool isOpen = Section(std::format("{}  +{} -{}###file", name, CountOf(file.lines, DiffLine::Kind::Added), CountOf(file.lines, DiffLine::Kind::Removed)).c_str());
        NameItem(file.path);
        m_page.StartPart(static_cast<uint32_t>(i + 1));
        if (isOpen && file.lines.empty()) Muted("No lines to show: a new name, or a file that is not text");
        else if (isOpen) DrawDiff(m_page, "diff", file.lines, LanguageOf(file.path), kMostLines, width);
        ImGui::PopID();
    }
    m_page.End();
    ImGui::EndChild();
}

std::string PullPage::State() const {
    Json files = Json::array();
    for (const ChangedFile& file : m_files) files.push_back({file.path, CountOf(file.lines, DiffLine::Kind::Added), CountOf(file.lines, DiffLine::Kind::Removed)});
    return "\"pull\":" + OneLine({{"key", m_key}, {"commit", m_content.pull.commit}, {"body", m_content.body}, {"files", files}, {"problem", m_content.problem}, {"missing", m_content.missing}, {"reading", m_reading.IsWorking()}, {"review", m_shown}});
}

// ─── The repositories ───────────────────────────────────────────────────────

void RepositoriesPage::Draw(App& app) {
    if (!m_hasAsked) m_hasAsked = true, m_reading.Start([programs = app.pulls.Programs()] { return ReadRepositories(programs); });
    if (std::optional<ForgeRepositories> known = m_reading.Take()) m_known = std::move(*known);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(24), Px(16)));
    ImGui::BeginChild("##repositories", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    PushText(nullptr, kTitleText);
    ImGui::TextUnformatted("Repositories");
    ImGui::PopFont();
    Muted("You are told about each pull request that is ready in those that you choose. The editor asks through gh and glab, with your logins there.");
    ImGui::Spacing();
    SearchField("search", "Search", m_search, std::min(ImGui::GetContentRegionAvail().x, Px(420)));
    ImGui::SameLine();
    if (IconButton("again", icon::kRefreshCw, "Ask the servers again", false, !m_reading.IsWorking())) m_hasAsked = false;
    if (m_reading.IsWorking()) Muted("Asking the servers...");
    for (const std::string& problem : m_known.problems) Wrapped(problem, color::kGold);
    ImGui::Spacing();
    std::vector<ForgeRepository> shown = app.pulls.Chosen(); // first, also when a server does not tell them now
    std::ranges::copy_if(m_known.all, std::back_inserter(shown), [&](const ForgeRepository& each) { return !app.pulls.IsChosen(each); });
    for (const ForgeRepository& each : shown) {
        if (!Matches(each.Key(), m_search)) continue;
        bool isChosen = app.pulls.IsChosen(each);
        if (Checkbox(std::format("{}###{}", each.path, each.Key()).c_str(), &isChosen)) app.pulls.Choose(each, isChosen);
        ImGui::SameLine();
        Tinted(each.host.c_str(), color::kFaint);
    }
    ImGui::EndChild();
}

} // namespace next

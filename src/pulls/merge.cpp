#include "pulls/merge.h"
#include <algorithm>
#include <array>
#include <ctime>
#include <format>
#include <map>
#include <utility>

namespace next {
namespace {

// Seconds between two questions, which grow while nothing changes.
constexpr double kFirstPause = 5;
constexpr double kMostPause = 60;
/// A program that says nothing for so long is given up.
constexpr double kLongestAnswer = 2 * 60;
constexpr double kSettles = 30;
/// Times that the same is asked for when nobody knows if the server did it.
constexpr int kMostUnsure = 3;

std::string Short(const std::string& commit) { return commit.substr(0, 8); }

bool IsReady(const std::string& merge) { return merge == "clean" || merge == "has_hooks" || merge == "mergeable"; }

/// The server is not done with it, or a check has not told its result.
bool IsOnItsWay(const std::string& merge) {
    static constexpr std::array kWords = {"", "unknown", "unchecked", "checking", "preparing", "approvals_syncing", "unstable", "ci_must_pass", "ci_still_running"};
    return std::ranges::contains(kWords, merge);
}

} // namespace

std::string MergeText(const std::string& merge) {
    static const std::map<std::string, std::string> kTexts = {
        {"clean", "Can be merged"},
        {"has_hooks", "Can be merged"},
        {"mergeable", "Can be merged"},
        {"unstable", "Can be merged, with checks that did not pass"},
        {"dirty", "Has a conflict"},
        {"conflict", "Has a conflict"},
        {"behind", "Behind the target branch"},
        {"need_rebase", "Behind the target branch"},
        {"blocked", "The rules of the branch do not let it in yet"},
        {"not_approved", "Waits for an approval"},
        {"discussions_not_resolved", "Has open discussions"},
        {"ci_must_pass", "Waits for the checks"},
        {"ci_still_running", "Waits for the checks"},
        {"requested_changes", "Somebody asked for changes"},
        {"", "The server still looks if it can be merged"},
        {"unknown", "The server still looks if it can be merged"},
        {"unchecked", "The server still looks if it can be merged"},
        {"checking", "The server still looks if it can be merged"},
        {"preparing", "The server still looks if it can be merged"},
        {"approvals_syncing", "The server still looks if it can be merged"},
    };
    if (const auto found = kTexts.find(merge); found != kTexts.end()) return found->second;
    std::string words = merge;
    std::ranges::replace(words, '_', ' ');
    return "Cannot be merged yet: " + words;
}

MergeWork::MergeWork(ForgePrograms programs, const PullReview& review, std::unique_ptr<ReviewPlace> place, bool onlyTakesBack)
    : m_programs(std::move(programs)), m_pull(review.pull), m_review(review.id), m_merge(review.merge), m_place(std::move(place)), m_onlyTakesBack(onlyTakesBack) {
    m_pull.commit = onlyTakesBack ? review.merge.approvedCommit : review.commit;
    m_pull.target = review.target;
}

void MergeWork::End(MergeState state, std::string why) {
    m_hasEnded = true;
    if (m_onlyTakesBack) m_merge.approval.clear(), m_merge.approvedCommit.clear(); // what the page said about the merge stays
    else m_merge.state = state, m_merge.why = std::move(why);
}

bool MergeWork::IsLate() const { return std::time(nullptr) - m_merge.since > kLongestClick; }

void MergeWork::Wait(std::string why, double now, const Keep& keep) {
    m_pause = std::clamp(m_pause * 2, kFirstPause, kMostPause);
    m_lookAt = now + m_pause;
    if (m_onlyTakesBack) return;
    if (IsLate()) return End(MergeState::Stopped, std::format("Your click was more than 24 hours ago. The last that was known: {}", why));
    if (m_merge.why != why) m_merge.why = std::move(why), keep();
}

void MergeWork::Do(Deed deed, const PullStanding& standing, double now, const Keep& keep) {
    m_deed = deed, m_pause = 0;
    if (deed != Deed::TakeBack) m_merge.state = deed == Deed::Approve ? MergeState::Approving : MergeState::Merging, m_merge.why.clear();
    // Written before it leaves, so that a window that ends in the middle does not do it twice.
    if (!keep()) return End(MergeState::Stopped, "The editor could not write what it was about to do, so it did not do it");
    m_giveUp = now + kLongestAnswer;
    m_doing.Start([programs = m_programs, standing, deed, approval = m_merge.approval] {
        return deed == Deed::Approve ? ApprovePull(programs, standing.pull) : deed == Deed::Merge ? MergePull(programs, standing) : TakeApprovalBack(programs, standing.pull, approval);
    });
}

void MergeWork::TakeAnswer(const ForgeAnswer& answer, double now) {
    m_lookAt = now;
    if (m_deed == Deed::TakeBack) {
        if (answer.problem.empty()) m_merge.note = std::format("Somebody sent more, so the approval that you gave for the commit {} was taken back.", Short(m_merge.approvedCommit));
        else m_merge.note = std::format("Your approval for the older commit {} may still stand there, because it could not be taken back: {}. Look in the browser.", Short(m_merge.approvedCommit), answer.problem);
        m_merge.approval.clear(), m_merge.approvedCommit.clear();
        return;
    }
    if (answer.problem.empty()) {
        if (m_deed == Deed::Approve) m_merge.approvedCommit = m_pull.commit, m_merge.state = MergeState::Waiting, m_settlesUntil = now + kSettles;
        else if (answer.isMerged) End(MergeState::Merged);
        else m_merge.state = MergeState::Queued, m_lookAt = now + kFirstPause;
        return;
    }
    if (answer.isUnsure && ++m_unsure < kMostUnsure) return void(m_lookAt = now + kFirstPause); // the state says what to look for
    m_merge.state = MergeState::Waiting;
    m_refusal = std::format("The server did not {} it: {}", m_deed == Deed::Approve ? "approve" : "merge", answer.problem);
}

void MergeWork::LeaveOther(const PullStanding& standing, double now, const Keep& keep) {
    if (!m_merge.approvedCommit.empty() && !m_merge.approval.empty() && !standing.approval.empty()) return Do(Deed::TakeBack, standing, now, keep);
    m_merge.approval.clear(), m_merge.approvedCommit.clear(); // the server took it back by itself, or there was none
    if (standing.pull.commit == m_pull.commit) return End(MergeState::Stopped, std::format("It goes into {} now, and the review was for {}. Look at it, and start again", standing.pull.target, m_pull.target));
    End(MergeState::Stopped, std::format("A new commit came: {}. The one that was reviewed is {}. Look at the new changes, and start again", Short(standing.pull.commit), Short(m_pull.commit)));
}

void MergeWork::Decide(const PullStanding& standing, double now, const Keep& keep) {
    const bool isGitLab = m_pull.repository.isGitLab;
    if (!standing.problem.empty()) return standing.isGone ? End(MergeState::Stopped, standing.problem) : Wait("The server did not answer: " + standing.problem, now, keep);
    // The approval of the editor, also when its window was closed before the answer came. One that the person gave elsewhere is not it.
    const bool isAsked = m_merge.state == MergeState::Approving || !m_merge.approvedCommit.empty();
    if (isAsked && !standing.approval.empty() && (isGitLab || standing.approvedCommit == m_pull.commit)) m_merge.approval = standing.approval, m_merge.approvedCommit = m_pull.commit;
    if (m_merge.state == MergeState::Approving) m_merge.state = MergeState::Waiting;

    if (standing.isMerged) return End(MergeState::Merged, standing.pull.commit == m_pull.commit ? "" : std::format("Somebody merged it with the commit {}, and the one that was reviewed is {}", Short(standing.pull.commit), Short(m_pull.commit)));
    if (!standing.isOpen) return End(MergeState::Stopped, "It was closed without a merge");
    if (standing.pull.commit != m_pull.commit || standing.pull.target != m_pull.target) return LeaveOther(standing, now, keep);
    if (m_onlyTakesBack) return End(MergeState::Stopped); // the same commit is the last one again
    if (!m_refusal.empty()) return End(MergeState::Stopped, m_refusal);
    if (standing.isInQueue) return m_merge.state = MergeState::Queued, Wait("The server merges it when its turn comes", now, keep);
    if (m_merge.state == MergeState::Queued) return End(MergeState::Stopped, "It left the merge queue without a merge. The page on the server says why");
    if (IsLate()) return End(MergeState::Stopped, "Your click was more than 24 hours ago, while no window of the editor was open. Look at it, and press again");

    const std::string& word = standing.pull.merge;
    const PullChecks checks = standing.pull.checks;
    const bool isApproved = m_merge.approvedCommit == m_pull.commit || (!standing.approval.empty() && standing.approvedCommit == m_pull.commit);
    const bool isSettling = isApproved && now < m_settlesUntil;
    if (standing.isDraft) return End(MergeState::Stopped, "It is a draft");
    if (checks == PullChecks::Red) return End(MergeState::Stopped, "Checks failed");
    if (checks == PullChecks::Held) return End(MergeState::Stopped, "Its checks did not run. The server wants somebody to allow them first, as it does for one from outside. Do that in the browser, and press again when they passed");
    if (checks == PullChecks::Skipped) return End(MergeState::Stopped, "Its checks were skipped, so nobody knows if they pass. Look at it in the browser");
    if (standing.isRefused) return End(MergeState::Stopped, "Somebody asked for changes");
    if (!standing.canMerge) return End(MergeState::Stopped, "Your login may not merge it there");
    if (!isGitLab && !standing.hasQueue && standing.way.empty()) return End(MergeState::Stopped, "GitHub does not say in which way it has to be merged. Merge it in the browser once");
    if (checks == PullChecks::Unknown) return Wait("The server does not tell its checks", now, keep);
    if (checks == PullChecks::None && standing.wantsChecks) return Wait("The checks that the target branch wants did not begin yet", now, keep);
    const bool isBlocked = word == "blocked" && !standing.needsApproval; // GitHub says so for a check that still runs too
    if (isBlocked && checks != PullChecks::Running && !isSettling) return End(MergeState::Stopped, MergeText(word));
    if (!isBlocked && !standing.needsApproval && !IsReady(word) && !IsOnItsWay(word)) return End(MergeState::Stopped, MergeText(word));
    if (checks == PullChecks::Running) return Wait("The checks still run", now, keep);
    if (isBlocked || IsOnItsWay(word)) return Wait(MergeText(word), now, keep);

    if (!isApproved && standing.canApprove) return Do(Deed::Approve, standing, now, keep);
    if (standing.needsApproval && isSettling) return Wait("The server counts your approval", now, keep);
    if (standing.needsApproval) return End(MergeState::Stopped, isApproved ? "Your approval is there, and approvals of others are still missing" : standing.isByPerson ? "You wrote it, so somebody else has to approve it" : "Your login may not approve it there, and an approval is missing");
    Do(Deed::Merge, standing, now, keep);
}

bool MergeWork::Update(double now, const Keep& keep) {
    if (!m_settlesUntil) m_settlesUntil = now + kSettles;
    if (std::optional<ForgeAnswer> answer = m_doing.Take()) TakeAnswer(*answer, now);
    else if (m_doing.IsWorking() && now > m_giveUp) m_doing.Drop(), TakeAnswer({"The server took too long", true, false}, now);
    if (m_hasEnded || m_doing.IsWorking()) return m_hasEnded;
    if (m_isStopped && CanStop()) return End(MergeState::Stopped, "You stopped it"), true;
    if (std::optional<PullStanding> standing = m_looking.Take()) {
        Decide(*standing, now, keep);
    } else if (m_looking.IsWorking() && now > m_giveUp) {
        m_looking.Drop();
        Wait("The server took too long", now, keep);
    } else if (!m_looking.IsWorking() && now >= m_lookAt) {
        m_giveUp = now + kLongestAnswer;
        m_looking.Start([programs = m_programs, pull = m_pull] { return ReadStanding(programs, pull); });
    }
    return m_hasEnded;
}

} // namespace next

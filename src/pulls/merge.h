#pragma once
#include "platform/later.h"
#include "pulls/forge.h"
#include "pulls/review.h"
#include <functional>
#include <memory>
#include <string>

namespace next {

/// What the server says about the merge, for people.
std::string MergeText(const std::string& merge);

/// Approves and merges the commit that was reviewed and no other one, after the click of the person and a clean review. It asks the
/// server right before each of the two, and gives it the commit, so that one that comes in between is refused.
class MergeWork {
public:
    /// Writes Result() down, before the server is asked to change anything. False when it could not.
    using Keep = std::function<bool()>;
    /// `onlyTakesBack` is for an approval of before, when somebody sent more after it.
    MergeWork(ForgePrograms programs, const PullReview& review, std::unique_ptr<ReviewPlace> place, bool onlyTakesBack);
    /// Goes on with it. True when it ended and Result() says how. Call once per frame.
    bool Update(double now, const Keep& keep);
    void Stop() { m_isStopped = true; }
    /// False while the server may be doing it already.
    bool CanStop() const { return !m_doing.IsWorking() && m_merge.state != MergeState::Merging; }
    const PullMerge& Result() const { return m_merge; }
    const PullRequest& Pull() const { return m_pull; }
    /// The id of its review.
    const std::string& Review() const { return m_review; }
    bool OnlyTakesBack() const { return m_onlyTakesBack; }

private:
    enum class Deed { Approve, Merge, TakeBack };

    /// What comes next, now that the server said how things stand.
    void Decide(const PullStanding& standing, double now, const Keep& keep);
    void Do(Deed deed, const PullStanding& standing, double now, const Keep& keep);
    void TakeAnswer(const ForgeAnswer& answer, double now);
    /// Another commit or target branch came.
    void LeaveOther(const PullStanding& standing, double now, const Keep& keep);
    void Wait(std::string why, double now, const Keep& keep);
    /// The click of the person was too long ago to do anything because of it.
    bool IsLate() const;
    void End(MergeState state, std::string why = {});

    ForgePrograms m_programs;
    PullRequest m_pull;
    std::string m_review;
    PullMerge m_merge;
    std::unique_ptr<ReviewPlace> m_place;
    bool m_onlyTakesBack = false;

    Later<PullStanding> m_looking;
    Later<ForgeAnswer> m_doing;
    Deed m_deed = Deed::Approve;
    /// Why the server did not do it, for people. It is asked once more how things stand before this is the end.
    std::string m_refusal;
    /// Times that nobody knew if the server did it.
    int m_unsure = 0;
    double m_lookAt = 0;
    double m_pause = 0;
    double m_giveUp = 0;
    /// The server needs a moment to count an approval.
    double m_settlesUntil = 0;
    bool m_isStopped = false;
    bool m_hasEnded = false;
};

} // namespace next

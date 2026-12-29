#pragma once
#include "agent/claude_link.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/later.h"
#include "pulls/forge.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace next {

class App;

/// Something that a review found, and the comment that the person can make of it.
struct ReviewProblem {
    bool operator==(const ReviewProblem&) const = default;

    std::string file;
    /// In the new file. 0 is the whole file.
    int line = 0;
    /// "high", "medium" or "low".
    std::string severity;
    std::string text;
    /// Where the server takes a comment on this line: the path and the line of before. The others go in the text of the review.
    bool isInDiff = false;
    std::string from;
    int before = 0;
};

enum class ReviewState { None, Working, Clean, Problems, Failed, Stopped };
enum class MergeState { None, Waiting, Approving, Merging, Queued, Merged, Stopped };

/// A click of the person does nothing after so many seconds.
inline constexpr int64_t kLongestClick = 24 * 60 * 60;

/// What becomes of a pull request after a clean review, when the person pressed for it.
struct PullMerge {
    /// The review began with Review and Merge, so a clean one goes on.
    bool isWanted = false;
    MergeState state = MergeState::None;
    /// Why it waits or stopped.
    std::string why;
    /// When the person pressed, in seconds since 1970.
    int64_t since = 0;
    /// The approval that the editor gave in the name of the person and that may still stand, and its commit.
    std::string approval;
    std::string approvedCommit;
    /// What became of an approval for an older commit.
    std::string note;

    /// Something still comes. A window goes on with it.
    bool IsActive() const { return state == MergeState::Waiting || state == MergeState::Approving || state == MergeState::Merging || state == MergeState::Queued; }
};

/// What is known about the review of one pull request. It is about one commit, and says nothing about another one.
struct PullReview {
    /// Names its folder and what holds it while it works.
    std::string id;
    /// As it was at the click.
    PullRequest pull;
    std::string commit;
    std::string target;
    /// Of GitLab, where a comment on a line needs them.
    std::string base;
    std::string start;
    ReviewState state = ReviewState::None;
    /// Why it failed or stopped.
    std::string why;
    std::string summary;
    /// What Claude did not see, such as pictures.
    std::string unseen;
    std::vector<ReviewProblem> problems;
    /// Comments that the person changes and sends, or not.
    std::vector<ReviewProblem> draft;
    /// They go to the server now.
    bool isSending = false;
    /// How many of them are there.
    int sent = 0;
    /// Why the others are not.
    std::string sendProblem;
    /// The person was told about a new commit after it.
    bool isAnswered = false;
    int64_t when = 0;
    /// The id of the account that pays.
    std::string account;
    /// Times that another window began it anew, because the one before was gone.
    int restarts = 0;
    PullMerge merge;
};
const char* NameOf(MergeState state);
Json ToJson(const PullReview& review);
PullReview ReviewFrom(const Json& json);

/// What only one window does at a time, for as long as it lives. Windows lets go of it when the editor ends, however it ends. Its
/// folder goes with it.
class ReviewPlace {
public:
    ReviewPlace(const std::filesystem::path& store, const std::string& id);
    ~ReviewPlace();
    ReviewPlace(const ReviewPlace&) = delete;
    ReviewPlace& operator=(const ReviewPlace&) = delete;
    bool IsMine() const { return m_turn->IsMine(); }
    const std::filesystem::path& Folder() const { return m_folder; }

private:
    std::filesystem::path m_folder;
    std::unique_ptr<FileTurn> m_turn;
};
/// Removes the folders of editors that crashed, on another thread.
void SweepReviews(const std::filesystem::path& store);

/// Claude Code looks at one commit of a pull request, with tools that only read what the editor put in its folder, and answers in a
/// fixed form. Whatever else happens is a failure, and never a clean review.
class ReviewWork {
public:
    /// `claude` says which program, account and model, and `account` is the id of the one that pays.
    ReviewWork(ForgePrograms programs, PullRequest pull, PullReview review, std::shared_ptr<ReviewPlace> place, ClaudeStart claude, std::string account);
    ~ReviewWork();
    /// Goes on with it. True when it ended and Result() says how. Call once per frame.
    bool Update(App& app, double now);
    /// The person does not want it any more.
    void Stop();
    const PullReview& Result() const { return m_review; }
    /// What it does now, for people.
    const std::string& Step() const { return m_step; }

private:
    /// What the servers gave for it.
    struct Material {
        PullContent content;
        /// The person looks at another commit than the one of now.
        bool isOther = false;
        std::string problem;
        /// All the files of the commit are in the folder.
        bool hasFiles = false;
    };
    /// If a tool that reads stays in the folder of the review.
    bool StaysInside(const std::string& tool, const Json& input) const;
    static Material Prepare(const ForgePrograms& programs, const PullRequest& pull, const ReviewPlace& place);
    void End(ReviewState state, std::string why = {});
    void Begin(Material material);
    void Take(App& app, const Json& message);
    void TakeResult(const App& app, const Json& result);

    ForgePrograms m_programs;
    PullRequest m_pull;
    PullReview m_review;
    std::shared_ptr<ReviewPlace> m_place;
    ClaudeStart m_start;
    std::string m_account;
    Later<Material> m_preparing;
    PullContent m_content;
    ClaudeLink m_claude;
    std::string m_step;
    double m_giveUp = 0;
    bool m_isAsked = false;
    bool m_isLimited = false;
    bool m_isStopped = false;
    bool m_hasEnded = false;
};

} // namespace next

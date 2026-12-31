#pragma once
#include "platform/later.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// One file in the state of the repository.
struct GitChange {
    bool operator==(const GitChange&) const = default;

    /// From the root of the repository, with "/".
    std::string path;
    /// Name before, for one that was renamed.
    std::string from;
    /// Letter of git: M, A, D, R, C, U for a conflict and ? for one that git does not know yet.
    char status = 'M';
    bool isStaged = false;
    /// Which text the last commit and the index have of it, as git names them. Empty for one that git does not know.
    std::string committed;
    std::string indexed;
};

struct GitCommit {
    std::string hash;
    std::vector<std::string> parents;
    std::vector<std::string> refs;
    bool isHead = false;
    std::string subject;
    std::string author;
    std::string when;
};

struct GitState {
    bool operator==(const GitState&) const = default;

    /// Empty when the folder is in no repository.
    std::filesystem::path root;
    /// Name of the branch, or the start of the commit when there is none.
    std::string branch;
    /// The whole name of the last commit, empty when there is none yet.
    std::string commit;
    /// Commits that only this side or only the other one has.
    int ahead = 0;
    int behind = 0;
    bool hasUpstream = false;
    std::vector<GitChange> changes;
    /// For each folder with changes inside, from the root with "/": the letter that it shows, U before M before ? and A.
    std::map<std::string, char, std::less<>> folders;
    /// What git ignores, from the root with "/": files, and folders that it ignores whole. Sorted.
    std::vector<std::string> ignored;
};

/// The repository of the open folder, through the program git. Nothing here waits: the work runs on other threads and
/// its result is taken by Update.
class Git {
public:
    void Open(const std::filesystem::path& folder);
    /// Looks at the repository again now and then. Call once per frame.
    void Update(double now);
    /// Looks again as soon as it can.
    void Refresh() { m_nextLook = 0; }
    /// The first look at the folder is over, so IsRepository tells the truth.
    bool HasLooked() const { return m_hasLooked || m_folder.empty(); }

    bool IsRepository() const { return !m_state.root.empty(); }
    const GitState& State() const { return m_state; }
    /// Relative path from repository root using "/", or empty if outside.
    std::string RelativePath(const std::filesystem::path& file) const;
    /// Reads a blob at `spec` (e.g. "HEAD:src/main.cpp" or ":src/main.cpp"), nullopt if absent.
    /// One of more than `most` bytes comes back cut, but still longer than `most`. 0 is without a limit.
    static std::optional<std::string> ShowFile(const std::filesystem::path& root, const std::string& spec, size_t most = 0);
    /// The letter of a file by its whole path, 0 when it has no change.
    char StatusOf(const std::filesystem::path& file) const;
    /// What the explorer shows of a file or a folder by its whole path: the letter of its change, the strongest one
    /// inside a folder, ! for what git ignores, and 0 for nothing.
    char MarkOf(const std::filesystem::path& path) const;

    // Each one runs git and then looks again. Problem() says what went wrong with the last one.
    void Stage(const std::vector<std::string>& paths);
    void Unstage(const std::vector<std::string>& paths);
    /// Takes back the changes of these files. One that git does not know goes to the Recycle Bin by who calls this.
    void Discard(const std::vector<std::string>& paths);
    void Commit(const std::string& message);
    void SwitchBranch(const std::string& name);
    void CreateBranch(const std::string& name);
    /// Brings the commits of the remote and moves the branch forward to them. It never merges or rebases: when both sides have commits,
    /// or a change here is in the way, Problem() says so and no file changes. Each of the two halves is ended when it takes longer than this.
    void Pull(double mostMinutes);
    /// Only while the commits come: a branch that is half joined would be left broken.
    void StopPull();
    bool IsFetching() const { return m_fetching.IsWorking(); }
    static std::vector<std::string> Branches(const std::filesystem::path& root);
    /// The commits of all branches, or those of one file, also under the names that it had before.
    static std::vector<GitCommit> History(const std::filesystem::path& root, const std::string& path = "", int limit = 40);
    static std::vector<GitChange> CommitFiles(const std::filesystem::path& root, const std::string& hash);
    bool IsWorking() const { return m_action.IsWorking(); }
    const std::string& Problem() const { return m_problem; }
    /// How many of them ended. Another number means that branches and commits can be others.
    int Ended() const { return m_ended; }

private:
    /// The first half of a pull.
    struct Fetched {
        std::string problem;
        /// The branch that was active when it began, and the one of the remote that it follows. Whole names.
        std::string branch;
        std::string upstream;
    };
    static Fetched Fetch(const std::filesystem::path& root, std::chrono::duration<double> most, const std::atomic<bool>& stops);
    static std::string Join(const std::filesystem::path& root, const Fetched& fetched, std::chrono::duration<double> most);
    void Run(std::vector<std::string> arguments, std::string input = {});

    std::filesystem::path m_folder;
    GitState m_state;
    Later<GitState> m_looking;
    Later<std::string> m_action;
    Later<Fetched> m_fetching;
    std::shared_ptr<std::atomic<bool>> m_stops;
    std::chrono::duration<double> m_mostOfPull{};
    std::string m_problem;
    int m_ended = 0;
    bool m_hasLooked = false;
    double m_nextLook = 0;
};

} // namespace next

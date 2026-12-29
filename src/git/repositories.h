#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// The main repository of the open folder or one of its submodules, and what a push of it would send.
struct Repository {
    bool operator==(const Repository&) const = default;

    /// Path of a submodule from the main repository, with "/", and the folder name of the main one.
    std::string name;
    std::filesystem::path root;
    /// 0 for the main one, 1 for its submodules, and so on.
    int depth = 0;
    /// Which one of the list holds this one as a submodule, -1 for the main one.
    int holder = -1;
    /// Empty outside of a branch.
    std::string branch;
    /// Where git pushes the branch: the name of the remote and the whole name of the branch there. Empty when git does not know.
    std::string remote;
    std::string target;
    /// Commits that the remote does not have.
    int unsent = 0;
    /// The first files that are not committed, and how many there are.
    std::vector<std::string> uncommitted;
    size_t uncommittedCount = 0;
    /// Why its commits cannot go as they are, for the person to decide. Empty when nothing is in the way.
    std::string problem;

    /// "origin/main"
    std::string Destination() const;
};

/// "3 commits"
std::string Counted(size_t count, const char* one);
/// The repositories below this root in the order of a push: the deepest first, and the main one last. Only what this computer
/// knows of the remotes: nothing goes over the network. Runs git, so not on the thread of the window.
std::vector<Repository> FindRepositories(const std::filesystem::path& root);
/// Variables for a git that never waits for a window or a terminal. The ssh of the editor still asks through its vault, unless
/// `isSilent`. The own ones, as "NAME=value", take the place of those with the same name.
std::wstring QuietGit(bool isSilent = false, const std::vector<std::wstring>& own = {});

} // namespace next

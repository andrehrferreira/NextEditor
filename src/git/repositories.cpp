#include "git/repositories.h"
#include "git/askpass.h"
#include "platform/files.h"
#include "platform/places.h"
#include "platform/process.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <numeric>
#include <optional>
#include <string_view>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr size_t kListedFiles = 5;
/// Submodules of submodules. More than this is a mistake of links between folders.
constexpr int kDeepest = 10;
constexpr std::string_view kBranches = "refs/heads/", kRemotes = "refs/remotes/";

std::string_view FirstLine(std::string_view text) {
    text = text.substr(0, text.find('\n'));
    return text.ends_with('\r') ? text.substr(0, text.size() - 1) : text;
}

std::vector<std::string> Split(std::string_view text, char mark) {
    std::vector<std::string> parts;
    while (!text.empty()) {
        const size_t end = std::min(text.find(mark), text.size());
        parts.emplace_back(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return parts;
}

int NumberIn(std::string_view text) {
    int number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
}

class Reader {
public:
    Reader() : m_git(FindGit()), m_variables(QuietGit()) {}

    std::vector<Repository> Read(const fs::path& root) {
        if (!m_git.empty()) Add(root, "", 0, -1);
        return std::move(m_found);
    }

private:
    ProgramResult Run(const fs::path& root, std::vector<std::string> arguments) const {
        // Only looking runs no program that the folder itself names, which core.fsmonitor can do.
        arguments.insert(arguments.begin(), {"--no-optional-locks", "-c", "core.fsmonitor=false"});
        return RunProgram(m_git, arguments, root, {}, m_variables);
    }

    /// What git printed, nothing when it failed.
    std::optional<std::string> Ask(const fs::path& root, std::vector<std::string> arguments) const {
        ProgramResult result = Run(root, std::move(arguments));
        if (!result.started || result.code) return {};
        return std::move(result.output);
    }

    void Add(const fs::path& root, const std::string& path, int depth, int holder) {
        const int own = static_cast<int>(m_found.size());
        Repository repository;
        repository.name = path.empty() ? PathText(root.filename()) : path;
        repository.root = root, repository.depth = depth, repository.holder = holder;
        Look(repository);
        m_found.push_back(std::move(repository));
        std::error_code problem;
        if (depth == kDeepest || !fs::is_regular_file(root / ".gitmodules", problem)) return;
        for (const std::string& entry : Split(Ask(root, {"config", "-z", "--file", ".gitmodules", "--get-regexp", R"(^submodule\..*\.path$)"}).value_or(""), '\0')) {
            const size_t name = entry.find('\n'); // its name, a line break and the path
            const fs::path folder = name == std::string::npos ? fs::path() : PathFrom(entry.substr(name + 1)).lexically_normal();
            if (folder.empty() || folder.has_root_path() || *folder.begin() == L".." || *folder.begin() == L".") continue; // git takes no such path either
            if (fs::exists(root / folder / ".git", problem)) Add(root / folder, path.empty() ? PathText(folder) : path + "/" + PathText(folder), depth + 1, own);
        }
    }

    void Look(Repository& repository) const {
        // A submodule tells about its own files. Here only another revision of it counts.
        const ProgramResult status = Run(repository.root, {"status", "--porcelain=v2", "--branch", "-z", "--untracked-files=normal", "--ignore-submodules=dirty"});
        if (!status.started || status.code) {
            repository.problem = "git cannot read it: " + std::string(FirstLine(status.errors));
            return;
        }
        bool hasCommits = true, isName = false;
        for (const std::string& line : Split(status.output, '\0')) {
            if (std::exchange(isName, false) || line.empty()) continue; // the name before of a renamed file
            if (line == "# branch.oid (initial)") hasCommits = false;
            else if (line.starts_with("# branch.head ")) repository.branch = line.substr(14);
            if (line[0] == '#') continue;
            const int fields = line[0] == '1' ? 8 : line[0] == '2' ? 9 : line[0] == 'u' ? 10 : 1; // before the path, which can have spaces
            size_t from = 0;
            for (int i = 0; i < fields; ++i) from = line.find(' ', from) + 1;
            if (++repository.uncommittedCount <= kListedFiles) repository.uncommitted.push_back(line.substr(from));
            isName = line[0] == '2';
        }
        if (repository.branch == "(detached)") repository.branch.clear();
        if (hasCommits) FindUnsent(repository);
    }

    void FindUnsent(Repository& repository) const {
        const std::string branch = repository.branch.empty() ? "" : std::string(kBranches) + repository.branch;
        std::vector<std::string> parts;
        // All of it in one call, because each git is a program that has to start, and on a busy computer that is most of the time.
        if (!branch.empty()) parts = Split(Ask(repository.root, {"for-each-ref", "--format=%(push)%0a%(push:remotename)%0a%(push:remoteref)%0a%(upstream)%0a%(push:track,nobracket)", branch}).value_or(""), '\n');
        parts.resize(5);
        const std::string &push = parts[0], &upstream = parts[3], &apart = parts[4]; // "ahead 1, behind 2", "gone", or nothing when they are the same
        if (!push.empty() && apart != "gone") {
            repository.remote = parts[1];
            const std::string prefix = std::string(kRemotes) + repository.remote + "/";
            repository.target = !parts[2].empty() ? parts[2] : push.starts_with(prefix) ? std::string(kBranches) + push.substr(prefix.size()) : push;
            const auto after = [&](std::string_view word) { return apart.contains(word) ? NumberIn(std::string_view(apart).substr(apart.find(word) + word.size())) : 0; };
            repository.unsent = after("ahead ");
            const int others = repository.unsent ? after("behind ") : 0;
            if (others) repository.problem = std::format("{} has {} that {} not here. Pull first", repository.Destination(), Counted(static_cast<size_t>(others), "commit"), others == 1 ? "is" : "are");
            return;
        }
        repository.unsent = NumberIn(Ask(repository.root, {"rev-list", "--count", "HEAD", "--not", "--remotes"}).value_or(""));
        if (!repository.unsent) return;
        const std::string commits = Counted(static_cast<size_t>(repository.unsent), "commit");
        const auto shortOf = [](const std::string& name) { return name.starts_with(kRemotes) ? name.substr(kRemotes.size()) : name; };
        if (Ask(repository.root, {"remote"}).value_or("").empty()) repository.problem = "it has no remote, so its commits exist only on this computer";
        else if (branch.empty()) repository.problem = std::format("it is outside of a branch (detached HEAD), with {} that no branch of the remote has. Put them in a branch first", commits);
        else if (!push.empty()) repository.problem = std::format("the branch {} follows {}, which the remote does not have any more", repository.branch, shortOf(push));
        else if (!upstream.empty()) repository.problem = std::format("the branch {} follows {}, of another name, and git does not know which one should get its {}", repository.branch, shortOf(upstream), commits);
        else repository.problem = std::format("the branch {} has no upstream, so git does not know where its {} go. Once: git push -u <remote> {}", repository.branch, commits, repository.branch);
    }

    fs::path m_git;
    std::wstring m_variables;
    std::vector<Repository> m_found;
};

} // namespace

std::string Repository::Destination() const { return remote + "/" + (target.starts_with(kBranches) ? target.substr(kBranches.size()) : target); }

std::string Counted(size_t count, const char* one) { return std::format("{} {}{}", count, one, count == 1 ? "" : "s"); }

std::vector<Repository> FindRepositories(const fs::path& root) {
    const std::vector<Repository> found = Reader().Read(root);
    std::vector<size_t> order(found.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::ranges::stable_sort(order, std::ranges::greater(), [&](size_t each) { return found[each].depth; });
    std::vector<Repository> sorted;
    for (const size_t each : order) {
        sorted.push_back(found[each]);
        if (int& holder = sorted.back().holder; holder >= 0) holder = static_cast<int>(std::ranges::find(order, static_cast<size_t>(holder)) - order.begin());
    }
    return sorted;
}

std::wstring QuietGit(bool isSilent, const std::vector<std::wstring>& own) {
    // Those of a git that started the editor, such as one in a hook, would send every command to its own repository.
    std::vector<std::wstring> without = {L"GIT_DIR", L"GIT_WORK_TREE", L"GIT_INDEX_FILE", L"GIT_PREFIX", L"GIT_TERMINAL_PROMPT", L"GIT_ASKPASS", L"GCM_INTERACTIVE", L"LANGUAGE"};
    std::vector<std::wstring> more = {L"GIT_TERMINAL_PROMPT=0", L"GIT_ASKPASS=", L"GCM_INTERACTIVE=never", L"LANGUAGE=en"}; // what git says is read here
    if (isSilent) without.insert(without.end(), {askpass::kPipeVariable, askpass::kTokenVariable}); // without them nextaskpass asks nobody and says so
    // An empty one is the choice of the person too, so it counts as set.
    const std::vector<std::string> all = AllVariables();
    const auto isAskpass = [](const std::string& line) { return std::ranges::starts_with(line, std::string_view("SSH_ASKPASS="), [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; }); };
    if (std::ranges::none_of(all, isAskpass)) {
        without.insert(without.end(), {L"SSH_ASKPASS", L"SSH_ASKPASS_REQUIRE"});
        more.insert(more.end(), {L"SSH_ASKPASS=false", L"SSH_ASKPASS_REQUIRE=force"}); // the program "false", which answers nothing
    }
    for (const std::wstring& each : own) without.push_back(each.substr(0, each.find(L'='))), more.push_back(each);
    return VariablesWith(without, more);
}

} // namespace next

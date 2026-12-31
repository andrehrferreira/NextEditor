#include "git/git.h"
#include "git/repositories.h"
#include "platform/files.h"
#include "platform/process.h"
#include <algorithm>
#include <charconv>
#include <limits>
#include <format>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr double kLookEvery = 2;
/// While git looks. A Refresh in that time puts 0 here, and so is not lost.
constexpr double kAfterThisLook = std::numeric_limits<double>::infinity();
constexpr size_t kShortCommit = 7;
constexpr auto kReadEvery = std::chrono::milliseconds(20);
/// Of what a pull that failed said, the end.
constexpr size_t kMostOfFailure = 2000;
/// Files that a message names. It counts the others.
constexpr size_t kNamedFiles = 3;

/// The paths of an action come through its input, so that their number and their letters do not matter.
const std::vector<std::string> kPathsFromInput = {"--pathspec-from-file=-", "--pathspec-file-nul"};

std::string_view Trimmed(std::string_view text) {
    constexpr std::string_view kSpaces = " \t\r\n";
    const size_t first = text.find_first_not_of(kSpaces);
    return first == std::string_view::npos ? std::string_view() : text.substr(first, text.find_last_not_of(kSpaces) - first + 1);
}

/// Cuts the text up to the mark off its start, and the mark with it.
std::string_view CutTo(std::string_view& text, char mark) {
    const size_t end = std::min(text.find(mark), text.size());
    const std::string_view part = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    return part;
}

int NumberIn(std::string_view text) {
    int number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
}

void ReadHeader(GitState& state, std::string_view line) {
    const std::string_view name = CutTo(line, ' ');
    if (name == "branch.oid") state.commit = line == "(initial)" ? "" : line;
    else if (name == "branch.head") state.branch = line == "(detached)" ? state.commit.substr(0, kShortCommit) : std::string(line);
    else if (name == "branch.upstream") state.hasUpstream = true;
    else if (name == "branch.ab") {
        const std::string_view ahead = CutTo(line, ' ');
        state.ahead = NumberIn(ahead.substr(1)), state.behind = NumberIn(line.substr(1)); // "+2 -1"
    }
}

void AddChange(GitState& state, char status, bool isStaged, std::string_view path, std::string_view from, std::string_view committed = {}, std::string_view indexed = {}) {
    if (status == '.') return;
    const bool isMoved = status == 'R' || status == 'C';
    state.changes.push_back({std::string(path), isMoved ? std::string(from) : "", status == 'T' ? 'M' : status, isStaged, std::string(committed), std::string(indexed)}); // T is another type, such as a link
}

/// Of the changes inside a folder, the one that it shows: a conflict, then a change, then a new file.
int Weight(char status) { return status == 'U' ? 3 : status == '?' || status == 'A' ? 1 : 2; }

void MarkFolders(GitState& state) {
    for (const GitChange& change : state.changes) {
        const char shown = Weight(change.status) == 2 ? 'M' : change.status;
        for (size_t slash = change.path.find('/'); slash != std::string::npos; slash = change.path.find('/', slash + 1)) {
            char& folder = state.folders.try_emplace(change.path.substr(0, slash), shown).first->second;
            if (Weight(shown) > Weight(folder)) folder = shown;
        }
    }
}

/// @ref git-status(1), "Porcelain Format Version 2"
void ReadStatus(GitState& state, std::string_view text) {
    while (!text.empty()) {
        std::string_view line = CutTo(text, '\0');
        const std::string_view kind = CutTo(line, ' ');
        if (kind == "#") ReadHeader(state, line);
        else if (kind == "?") AddChange(state, '?', false, line, {});
        else if (kind == "!") state.ignored.emplace_back(line.ends_with('/') ? line.substr(0, line.size() - 1) : line);
        else if (kind == "1" || kind == "2" || kind == "u") {
            const std::string_view status = CutTo(line, ' ');
            for (int i = 0; i < 4; ++i) CutTo(line, ' '); // what it is in a submodule, and the kinds of file
            const std::string_view committed = CutTo(line, ' '), indexed = CutTo(line, ' ');
            for (int i = kind == "1" ? 0 : kind == "2" ? 1 : 2; i > 0; --i) CutTo(line, ' '); // the rest before the path, which can have spaces
            const std::string_view from = kind == "2" ? CutTo(text, '\0') : std::string_view();
            if (status.size() != 2) continue;
            if (kind == "u") AddChange(state, 'U', false, line, {});
            else AddChange(state, status[0], true, line, from, committed, indexed), AddChange(state, status[1], false, line, from, committed, indexed);
        }
    }
    std::ranges::sort(state.changes, {}, [](const GitChange& change) { return std::tie(change.path, change.isStaged); });
    std::ranges::sort(state.ignored);
    MarkFolders(state);
}

/// Git follows links and has its own spelling of the drive. The same folder as the person opened it is better, because the
/// paths of the documents start with it.
fs::path AsOpened(const fs::path& folder, const fs::path& root) {
    std::error_code problem;
    for (fs::path each = folder; !each.empty(); each = each.parent_path()) {
        if (fs::equivalent(each, root, problem)) return each;
        if (each == each.parent_path()) break;
    }
    return root;
}

GitState Look(const fs::path& folder) {
    GitState state;
    const fs::path git = FindGit();
    if (git.empty()) return state;
    const ProgramResult root = RunProgram(git, {"rev-parse", "--show-toplevel"}, folder);
    if (!root.started || root.code) return state;
    state.root = AsOpened(folder, PathFrom(std::string(Trimmed(root.output))));
    // Only looking at a folder runs no program that the folder itself names, which core.fsmonitor can do.
    const ProgramResult status = RunProgram(git, {"--no-optional-locks", "-c", "core.fsmonitor=false", "status", "--porcelain=v2", "--branch", "-z", "--untracked-files=all", "--ignored=matching"}, folder);
    if (status.started && !status.code) ReadStatus(state, status.output);
    return state;
}

/// What git says to a question, nothing when it could not answer. An answer of more than `most` bytes is cut some way after them, 0 is all of it.
std::optional<std::string> Ask(const fs::path& root, std::vector<std::string> arguments, size_t most = 0) {
    const fs::path git = root.empty() ? fs::path() : FindGit();
    if (git.empty()) return {};
    arguments.insert(arguments.begin(), "--no-optional-locks");
    ProgramResult result = RunProgram(git, arguments, root, {}, {}, most);
    if (!result.started || (result.code && !result.isTooLong)) return {};
    return std::move(result.output);
}

/// Runs a git that can wait for the network or for a hook, until it ends, it takes too long or somebody stops it. Returns why it
/// did not work, empty when it did.
std::string RunFor(const fs::path& root, const std::vector<std::string>& arguments, std::chrono::duration<double> most, const std::atomic<bool>* stops, const char* late) {
    const fs::path git = FindGit();
    if (git.empty()) return "Git was not found on this computer";
    ChildProcess process;
    if (!process.StartWithChildren(git, arguments, root, QuietGit())) return "Git could not be started";
    process.SendAllAndClose("");
    const auto start = std::chrono::steady_clock::now();
    std::string said;
    for (bool isRunning = true; isRunning;) {
        isRunning = process.IsRunning(); // before the reading, so that its last lines are not lost
        for (const std::string& line : process.ReadLines()) said.append(line) += '\n';
        if (said.size() > 2 * kMostOfFailure) said.erase(0, said.find('\n', said.size() - kMostOfFailure) + 1);
        if (stops && *stops) return "The pull was stopped. No file was changed";
        if (!isRunning) break;
        if (std::chrono::steady_clock::now() - start > most) return std::format("The pull was ended because it took longer than {:.3g} minutes. {}", most.count() / 60, late);
        std::this_thread::sleep_for(kReadEvery);
    }
    const unsigned long code = process.ExitCode();
    if (!code) return "";
    const std::string_view reason = Trimmed(said);
    return reason.empty() ? "Git ended with code " + std::to_string(code) : std::string(reason);
}

/// Why a branch that both sides moved on is not joined, empty when only one of them has commits.
std::string BothMoved(const fs::path& root, const std::string& upstream) {
    const std::string said = Ask(root, {"rev-list", "--left-right", "--count", "HEAD..." + upstream}).value_or("");
    std::string_view counts = Trimmed(said);
    const auto here = static_cast<size_t>(NumberIn(CutTo(counts, '\t'))), there = static_cast<size_t>(NumberIn(counts));
    if (!here || !there) return "";
    constexpr std::string_view kRemotes = "refs/remotes/";
    const std::string_view name = std::string_view(upstream).substr(upstream.starts_with(kRemotes) ? kRemotes.size() : 0);
    return std::format("Both sides have new commits: {} here and {} on {}. They were not joined and no file was changed. Merge or rebase in the terminal", here, there, name);
}

/// The changes here that are in no commit and that the new commits would write over, for the person to read. Empty when there are none.
std::string InTheWay(const fs::path& root, const std::string& upstream) {
    const std::string coming = Ask(root, {"diff", "--name-only", "--no-renames", "-z", "HEAD", upstream}).value_or("");
    std::vector<std::string> paths;
    for (std::string_view text = coming; !text.empty();) paths.emplace_back(CutTo(text, '\0'));
    std::vector<std::string> files;
    for (const GitChange& change : Look(root).changes)
        for (const std::string& path : {change.path, change.from})
            if (!path.empty() && std::ranges::contains(paths, path) && !std::ranges::contains(files, path)) files.push_back(path);
    if (files.empty()) return "";
    std::string names;
    for (size_t i = 0; i < std::min(files.size(), kNamedFiles); ++i) names += (i ? ", " : "") + files[i];
    if (files.size() > kNamedFiles) names += std::format(" and {} more", files.size() - kNamedFiles);
    return std::format("The new commits change files that have changes here which are in no commit: {}. No file was changed. Commit or discard them, and pull again", names);
}

/// A path inside of the repository, from its root. Not one that only begins with two dots.
bool IsInside(std::string_view relative) { return !relative.empty() && relative != "." && relative != ".." && !relative.starts_with("../"); }

/// What the action says about its failure, empty when it worked.
std::string Act(const fs::path& root, const std::vector<std::string>& arguments, const std::string& input) {
    const fs::path git = FindGit();
    if (git.empty()) return "Git was not found on this computer";
    const ProgramResult result = RunProgram(git, arguments, root, input);
    if (!result.started) return "Git could not be started";
    if (!result.code) return "";
    std::string_view said = Trimmed(result.errors);
    if (said.empty()) said = Trimmed(result.output); // where it says that there is nothing to commit
    return said.empty() ? "Git ended with code " + std::to_string(result.code) : std::string(said);
}

std::vector<std::string> WithPaths(std::vector<std::string> arguments) {
    arguments.insert(arguments.begin(), "--literal-pathspecs"); // a * in a name is only a letter
    arguments.insert(arguments.end(), kPathsFromInput.begin(), kPathsFromInput.end());
    return arguments;
}

std::string Joined(const std::vector<std::string>& paths) {
    std::string text;
    for (const std::string& path : paths) text.append(path) += '\0';
    return text;
}

} // namespace

void Git::Open(const fs::path& folder) {
    m_folder = folder;
    m_state = {};
    m_problem.clear();
    m_looking.Drop();
    m_action.Drop();
    StopPull();
    m_fetching.Drop();
    m_hasLooked = false;
    m_nextLook = 0;
}

void Git::Update(double now) {
    if (m_folder.empty()) return;
    if (std::optional<std::string> problem = m_action.Take()) {
        m_problem = std::move(*problem);
        m_looking.Drop(); // it may have looked before the action ended
        m_nextLook = 0;
        ++m_ended;
    } else if (!m_action.IsWorking()) {
        if (std::optional<Fetched> fetched = m_fetching.Take()) {
            m_problem = fetched->problem;
            ++m_ended; // the branches of the remote can be others, also when it failed later
            m_nextLook = 0;
            if (m_problem.empty()) m_action.Start([root = m_state.root, fetched = std::move(*fetched), most = m_mostOfPull] { return Join(root, fetched, most); });
        }
    }
    if (std::optional<GitState> state = m_looking.Take()) {
        m_state = std::move(*state);
        m_hasLooked = true;
        if (m_nextLook == kAfterThisLook) m_nextLook = now + kLookEvery;
    }
    if (now < m_nextLook || m_looking.IsWorking() || m_action.IsWorking()) return;
    m_nextLook = kAfterThisLook;
    m_looking.Start([folder = m_folder] { return Look(folder); });
}

std::string Git::RelativePath(const fs::path& file) const {
    if (!IsRepository()) return {};
    std::string relative = PathText(file.lexically_relative(m_state.root));
    if (!IsInside(relative)) relative.clear();
    return relative;
}

std::optional<std::string> Git::ShowFile(const fs::path& root, const std::string& spec, size_t most) {
    return Ask(root, {"cat-file", "blob", spec}, most);
}

char Git::StatusOf(const fs::path& file) const {
    if (m_state.changes.empty()) return 0;
    const std::string path = PathText(file.lexically_relative(m_state.root));
    const auto found = std::ranges::lower_bound(m_state.changes, path, {}, &GitChange::path); // the one that is not staged comes first
    return found != m_state.changes.end() && found->path == path ? found->status : '\0';
}

char Git::MarkOf(const fs::path& path) const {
    if (!IsRepository()) return 0;
    if (const char status = StatusOf(path)) return status;
    const std::string relative = PathText(path.lexically_relative(m_state.root));
    if (!IsInside(relative)) return 0;
    if (const auto folder = m_state.folders.find(relative); folder != m_state.folders.end()) return folder->second;
    // It, or a folder above it that git ignores whole.
    for (std::string_view each = relative;;) {
        if (std::ranges::binary_search(m_state.ignored, each)) return '!';
        const size_t slash = each.rfind('/');
        if (slash == std::string_view::npos) return 0;
        each = each.substr(0, slash);
    }
}

void Git::Stage(const std::vector<std::string>& paths) {
    if (!paths.empty()) Run(WithPaths({"add"}), Joined(paths));
}

void Git::Unstage(const std::vector<std::string>& paths) {
    if (paths.empty()) return; // without a path it would be all of them
    std::vector<std::string> all = paths;
    for (const GitChange& change : m_state.changes) // both names of a renamed one, or half of it would stay
        if (change.isStaged && change.status == 'R' && std::ranges::contains(paths, change.path)) all.push_back(change.from);
    Run(WithPaths({"reset", "--quiet"}), Joined(all));
}

void Git::Discard(const std::vector<std::string>& paths) {
    if (!paths.empty()) Run(WithPaths({"restore", "--worktree"}), Joined(paths));
}

void Git::Commit(const std::string& message) { Run({"commit", "--quiet", "-F", "-"}, message); }

void Git::SwitchBranch(const std::string& name) {
    if (!name.empty()) Run({"switch", name});
}

void Git::CreateBranch(const std::string& name) {
    if (!name.empty()) Run({"switch", "-c", name});
}

void Git::Pull(double mostMinutes) {
    if (!IsRepository() || m_action.IsWorking() || m_fetching.IsWorking()) return;
    m_problem.clear();
    m_mostOfPull = std::chrono::duration<double, std::ratio<60>>(mostMinutes);
    m_stops = std::make_shared<std::atomic<bool>>(false);
    m_fetching.Start([root = m_state.root, most = m_mostOfPull, stops = m_stops] { return Fetch(root, most, *stops); });
}

void Git::StopPull() {
    if (m_stops) *m_stops = true;
}

Git::Fetched Git::Fetch(const fs::path& root, std::chrono::duration<double> most, const std::atomic<bool>& stops) {
    Fetched fetched;
    fetched.branch = Trimmed(Ask(root, {"rev-parse", "--symbolic-full-name", "HEAD"}).value_or(""));
    fetched.upstream = Trimmed(Ask(root, {"rev-parse", "--symbolic-full-name", "@{upstream}"}).value_or(""));
    if (fetched.upstream.empty()) fetched.problem = "This branch follows none of a remote";
    // Its own cleaning up would go on after it, and be ended in the middle together with it.
    else fetched.problem = RunFor(root, {"-c", "gc.auto=0", "-c", "maintenance.auto=false", "fetch", "--quiet"}, most, &stops, "No file was changed");
    return fetched;
}

/// A pull from the repository itself, which needs no network. It only moves the branch forward: the installer of Git for Windows
/// writes in the settings that a pull merges, so what they say is not what the person asked for.
std::string Git::Join(const fs::path& root, const Fetched& fetched, std::chrono::duration<double> most) {
    if (Trimmed(Ask(root, {"rev-parse", "--symbolic-full-name", "HEAD"}).value_or("")) != fetched.branch) return "Another branch was opened while the commits came, so they were not joined to it";
    if (std::string problem = BothMoved(root, fetched.upstream); !problem.empty()) return problem;
    std::string problem = RunFor(root, {"-c", "gc.auto=0", "-c", "maintenance.auto=false", "pull", "--quiet", "--no-rebase", "--ff-only", ".", fetched.upstream}, most, nullptr, "It was joining the commits: look at the files before you go on");
    if (problem.empty()) return "";
    std::string files = InTheWay(root, fetched.upstream);
    return files.empty() ? problem : files;
}

std::vector<std::string> Git::Branches(const fs::path& root) {
    std::vector<std::string> branches;
    const std::string said = Ask(root, {"for-each-ref", "--format=%(refname:lstrip=2)", "refs/heads"}).value_or("");
    for (std::string_view text = said; !text.empty();)
        if (const std::string_view line = Trimmed(CutTo(text, '\n')); !line.empty()) branches.emplace_back(line);
    return branches;
}

std::vector<GitCommit> Git::History(const fs::path& root, const std::string& path, int limit) {
    // Each field ends with a zero, as each commit does, so that no name and no subject can break it.
    std::vector<std::string> arguments = {"--literal-pathspecs", "-c", "i18n.logOutputEncoding=UTF-8", "log", "-z", "--no-show-signature", "-n", std::to_string(limit), "--format=%h%x00%p%x00%D%x00%s%x00%an%x00%cr"};
    if (path.empty()) arguments.insert(arguments.end(), {"--all", "--topo-order"});
    else arguments.insert(arguments.end(), {"--follow", "--", path}); // also under the names that it had before
    std::vector<GitCommit> commits;
    const std::string said = Ask(root, std::move(arguments)).value_or("");
    for (std::string_view text = said; !text.empty();) {
        GitCommit commit;
        commit.hash = CutTo(text, '\0');
        std::string_view parents = CutTo(text, '\0'), refs = CutTo(text, '\0');
        commit.subject = CutTo(text, '\0'), commit.author = CutTo(text, '\0'), commit.when = CutTo(text, '\0');
        while (!parents.empty()) commit.parents.emplace_back(CutTo(parents, ' '));
        while (!refs.empty()) {
            const size_t end = refs.find(", "); // the name of a branch can have a comma, but no space
            std::string_view ref = refs.substr(0, end);
            refs.remove_prefix(end == std::string_view::npos ? refs.size() : end + 2);
            constexpr std::string_view kHead = "HEAD -> ";
            if (ref == "HEAD" || ref.starts_with(kHead)) commit.isHead = true, ref.remove_prefix(std::min(kHead.size(), ref.size()));
            if (!ref.empty()) commit.refs.emplace_back(ref);
        }
        commits.push_back(std::move(commit));
    }
    return commits;
}

std::vector<GitChange> Git::CommitFiles(const fs::path& root, const std::string& hash) {
    std::vector<GitChange> files;
    const std::string said = Ask(root, {"diff-tree", "--no-commit-id", "--name-status", "-r", "-z", "-M", "--root", "--diff-merges=first-parent", hash}).value_or("");
    for (std::string_view text = said; !text.empty();) {
        const std::string_view status = CutTo(text, '\0');
        if (status.empty()) break;
        GitChange change;
        change.status = status[0];
        if (change.status == 'R' || change.status == 'C') change.from = CutTo(text, '\0');
        change.path = CutTo(text, '\0');
        if (!change.path.empty()) files.push_back(std::move(change));
    }
    return files;
}

void Git::Run(std::vector<std::string> arguments, std::string input) {
    if (!IsRepository() || m_action.IsWorking()) return;
    m_problem.clear();
    m_action.Start([root = m_state.root, arguments = std::move(arguments), input = std::move(input)] { return Act(root, arguments, input); });
}

} // namespace next

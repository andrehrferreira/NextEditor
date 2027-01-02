#include "git/push_all.h"
#include "app/app.h"
#include "platform/host.h"
#include "platform/process.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kSource = "Git";
constexpr double kLookEvery = 5;
constexpr auto kReadEvery = std::chrono::milliseconds(20);
constexpr size_t kLinesOfFailure = 20;

const char* Would(bool isRehearsal, const char* did, const char* would) { return isRehearsal ? would : did; }

bool HasAny(const std::vector<std::string>& lines, std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(lines, [&](const std::string& line) { return std::ranges::any_of(words, [&](std::string_view word) { return line.contains(word); }); });
}

/// The first line with this in it, from there on.
std::string FromWord(const std::vector<std::string>& lines, std::string_view word) {
    for (const std::string& line : lines)
        if (const size_t at = line.find(word); at != std::string::npos) return line.substr(at);
    return "";
}

/// The person closed the question about the key, or was not there, or was not asked again. nextaskpass says it.
bool IsUnanswered(const std::vector<std::string>& lines) { return HasAny(lines, {"nextaskpass: the person did not answer", "nextaskpass: nobody answered", "nextaskpass: this program answers for NextEditor"}); }

/// The https address has no login here, or one that may not write. Git finds that out before the hooks run.
bool NeedsLogin(const std::vector<std::string>& lines) {
    std::vector<std::string> fatal;
    std::ranges::copy_if(lines, std::back_inserter(fatal), [](const std::string& line) { return line.starts_with("fatal: "); });
    return HasAny(fatal, {"could not read Username", "could not read Password", "Authentication failed", "terminal prompts disabled", "Cannot prompt because", "returned error: 401", "returned error: 403", "' not found"});
}

/// Why git did not send, from what it and the other programs said.
std::string ReasonOf(const std::vector<std::string>& lines, unsigned long code) {
    // @ref git-push(1), "OUTPUT": "! <from>:<to> <summary> (<reason>)", with tabs.
    for (const std::string& line : lines) {
        if (!line.starts_with("!\t")) continue;
        const std::string summary = line.substr(std::min(line.find('\t', 2), line.size() - 1) + 1);
        if (summary.contains("fetch first") || summary.contains("non-fast-forward") || summary.contains("stale info")) return "the remote has commits that are not here. Pull first; nothing was forced";
        const std::string said = FromWord(lines, "remote: ");
        return "the remote refused it: " + summary + (said.empty() ? "" : ". It said: " + said.substr(8));
    }
    if (auto line = std::ranges::find(lines, "not be found on any remote:"); line != lines.end()) { // their names come under it
        std::string names;
        for (++line; line != lines.end() && line->starts_with("  "); ++line) names += (names.empty() ? "" : ", ") + line->substr(2);
        return "it names a commit that no remote has, of " + names;
    }
    // Without a line for the branch, git had reached the remote and stopped by itself. What the hook printed is not a reason of git.
    if (HasAny(lines, {"error: failed to push some refs"})) return "the pre-push hook refused it";
    if (IsUnanswered(lines)) return "the passphrase of the SSH key was not given";
    if (const std::string denied = FromWord(lines, "Permission denied ("); !denied.empty()) return "the server did not accept the SSH key: " + denied;
    if (const std::string ssh = FromWord(lines, "ssh: "); !ssh.empty()) return ssh;
    if (const std::string fatal = FromWord(lines, "fatal: "); !fatal.empty()) return fatal.substr(7);
    if (const std::string error = FromWord(lines, "error: "); !error.empty()) return error.substr(7);
    return std::format("git ended with code {}", code);
}

/// The address without a name or a password in it.
std::string PlainAddress(const std::string& address) {
    const size_t start = address.find("://"), at = address.find('@'), path = start == std::string::npos ? start : address.find('/', start + 3);
    return start == std::string::npos || at == std::string::npos || at > path ? address : address.substr(0, start + 3) + address.substr(at + 1);
}

bool IsHttp(const std::string& address) { return address.starts_with("https://") || address.starts_with("http://"); }

/// The same repository of GitHub through ssh, nothing for another place.
std::string SshOf(const std::string& address) {
    constexpr std::string_view kGitHub = "https://github.com/";
    const std::string plain = PlainAddress(address);
    if (!plain.starts_with(kGitHub)) return "";
    std::string path = plain.substr(kGitHub.size());
    while (path.ends_with('/')) path.pop_back();
    if (path.ends_with(".git")) path.resize(path.size() - 4);
    const bool isRepository = std::ranges::count(path, '/') == 1 && !path.starts_with('/') && !path.ends_with('/');
    return isRepository ? "git@github.com:" + path + ".git" : "";
}

} // namespace

struct PushAll::Run {
    std::mutex mutex;
    PushReport report;
    /// What arrived since the window took it, for the log.
    std::vector<std::string> news;
    std::atomic<bool> stops = false;
    std::function<void()> wake;

    void Say(std::string line) {
        const std::scoped_lock lock(mutex);
        news.push_back(std::move(line));
        wake();
    }
};

namespace {

struct GitEnd {
    unsigned long code = 1;
    std::vector<std::string> lines;
};

/// The work of one push, on its own thread.
class Pusher {
public:
    explicit Pusher(PushAll::Run& run) : m_run(run), m_isRehearsal(run.report.isRehearsal), m_git(FindGit()) {}

    void Push(const fs::path& root) {
        {
            std::vector<PushStep> steps;
            for (Repository& each : FindRepositories(root)) steps.push_back({std::move(each), PushOutcome::Waiting, {}, {}});
            const std::scoped_lock lock(m_run.mutex);
            m_run.report.steps = std::move(steps);
        }
        std::vector<PushStep>& steps = m_run.report.steps; // only this thread changes the list, so reading it needs no lock
        std::vector<std::string> blockers(steps.size()); // the submodule that holds each one back
        for (size_t i = 0; i < steps.size(); ++i) {
            PushStep done = steps[i];
            Decide(done, blockers[i], i);
            const bool isInTheWay = done.outcome == PushOutcome::Failed;
            if (const int holder = done.repository.holder; holder >= 0 && blockers[static_cast<size_t>(holder)].empty()) blockers[static_cast<size_t>(holder)] = isInTheWay ? done.repository.name : blockers[i];
            Set(i, std::move(done));
        }
        const std::scoped_lock lock(m_run.mutex);
        m_run.report.isOver = true;
        m_run.wake();
    }

private:
    void Set(size_t index, PushStep step) {
        const std::scoped_lock lock(m_run.mutex);
        m_run.report.steps[index] = std::move(step);
        m_run.wake();
    }

    void Decide(PushStep& step, const std::string& blocker, size_t index) {
        const Repository& repository = step.repository;
        const auto end = [&](PushOutcome outcome, std::string text) { step.outcome = outcome, step.text = std::move(text); };
        if (m_run.stops) return end(PushOutcome::Stopped, "stopped before its turn");
        if (!repository.problem.empty()) return end(PushOutcome::Failed, "not sent: " + repository.problem);
        if (!repository.unsent) return end(PushOutcome::Nothing, "nothing to send");
        if (!blocker.empty()) return end(PushOutcome::Held, std::format("not sent, because its submodule {} was not", blocker));
        step.outcome = PushOutcome::Sending;
        Set(index, step);
        Send(step);
    }

    void Send(PushStep& step) {
        const Repository& repository = step.repository;
        m_run.Say(std::format("{} {} of {} to {}", Would(m_isRehearsal, "Sending", "Rehearsing"), Counted(static_cast<size_t>(repository.unsent), "commit"), repository.name, repository.Destination()));
        GitEnd end = Git(repository, {});
        std::string way, hint;
        if (end.code && !m_run.stops && NeedsLogin(end.lines)) {
            const std::string address = AddressOf(repository);
            if (const std::string ssh = SshOf(address); !ssh.empty()) {
                m_run.Say(std::format("{} has no login for {}, so it goes to {}", repository.name, PlainAddress(address), ssh));
                way = std::format(", by {} because git has no login for its https address", ssh);
                hint = std::format("git has no login that may write to {}, and {} did not work either: ", PlainAddress(address), ssh);
                end = Git(repository, ssh);
            } else if (IsHttp(address)) hint = std::format("git has no login that may write to {}. Push it once in the terminal to log in, or give it an ssh address with git remote set-url --push. It said: ", PlainAddress(address));
        }
        if (m_run.stops) step.outcome = PushOutcome::Stopped, step.text = "stopped in the middle. If the remote already had all of it, it stays there";
        else if (end.code) step.outcome = PushOutcome::Failed, step.text = "not sent: " + hint + ReasonOf(end.lines, end.code);
        else step.outcome = PushOutcome::Sent, step.text = std::format("{} {} {}{}", Counted(static_cast<size_t>(repository.unsent), "commit"), Would(m_isRehearsal, "went to", "would go to"), repository.Destination(), way);
        m_isSilent = m_isSilent || IsUnanswered(end.lines); // one question for all of them
        if (end.code) step.output.assign(end.lines.end() - static_cast<std::ptrdiff_t>(std::min(end.lines.size(), kLinesOfFailure)), end.lines.end());
    }

    /// Runs the push of one repository until it ends, also when that takes hours.
    GitEnd Git(const Repository& repository, const std::string& address) {
        std::vector<std::string> arguments;
        if (!address.empty()) { // for this push only. The empty one takes the configured ones off the list
            const std::string name = "remote." + repository.remote + ".pushurl=";
            arguments = {"-c", name, "-c", name + address};
        }
        if (const std::string ssh = AwakeSsh(repository); !ssh.empty()) arguments.insert(arguments.end(), {"-c", "core.sshCommand=" + ssh});
        // Another revision of a submodule than one of its remote is refused. A rehearsal sent none of them before.
        arguments.insert(arguments.end(), {"push", "--porcelain", m_isRehearsal ? "--recurse-submodules=no" : "--recurse-submodules=check"});
        if (m_isRehearsal) arguments.emplace_back("--dry-run");
        // The branch by its name on both sides, so that no setting of the repository adds others or a "+" to it.
        arguments.insert(arguments.end(), {"--", repository.remote, "refs/heads/" + repository.branch + ":" + repository.target});
        GitEnd end;
        ChildProcess git;
        if (m_git.empty() || !git.StartWithChildren(m_git, arguments, repository.root, QuietGit(m_isSilent))) {
            end.lines = {m_git.empty() ? "fatal: Git was not found on this computer" : "fatal: Git could not be started"};
            return end;
        }
        git.SendAllAndClose("");
        for (bool isRunning = true; isRunning;) {
            isRunning = git.IsRunning(); // before the reading, so that its last lines are not lost
            for (std::vector<std::string> lines = git.ReadLines(); !lines.empty(); lines = git.ReadLines())
                for (std::string& line : lines) m_run.Say(repository.name + ": " + line), end.lines.push_back(std::move(line));
            if (m_run.stops) return end;
            if (isRunning) std::this_thread::sleep_for(kReadEvery);
        }
        end.code = git.ExitCode();
        return end;
    }

    /// The ssh of the person, told to say something every half minute. Git connects before the hooks run, and a server
    /// closes a connection that is quiet for the minutes that they take. Empty when it is another program than ssh.
    std::string AwakeSsh(const Repository& repository) const {
#ifdef _WIN32
        for (const wchar_t* name : {L"GIT_SSH_COMMAND", L"GIT_SSH"})
            if (GetEnvironmentVariableW(name, nullptr, 0)) return "";
#else
        for (const char* name : {"GIT_SSH_COMMAND", "GIT_SSH"})
            if (const char* val = std::getenv(name); val && *val) return "";
#endif
        const ProgramResult said = RunProgram(m_git, {"config", "--get", "core.sshCommand"}, repository.root, {}, QuietGit());
        std::string command = said.started && !said.code ? said.output.substr(0, said.output.find_first_of("\r\n")) : "";
        if (command.empty()) command = "ssh";
        const bool isQuoted = command.front() == '"' || command.front() == '\'';
        const std::string program = isQuoted ? command.substr(1, command.find(command.front(), 1) - 1) : command.substr(0, command.find(' '));
        const std::string file = program.substr(program.find_last_of("/\\") + 1);
        return file == "ssh" || file == "ssh.exe" ? command + " -o ServerAliveInterval=30" : "";
    }

    std::string AddressOf(const Repository& repository) const {
        const ProgramResult said = RunProgram(m_git, {"remote", "get-url", "--push", repository.remote}, repository.root, {}, QuietGit());
        const std::string address = said.output.substr(0, said.output.find_first_of("\r\n"));
        return said.started && !said.code ? address : "";
    }

    PushAll::Run& m_run;
    const bool m_isRehearsal;
    const fs::path m_git;
    /// The person did not answer the question about the key, so it is not asked again.
    bool m_isSilent = false;
};

/// What the person is told when it is over: how many went, and which ones.
std::string SummaryOf(const PushReport& report) {
    size_t sent = 0, left = 0;
    bool isStopped = false;
    std::string sentNames, leftNames;
    for (const PushStep& step : report.steps) {
        if (step.outcome == PushOutcome::Nothing) continue;
        const bool isSent = step.outcome == PushOutcome::Sent;
        isStopped = isStopped || step.outcome == PushOutcome::Stopped;
        ++(isSent ? sent : left);
        std::string& names = isSent ? sentNames : leftNames;
        names += (names.empty() ? "" : ", ") + step.repository.name;
    }
    if (!sent && !left) return "Nothing to push";
    const std::string count = std::format("{} {}", sent == 1 ? "1 repository" : std::format("{} repositories", sent), Would(report.isRehearsal, "sent", "would be sent"));
    if (!left) return count + ": " + sentNames;
    std::string text = isStopped ? "The push was stopped" : std::format("{}, {} not", count, left);
    if (sent) text += std::format(". {}: {}", Would(report.isRehearsal, "Sent", "Would go"), sentNames);
    return text + std::format(". {}: {}", isStopped ? "Not finished" : Would(report.isRehearsal, "Not sent", "Would not go"), leftNames);
}

} // namespace

bool PushReport::IsGood() const {
    return isOver && std::ranges::all_of(steps, [](const PushStep& step) { return step.outcome == PushOutcome::Sent || step.outcome == PushOutcome::Nothing; });
}

const std::vector<Repository>& PushAll::Repositories() {
    m_isAsked = true;
    return m_repositories;
}

void PushAll::LookNow() {
    m_looking.Drop(); // it may have looked before what changed
    m_nextLook = 0, m_isAsked = true;
}

std::string PushAll::Start(App& app, bool isRehearsal) {
    if (IsRunning()) return "A push is running already";
    if (!app.git.IsRepository()) return "The open folder is in no git repository";
    m_run = std::make_shared<Run>();
    m_run->report.isRehearsal = isRehearsal;
    m_run->wake = [&host = app.host] { host.Wake(); };
    m_report = m_run->report;
    std::thread([run = m_run, root = app.git.State().root] { Pusher(*run).Push(root); }).detach();
    return "";
}

void PushAll::Stop() {
    if (m_run) m_run->stops = true;
}

void PushAll::Update(App& app, double now) {
    if (m_run) {
        std::vector<std::string> news;
        {
            const std::scoped_lock lock(m_run->mutex);
            news = std::exchange(m_run->news, {});
            m_report = m_run->report;
        }
        for (std::string& line : news) app.Log(LogLevel::Info, kSource, std::move(line));
        if (m_report.isOver) {
            m_run.reset();
            m_repositories.clear(); // what went is not offered again while git looks
            for (const PushStep& step : m_report.steps) {
                m_repositories.push_back(step.repository);
                if (step.outcome == PushOutcome::Sent && !m_report.isRehearsal) m_repositories.back().unsent = 0;
                if (step.outcome == PushOutcome::Failed || step.outcome == PushOutcome::Held) app.Log(LogLevel::Error, kSource, step.repository.name + ": " + step.text);
            }
            app.Notify(m_report.IsGood() ? LogLevel::Info : LogLevel::Warning, kSource, SummaryOf(m_report));
            app.git.Refresh();
            LookNow();
        }
    }
    if (const fs::path& root = app.git.State().root; root != m_lookedAt) {
        m_lookedAt = root;
        m_repositories.clear();
        m_looking.Drop();
        m_nextLook = 0;
    }
    if (std::optional<std::vector<Repository>> found = m_looking.Take()) m_repositories = std::move(*found), ++m_looks, m_nextLook = now + kLookEvery;
    if (m_lookedAt.empty() || !m_isAsked || now < m_nextLook || IsRunning() || m_looking.IsWorking()) return;
    m_isAsked = false;
    m_looking.Start([root = m_lookedAt] { return FindRepositories(root); });
}

} // namespace next

#include "pulls/forge.h"
#include "agent/claude_link.h"
#include "platform/files.h"
#include "platform/places.h"
#include "platform/process.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <format>
#include <iomanip>
#include <sstream>

namespace next {
namespace {

namespace fs = std::filesystem;

/// GitLab refuses a question that costs more than 250. Five projects cost about 140.
constexpr size_t kProjectsAtOnce = 5;
/// The question is an argument of a program, which Windows limits, and GitHub gives up a question that takes long.
constexpr size_t kRepositoriesAtOnce = 20;
/// Pages of 100 repositories to choose from, for each server.
constexpr int kMostPages = 5;
/// Part of the hourly limit of GitHub that is left for the person.
constexpr double kLeftForThePerson = 0.1;

constexpr const char* kGitHubFields = "number title url isDraft author{login} headRefName baseRefName headRefOid updatedAt mergeStateStatus commits(last:1){nodes{commit{statusCheckRollup{state}}}}";
constexpr const char* kGitLabFields = "iid title webUrl draft author{username} sourceBranch targetBranch diffHeadSha updatedAt detailedMergeStatus headPipeline{status}";

// ─── The programs ───────────────────────────────────────────────────────────

/// Where the installer puts a program, also when the editor was opened by a program that does not know the new PATH.
fs::path FindProgram(bool isGitLab) {
    const std::string command = isGitLab ? "glab" : "gh";
    if (const fs::path found = FindInPath(command); !found.empty()) return found;
    std::error_code problem;
    for (const char* name : {"ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"})
        if (const fs::path folder = PathFrom(Variable(name)); !folder.empty())
            for (const char* inside : {isGitLab ? "glab/glab.exe" : "GitHub CLI/gh.exe", isGitLab ? "Programs/glab/glab.exe" : "Programs/GitHub CLI/gh.exe"})
                if (const fs::path program = folder / inside; fs::is_regular_file(program, problem)) return program;
    // The folders of Linux, where programs have no ending in their names.
    if (!*kProgramEnding)
        for (const fs::path& folder : {HomeFolder() / ".local/bin", fs::path("/usr/local/bin"), fs::path("/snap/bin")})
            if (const fs::path program = folder / command; folder.is_absolute() && fs::is_regular_file(program, problem)) return program;
    return {};
}

/// Runs gh or glab. Not in the open folder, because both would take the repository of that one.
ProgramResult Run(const ForgePrograms& programs, bool isGitLab, std::vector<std::string> arguments) {
    fs::path program;
    if (!programs.isOff && programs.script.empty()) program = FindProgram(isGitLab);
    if (!programs.isOff && !programs.script.empty()) program = FindPython(), arguments.insert(arguments.begin(), {"-X", "utf8", PathText(programs.script), isGitLab ? "glab" : "gh"});
    if (program.empty()) return {};
    static const std::wstring variables = VariablesWith({L"GH_HOST", L"GH_REPO", L"GH_DEBUG", L"DEBUG", L"GH_FORCE_TTY", L"GITLAB_HOST", L"GL_HOST", L"GITLAB_REPO", L"GITLAB_GROUP", L"GLAB_DEBUG_HTTP"},
                                                        {L"GH_PROMPT_DISABLED=1", L"GH_NO_UPDATE_NOTIFIER=1", L"NO_PROMPT=1", L"GLAB_CHECK_UPDATE=false", L"NO_COLOR=1"});
    return RunProgram(program, arguments, program.parent_path(), {}, variables);
}

/// The first line that says something, for people.
std::string WhyFailed(const ProgramResult& result, bool isGitLab) {
    if (!result.started) return isGitLab ? "glab was not found on this computer" : "gh was not found on this computer";
    std::istringstream lines(result.errors.empty() ? result.output : result.errors);
    for (std::string line; std::getline(lines, line);) {
        const size_t from = line.find_first_not_of(" \t\r"), to = line.find_last_not_of(" \t\r");
        if (from != std::string::npos && std::ranges::any_of(line, [](unsigned char letter) { return std::isalnum(letter); })) return line.substr(from, std::min<size_t>(to - from + 1, 300));
    }
    return std::format("{} ended with code {}", isGitLab ? "glab" : "gh", result.code);
}

/// Asks the API of a server. The answer is null, with the reason, when it is not JSON.
Json Ask(const ForgePrograms& programs, const ForgeRepository& server, std::vector<std::string> what, std::string& problem) {
    what.insert(what.begin(), {"api", "--hostname", server.host});
    const ProgramResult result = Run(programs, server.isGitLab, std::move(what));
    Json answer = Json::parse(result.output, nullptr, false);
    // GraphQL gives what it could read also when one of the repositories is gone, and the program ends with a code then.
    if (!answer.is_discarded() && (!result.code || answer.contains("data"))) return answer;
    problem = WhyFailed(result, server.isGitLab);
    return {};
}

std::string Lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

/// The path of a project as one part of an address.
std::string Encoded(std::string_view path) {
    std::string text;
    for (const char letter : path)
        if (std::isalnum(static_cast<unsigned char>(letter)) || letter == '-' || letter == '_' || letter == '.') text += letter;
        else text += std::format("%{:02X}", static_cast<unsigned char>(letter));
    return text;
}

// ─── What they answer ───────────────────────────────────────────────────────

/// Seconds since 1970 of a time of UTC. The function of the C library for it has another name on each system.
int64_t SecondsOfUtc(const std::tm& time) {
    using namespace std::chrono;
    const sys_days day = year(time.tm_year + 1900) / month(static_cast<unsigned>(time.tm_mon + 1)) / std::chrono::day(static_cast<unsigned>(time.tm_mday));
    return duration_cast<seconds>(day.time_since_epoch() + hours(time.tm_hour) + minutes(time.tm_min) + seconds(time.tm_sec)).count();
}

/// A word that is not known yet counts as running, so that nothing is merged because of it.
PullChecks ChecksOf(const std::string& state) {
    if (state.empty() || state == "skipped") return PullChecks::None;
    if (state == "success") return PullChecks::Green;
    if (state == "failure" || state == "error" || state == "failed" || state == "canceled") return PullChecks::Red;
    return PullChecks::Running;
}

PullRequest PullOf(const Json& node, const ForgeRepository& repository) {
    PullRequest pull;
    pull.repository = repository;
    pull.title = TextOf(node, "title"), pull.updated = TextOf(node, "updatedAt");
    if (repository.isGitLab) {
        // GraphQL of GitLab gives this number as text.
        pull.number = std::atoi(TextOf(node, "iid").c_str());
        pull.url = TextOf(node, "webUrl"), pull.author = TextOf(PartOf(node, "author"), "username");
        pull.branch = TextOf(node, "sourceBranch"), pull.target = TextOf(node, "targetBranch"), pull.commit = TextOf(node, "diffHeadSha");
        pull.merge = Lower(TextOf(node, "detailedMergeStatus"));
        pull.checks = ChecksOf(Lower(TextOf(PartOf(node, "headPipeline"), "status")));
        return pull;
    }
    pull.number = static_cast<int>(NumberOf(node, "number"));
    pull.url = TextOf(node, "url"), pull.author = TextOf(PartOf(node, "author"), "login");
    pull.branch = TextOf(node, "headRefName"), pull.target = TextOf(node, "baseRefName"), pull.commit = TextOf(node, "headRefOid");
    pull.merge = Lower(TextOf(node, "mergeStateStatus"));
    if (const Json& commits = PartOf(PartOf(node, "commits"), "nodes"); commits.is_array() && !commits.empty())
        pull.checks = ChecksOf(Lower(TextOf(PartOf(PartOf(commits.front(), "commit"), "statusCheckRollup"), "state")));
    return pull;
}

/// A repository in a question of GraphQL. The names go in as JSON, so that none of them is part of the question.
std::string Within(const ForgeRepository& repository, const std::string& fields) {
    if (repository.isGitLab) return std::format("project(fullPath:{}){{{}}}", Json(repository.path).dump(), fields);
    const size_t slash = repository.path.find('/');
    return std::format("repository(owner:{},name:{}){{{}}}", Json(repository.path.substr(0, slash)).dump(), Json(slash == std::string::npos ? "" : repository.path.substr(slash + 1)).dump(), fields);
}

/// Asks one server about some repositories at once.
void ReadSome(const ForgePrograms& programs, const std::vector<ForgeRepository>& some, ForgeNews& news) {
    const bool isGitLab = some.front().isGitLab;
    const std::string list = isGitLab ? std::format("mergeRequests(state:opened,draft:false,sort:UPDATED_DESC,first:50){{nodes{{{}}}}}", kGitLabFields)
                                      : std::format("pullRequests(states:OPEN,first:50,orderBy:{{field:UPDATED_AT,direction:DESC}}){{nodes{{{}}}}}", kGitHubFields);
    std::string question = isGitLab ? "query{" : "query{rateLimit{limit remaining resetAt}";
    for (size_t i = 0; i < some.size(); ++i) question += std::format(" r{}:{}", i, Within(some[i], list));
    std::string problem;
    const Json answer = Ask(programs, some.front(), {"graphql", "-f", "query=" + question + "}"}, problem);
    const Json& data = PartOf(answer, "data");
    if (problem.empty() && !data.is_object()) problem = "The server did not understand the question of the editor";
    for (size_t i = 0; i < some.size(); ++i) {
        const Json& nodes = PartOf(PartOf(PartOf(data, std::format("r{}", i).c_str()), isGitLab ? "mergeRequests" : "pullRequests"), "nodes");
        if (!nodes.is_array()) {
            news.problems[some[i].Key()] = problem.empty() ? "It does not exist, or this login cannot see it" : problem;
            continue;
        }
        for (const Json& node : nodes)
            if (PullRequest pull = PullOf(node, some[i]); pull.number > 0 && !pull.commit.empty() && !FlagOf(node, "isDraft") && !FlagOf(node, "draft")) news.pulls.push_back(std::move(pull));
    }
    const Json& limit = PartOf(data, "rateLimit");
    if (!limit.is_object() || NumberOf(limit, "remaining") >= NumberOf(limit, "limit") * kLeftForThePerson) return;
    std::tm until = {};
    if (std::istringstream when(TextOf(limit, "resetAt")); when >> std::get_time(&until, "%Y-%m-%dT%H:%M:%S")) news.restsUntil = std::max(news.restsUntil, SecondsOfUtc(until));
}

/// The servers where the person is logged in, without their repositories, and what is wrong with the others.
std::vector<ForgeRepository> Servers(const ForgePrograms& programs, bool isGitLab, std::vector<std::string>& problems) {
    std::vector<ForgeRepository> servers;
    const std::string login = isGitLab ? "glab auth login" : "gh auth login";
    const ProgramResult result = Run(programs, isGitLab, isGitLab ? std::vector<std::string>{"auth", "status", "--all"} : std::vector<std::string>{"auth", "status", "--json", "hosts"});
    if (!result.started) return problems.push_back(WhyFailed(result, isGitLab)), servers;
    const auto refuse = [&](const std::string& host, const std::string& why) { problems.push_back(std::format("{}: {}. When it stays so, type in a terminal: {} --hostname {}", host, why.empty() ? "the login does not work" : why, login, host)); };
    bool isAny = false;
    if (isGitLab) { // each server is a line of its own, and what glab says about it is under it
        std::istringstream lines(result.output + "\n" + result.errors);
        std::string host, why;
        bool isIn = false;
        const auto end = [&] {
            if (host.empty()) return;
            isAny = true;
            if (isIn) servers.push_back({true, host, ""});
            else refuse(host, why);
            host.clear(), why.clear(), isIn = false;
        };
        for (std::string line; std::getline(lines, line);) {
            while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
            if (line.empty()) continue;
            if (!std::isspace(static_cast<unsigned char>(line.front()))) {
                end();
                if (!line.contains(' ')) host = line;
            } else if (!host.empty()) {
                isIn = isIn || line.contains("Logged in to " + host);
                if (const size_t at = line.find(host + ": "); why.empty() && at != std::string::npos) why = line.substr(at + host.size() + 2, 300);
            }
        }
        end();
    } else {
        const Json answer = Json::parse(result.output, nullptr, false), &hosts = PartOf(answer, "hosts");
        if (!hosts.is_object()) return problems.push_back("gh did not tell its logins: " + WhyFailed(result, isGitLab)), servers;
        for (const auto& [host, logins] : hosts.items()) {
            if (!logins.is_array() || logins.empty()) continue;
            isAny = true;
            if (std::ranges::any_of(logins, [](const Json& each) { return TextOf(each, "state") == "success"; })) servers.push_back({false, host, ""});
            else refuse(host, TextOf(logins.front(), "error"));
        }
    }
    if (!isAny) problems.push_back(std::format("{} has no login. Type in a terminal: {}", isGitLab ? "glab" : "gh", login));
    return servers;
}

} // namespace

ForgeNews ReadPulls(const ForgePrograms& programs, const std::vector<ForgeRepository>& repositories) {
    ForgeNews news;
    news.repositories = repositories;
    std::vector<ForgeRepository> left = repositories;
    while (!left.empty()) {
        const ForgeRepository first = left.front();
        std::vector<ForgeRepository> some;
        std::erase_if(left, [&](const ForgeRepository& each) {
            if (each.isGitLab != first.isGitLab || each.host != first.host || some.size() == (first.isGitLab ? kProjectsAtOnce : kRepositoriesAtOnce)) return false;
            some.push_back(each);
            return true;
        });
        ReadSome(programs, some, news);
    }
    std::ranges::stable_sort(news.pulls, std::greater(), &PullRequest::updated);
    return news;
}

ForgeRepositories ReadRepositories(const ForgePrograms& programs) {
    ForgeRepositories known;
    for (const bool isGitLab : {false, true}) {
        for (const ForgeRepository& server : Servers(programs, isGitLab, known.problems)) {
            std::string problem;
            for (int page = 1; page <= kMostPages; ++page) {
                const std::string address = isGitLab ? "projects?membership=true&archived=false&simple=true&order_by=last_activity_at" : "user/repos?sort=pushed";
                const Json answer = Ask(programs, server, {std::format("{}&per_page=100&page={}", address, page)}, problem);
                if (!answer.is_array()) break;
                for (const Json& each : answer)
                    if (const std::string path = TextOf(each, isGitLab ? "path_with_namespace" : "full_name"); !path.empty() && !FlagOf(each, "archived")) known.all.push_back({isGitLab, server.host, path});
                if (answer.size() < 100) break;
            }
            if (!problem.empty()) known.problems.push_back(server.host + ": " + problem);
        }
    }
    return known;
}

PullContent ReadPull(const ForgePrograms& programs, const PullRequest& pull) {
    const ForgeRepository& repository = pull.repository;
    const bool isGitLab = repository.isGitLab;
    PullContent content;
    content.pull = pull;
    const std::string field = isGitLab ? std::format("mergeRequest(iid:\"{}\"){{{} description}}", pull.number, kGitLabFields) : std::format("pullRequest(number:{}){{{} body}}", pull.number, kGitHubFields);
    const Json answer = Ask(programs, repository, {"graphql", "-f", "query=query{r0:" + Within(repository, field) + "}"}, content.problem);
    if (!content.problem.empty()) return content;
    const Json& node = PartOf(PartOf(PartOf(answer, "data"), "r0"), isGitLab ? "mergeRequest" : "pullRequest");
    if (!node.is_object()) return content.problem = "It does not exist, or this login cannot see it", content;
    content.pull = PullOf(node, repository);
    content.body = TextOf(node, isGitLab ? "description" : "body");
    std::vector<std::string> what = {"api", "--hostname", repository.host};
    if (isGitLab) what.push_back(std::format("projects/{}/merge_requests/{}/raw_diffs", Encoded(repository.path), pull.number));
    else what.insert(what.end(), {std::format("repos/{}/pulls/{}", repository.path, pull.number), "-H", "Accept: application/vnd.github.diff"});
    const ProgramResult diff = Run(programs, isGitLab, std::move(what));
    if (!diff.started || diff.code) content.problem = "The changes could not be read: " + WhyFailed(diff, isGitLab);
    else content.diff = diff.output;
    return content;
}

// ─── The file ───────────────────────────────────────────────────────────────

Json ToJson(const ForgeRepository& repository) { return {{"server", repository.isGitLab ? "gitlab" : "github"}, {"host", repository.host}, {"path", repository.path}}; }

ForgeRepository RepositoryFrom(const Json& json) { return {TextOf(json, "server") == "gitlab", TextOf(json, "host"), TextOf(json, "path")}; }

Json ToJson(const PullRequest& pull) {
    return {{"repository", ToJson(pull.repository)}, {"number", pull.number}, {"title", pull.title}, {"url", pull.url}, {"author", pull.author}, {"branch", pull.branch},
            {"target", pull.target}, {"commit", pull.commit}, {"updated", pull.updated}, {"checks", static_cast<int>(pull.checks)}, {"merge", pull.merge}};
}

PullRequest PullFrom(const Json& json) {
    return {RepositoryFrom(PartOf(json, "repository")), static_cast<int>(NumberOf(json, "number")), TextOf(json, "title"), TextOf(json, "url"), TextOf(json, "author"), TextOf(json, "branch"),
            TextOf(json, "target"), TextOf(json, "commit"), TextOf(json, "updated"), static_cast<PullChecks>(std::clamp(static_cast<int>(NumberOf(json, "checks")), 0, 3)), TextOf(json, "merge")};
}

} // namespace next

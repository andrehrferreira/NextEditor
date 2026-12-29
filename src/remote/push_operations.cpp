#include "app/app.h"
#include "platform/files.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <stdexcept>
#include <string_view>

/// The push of the project with its submodules, for the agents.
namespace next {
namespace {

namespace fs = std::filesystem;

/// Of the longest wait for an answer, the part after which a push that still runs is told as running.
constexpr double kPatience = 0.75;
/// Seconds until git told what is in the open folder.
constexpr double kLongestLook = 30;

// ─── What the person allows ─────────────────────────────────────────────────

/// If a text is as this pattern, where * is any text.
bool IsLike(std::string_view text, std::string_view pattern) {
    if (pattern.empty()) return text.empty();
    if (pattern[0] != '*') return !text.empty() && text[0] == pattern[0] && IsLike(text.substr(1), pattern.substr(1));
    for (size_t from = 0; from <= text.size(); ++from)
        if (IsLike(text.substr(from), pattern.substr(1))) return true;
    return false;
}

/// If a rule of Claude Code, such as Bash(git push *), is about one of these commands.
/// @ref https://code.claude.com/docs/en/permissions
bool IsAbout(std::string_view rule, const std::vector<std::string>& commands) {
    const size_t open = rule.find('(');
    const std::string_view tool = rule.substr(0, open);
    if (tool != "Bash" && tool != "PowerShell") return false;
    if (open == std::string_view::npos || !rule.ends_with(')')) return true;
    std::string pattern(rule.substr(open + 1, rule.size() - open - 2));
    if (pattern.ends_with(":*")) pattern.replace(pattern.size() - 2, 2, " *"); // the older way to write the same
    const std::string start = pattern.ends_with(" *") ? pattern.substr(0, pattern.size() - 2) : pattern;
    return std::ranges::any_of(commands, [&](const std::string& command) { return IsLike(command, pattern) || IsLike(command, start); });
}

/// The settings of Claude Code that are in use for a folder: those of the computer, of the accounts and of the project.
std::vector<fs::path> RuleFiles(const App& app) {
    std::vector<fs::path> files = {fs::path(L"C:\\Program Files\\ClaudeCode\\managed-settings.json")};
    const Accounts& accounts = app.chat.shared.accounts;
    for (const auto& account : accounts.All())
        if (const fs::path home = accounts.FolderOf(*account); !home.empty()) files.push_back(home / "settings.json");
    for (const fs::path& folder : {app.folder, app.git.State().root})
        for (const char* name : {"settings.json", "settings.local.json"}) files.push_back(folder / ".claude" / name);
    return files;
}

/// A push by this tool is one that the agent could also do in its shell. Claude Code asks the person about both in the same
/// modes, but does not know that a rule for "git push" is also about this tool. Throws when there is one.
void CheckRules(const App& app) {
    const std::vector<std::string> commands = {"git push", "git push origin " + app.git.State().branch};
    const auto rules = [&](const Json& settings, const char* kind) {
        std::vector<std::string> list;
        if (const auto permissions = settings.find("permissions"); permissions != settings.end() && permissions->is_object())
            if (const auto found = permissions->find(kind); found != permissions->end() && found->is_array())
                for (const Json& rule : *found)
                    if (rule.is_string()) list.push_back(rule.get<std::string>());
        return list;
    };
    std::string asking, file;
    bool isAskedToo = false;
    for (const fs::path& each : RuleFiles(app)) {
        const Json settings = Json::parse(ReadFile(each), nullptr, false, true);
        if (!settings.is_object()) continue;
        for (const std::string& rule : rules(settings, "deny"))
            if (IsAbout(rule, commands)) throw std::runtime_error(std::format("Not sent: the rule {} in {} denies git push to agents, and this tool is a git push. The person can press Push All in the Source Control", rule, PathText(each)));
        for (const std::string& rule : rules(settings, "ask")) {
            if (IsAbout(rule, commands) && asking.empty()) asking = rule, file = PathText(each);
            isAskedToo = isAskedToo || rule == "mcp__nexteditor__push_all" || rule == "mcp__nexteditor" || rule == "mcp__nexteditor__*";
        }
    }
    if (!asking.empty() && !isAskedToo)
        throw std::runtime_error(std::format("Not sent: the rule {} in {} asks the person before each git push, and Claude Code does not ask for this tool by it. The person can press Push All in the Source Control, or add mcp__nexteditor__push_all to the same list", asking, file));
}

// ─── The answers ────────────────────────────────────────────────────────────

std::string UncommittedIn(const Repository& repository) {
    if (!repository.uncommittedCount) return "";
    std::string text = std::format(". Not committed, so not sent: {}", Listed(repository.uncommitted));
    if (const size_t others = repository.uncommittedCount - repository.uncommitted.size()) text += std::format(" and {} more", others);
    return text;
}

Json Describe(const PushReport& report) {
    Json answer = {{"running", !report.isOver}, {"rehearsal", report.isRehearsal}};
    if (report.isOver) answer["ok"] = report.IsGood();
    Json lines = Json::array(), output = Json::object();
    for (const PushStep& step : report.steps) {
        const std::string text = step.outcome == PushOutcome::Waiting ? "waits for its turn" : step.outcome == PushOutcome::Sending ? "git and its hooks are running" : step.text;
        lines.push_back(step.repository.name + ": " + text + UncommittedIn(step.repository));
        if (!step.output.empty()) output[step.repository.name] = step.output;
    }
    answer["repositories"] = std::move(lines);
    if (!output.empty()) answer["output"] = std::move(output);
    if (!report.isOver) answer["next"] = "Call push_state, which waits for the end. The hooks can take many minutes, and there is no limit of time";
    return answer;
}

bool CanWait(const RemoteCall& call) { return call.seconds < GetSettings().Number("remote.patience") * kPatience; }

/// The end of a push, or how it is when the one who asks cannot wait any longer.
std::optional<Json> Follow(const App& app, const RemoteCall& call) {
    if (app.push.IsRunning() && CanWait(call)) return std::nullopt;
    return Describe(app.push.Report());
}

/// Git looks at the folder when the editor opens. Returns if it is known what is there.
bool IsLooked(const App& app, const RemoteCall& call) {
    if (app.git.IsRepository()) return true;
    if (!app.HasFolder() || call.seconds > kLongestLook) throw std::runtime_error("The open folder is in no git repository");
    return false;
}

std::optional<Json> Push(App& app, RemoteCall& call) {
    if (!call.notes.contains("begun")) {
        if (!IsLooked(app, call)) return std::nullopt;
        CheckRules(app);
        if (const std::string problem = app.push.Start(app, call.Get("rehearsal", false)); !problem.empty()) throw std::runtime_error(problem + ". push_state follows it");
        call.notes["begun"] = true;
        app.Log(LogLevel::Info, "Git", std::format("{} asked to {} everything", call.client, call.Get("rehearsal", false) ? "rehearse the push of" : "push"));
    }
    return Follow(app, call);
}

std::optional<Json> State(App& app, RemoteCall& call) {
    if (!IsLooked(app, call)) return std::nullopt;
    if (app.push.IsRunning()) return Follow(app, call);
    if (!call.notes.contains("looks")) call.notes["looks"] = app.push.Looks(), app.push.LookNow();
    const bool isLooked = app.push.Looks() != call.notes["looks"].get<int>();
    if (!isLooked && CanWait(call)) return std::nullopt;
    Json lines = Json::array();
    for (const Repository& each : isLooked ? app.push.Repositories() : std::vector<Repository>()) {
        const std::string text = !each.problem.empty() ? each.problem : each.unsent ? std::format("{} to send to {}", Counted(static_cast<size_t>(each.unsent), "commit"), each.Destination()) : "nothing to send";
        lines.push_back(each.name + ": " + text + UncommittedIn(each));
    }
    Json answer = {{"running", false}, {"repositories", std::move(lines)}};
    if (!isLooked) answer["problem"] = "Git did not finish its look at the repositories in time, so what there is to send is not known"; // but the end of the last push is
    if (!app.push.Report().steps.empty()) answer["last"] = Describe(app.push.Report());
    return answer;
}

} // namespace

std::vector<RemoteOperation> PushOperations() {
    return {
        {"push_all", "Pushes the project and its submodules in one call, also those inside of others: the deepest first, because each repository names a commit of those in it. "
                     "Only use it when the person asked for a push. It sends what is committed and never forces; what is not committed is listed in the answer, so commit first what has to go. "
                     "A repository with nothing to send is left alone. The hooks of git run as always and can take many minutes; there is no way around them. If a submodule cannot be sent, "
                     "those that hold it are not sent either, and the others go on. The answer has one line for each repository. When it says running, call push_state until it is over, and do not push again.",
         R"({"rehearsal": {"type": "boolean", "description": "Sends nothing, and says what each remote would take (git push --dry-run). The hooks before the push run too"}})", {}, RemoteEffect::Changes, Push},
        {"push_state", "While a push of push_all or of the person runs, waits for its end and tells how it went. When none runs, tells what there is to send in the project and in each submodule: "
                       "commits, what is not committed, and what is in the way. 'last' is the last push of this window.",
         "{}", {}, RemoteEffect::Reads, State},
    };
}

} // namespace next

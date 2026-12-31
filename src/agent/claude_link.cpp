#include "agent/claude_link.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "platform/places.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <format>
#include <random>
#include <thread>

namespace next {
namespace {

namespace fs = std::filesystem;

/// The conversation of a program in a keeper. What it starts finds its window by this, because the number of the window changes with a restart.
constexpr const char* kSession = "NEXTEDITOR_SESSION";

constexpr const char* kRole =
    "You run inside NextEditor, a code editor, and the person reads you in a panel beside the code. Read and change files with your own tools. "
    "The MCP server nexteditor is this very editor: it tells what is open, what is not saved and what its log says, and it runs the commands that the person has there. "
    "When the person asks for a push, use its tool push_all and not git push in a shell: it sends the project and all its submodules, in the right order. "
    "Name a file of the project as a Markdown link, such as [main.cpp:12](src/main.cpp#L12), and a click opens it in the editor. "
    "A message can start with a line between brackets that says what is open in the editor.";

/// About 135 tokens. They are in the cache of each request, for a twentieth of the price. Agents have a text of their own and do not get it.
constexpr const char* kThrift =
    " Spend few tokens, but never at the cost of the work: read all that correctness, security or a review needs. "
    "Answer the person with results, decisions and problems; a mere notice gets one line. "
    "Search for names and line numbers first, then read only the lines that you need. Keep a script that runs twice in a file. "
    "Brief an agent with the goal, the decisions and the names of the files, not their content, and ask for a report under 200 words, with the rest in a file. "
    "When an agent hands back with a file of its state, start a new agent that reads that file, instead of sending the old one on.";

/// Variables that belong to the Claude Code that started the editor, or that would choose another account.
constexpr std::string_view kOthers[] = {"CLAUDE", "ANTHROPIC"};

bool StartsWith(std::string_view text, std::string_view start) {
    return text.size() >= start.size() && std::ranges::equal(text.substr(0, start.size()), start, [](unsigned char a, char b) { return std::toupper(a) == b; });
}

/// Without a folder, Claude Code also looks for its general file beside its folder and not inside, so that one is left out.
std::wstring VariablesOf(const fs::path& account, bool hasHourCache, std::vector<std::wstring> more = {}) {
    std::vector<std::wstring> without;
    for (const std::string& each : AllVariables()) {
        if (std::ranges::any_of(kOthers, [&](std::string_view start) { return StartsWith(each, start); })) without.push_back(PathFrom(each.substr(0, each.find('=', 1))).wstring());
    }
    if (!account.empty()) more.push_back(L"CLAUDE_CONFIG_DIR=" + fs::path(account).make_preferred().wstring());
    if (hasHourCache) more.emplace_back(L"CLAUDE_CODE_SUBAGENT_PROMPT_CACHE_TTL=1h");
    more.emplace_back(L"CLAUDE_CODE_ENABLE_SDK_FILE_CHECKPOINTING=true");
    return VariablesWith(without, more);
}

/// The program and its arguments. The one of a check is a script.
bool PrepareScript(fs::path& program, std::vector<std::string>& arguments) {
    if (program.extension() != ".py") return !program.empty();
    arguments.insert(arguments.begin(), {"-X", "utf8", PathText(program)});
    program = FindPython();
    return !program.empty();
}

/// Starts Claude Code under the ceiling of the agents. A login is not under it, because it opens the browser of the person.
bool StartHeld(ChildProcess& process, const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const fs::path& account, bool hasHourCache, const std::vector<std::wstring>& more = {}) {
    return process.Start(program, arguments, folder, VariablesOf(account, hasHourCache, more), [](void* started) { GetAgentCeiling().Hold(started); });
}

/// Without the mark of the long paths, which Claude Code puts there by itself.
std::string PlainPath(const fs::path& path) {
    const std::string text = PathText(path);
    return text.starts_with("//?/") ? text.substr(4) : text;
}

/// Start of the folders of the extension of Claude Code for VS Code, before the version.
constexpr const char* kExtension = "anthropic.claude-code-";

/// "2.1.358" as its numbers. Empty is not known, and older than any other.
using ProgramVersion = std::vector<int>;

/// The numbers at the start of the text, such as those of "2.1.358-win32-x64".
ProgramVersion VersionOf(std::string_view text) {
    ProgramVersion version;
    for (size_t at = 0; at < text.size() && std::isdigit(static_cast<unsigned char>(text[at]));) {
        int number = 0;
        for (; at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])); ++at) number = number * 10 + (text[at] - '0');
        version.push_back(number);
        if (at < text.size() && text[at] == '.') ++at;
        else break;
    }
    return version;
}

void Add(std::vector<std::string>& arguments, const char* name, const std::string& value) {
    if (!value.empty()) arguments.insert(arguments.end(), {name, value});
}

/// Whatever needs a permission gets a no by itself. A version that does not know one of these options ends, and nothing is reviewed.
std::vector<std::string> ArgumentsOfReview(const ClaudeStart& start) {
    std::vector<std::string> arguments = {"-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose", "--restricted", "--safe-mode", "--strict-mcp-config", "--disable-slash-commands",
                                          "--no-chrome", "--no-session-persistence", "--permission-prompts", "none", "--tools", start.tools, "--json-schema", start.schema, "--append-system-prompt", start.role};
    Add(arguments, "--model", start.model);
    Add(arguments, "--effort", start.effort);
    return arguments;
}

/// The talk of the assistant. Without --safe-mode, which turns the MCP servers off too.
std::vector<std::string> ArgumentsOfTalk(const ClaudeStart& start, const fs::path& python) {
    const Json servers = {{"mcpServers", {{"nexteditor", {{"command", PathText(python)}, {"args", Json::array({"-B", "-X", "utf8", PathText(start.server), "--host-only"})}, {"env", {{"NEXTHOST", start.host}}}}}}}};
    std::vector<std::string> arguments = {"-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose", "--restricted", "--strict-mcp-config", "--disable-slash-commands", "--no-chrome",
                                          "--no-session-persistence", "--setting-sources", "", "--permission-prompts", "none", "--tools", "", "--allowedTools", "mcp__nexteditor", "--system-prompt", start.system,
                                          "--mcp-config", servers.dump()};
    Add(arguments, "--model", start.model);
    return arguments;
}

/// What the editor sets for this one process. It wins over the settings files of the person, and the hooks of both run.
Json SettingsOf(const ClaudeStart& start, const fs::path& python) {
    Json settings = Json::object();
    if (start.compactAt > 0) settings["autoCompactWindow"] = start.compactAt;
    if (start.longestOutput > 0) settings["bashOutputMaxChars"] = start.longestOutput;
    if (!start.notes.empty()) settings["autoMemoryDirectory"] = PlainPath(start.notes);
    const auto runs = [&](const char* script, const std::vector<std::string>& more, int timeout) {
        Json arguments = Json::array({"-B", "-X", "utf8", PathText(start.server.parent_path() / script)});
        for (const std::string& each : more) arguments.push_back(each);
        return Json::array({{{"type", "command"}, {"command", PathText(python)}, {"args", arguments}, {"timeout", timeout}}});
    };
    // What it prints goes into the order for the summary. An answer to a hook of the protocol does not.
    settings["hooks"]["PreCompact"] = Json::array({{{"hooks", runs("nexteditor_keep.py", {}, 10)}}});
    // When it is too slow or fails, the agent starts as it was asked.
    if (!start.modelTable.empty()) settings["hooks"]["PreToolUse"] = Json::array({{{"matcher", "Agent"}, {"hooks", runs("nexteditor_model.py", start.modelTable, 3)}}});
    return settings;
}

std::vector<std::string> ArgumentsOf(const ClaudeStart& start, const fs::path& python) {
    if (!start.schema.empty()) return ArgumentsOfReview(start);
    if (!start.system.empty()) return ArgumentsOfTalk(start, python);
    std::vector<std::string> arguments = {"-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose", "--include-partial-messages", "--forward-subagent-text",
                                          "--replay-user-messages", "--permission-prompt-tool", "stdio"};
    if (start.server.empty()) { // only who is there: no hook, server or skill of anybody runs for it
        arguments.insert(arguments.end(), {"--no-session-persistence", "--strict-mcp-config", "--setting-sources", "project"});
        return arguments;
    }
    Json variables = {{"NEXTEDITOR", std::to_string(OwnId())}};
    if (start.keeper) variables[kSession] = start.session;
    if (start.handsIn && !start.isAgent) variables["NEXTEDITOR_STEPS"] = "1";
    if (!start.conversation.empty()) variables["NEXTEDITOR_CONVERSATION"] = start.conversation;
    const Json servers = {{"mcpServers", {{"nexteditor", {{"command", PathText(python)}, {"args", Json::array({PathText(start.server), "--inside"})}, {"env", std::move(variables)}}}}}};
    arguments.insert(arguments.end(), {"--mcp-config", servers.dump(), "--append-system-prompt", std::string(kRole) + (start.savesTokens ? kThrift : ""), "--settings", OneLine(SettingsOf(start, python))});
    Add(arguments, "--model", start.model);
    Add(arguments, "--effort", start.effort);
    Add(arguments, "--permission-mode", start.mode);
    if (start.isWithoutAgents) Add(arguments, "--disallowedTools", "Agent");
    if (start.canBypass) arguments.emplace_back("--allow-dangerously-skip-permissions");
    if (start.suggests) arguments.emplace_back("--prompt-suggestions");
    if (start.goesOn) Add(arguments, "--resume", start.session);
    else Add(arguments, "--session-id", start.session);
    if (!start.from.empty()) Add(arguments, "--resume", PlainPath(start.from)), arguments.emplace_back("--fork-session");
    Add(arguments, "--resume-session-at", start.until);
    return arguments;
}

} // namespace

const Json& PartOf(const Json& json, const char* name) {
    static const Json nothing;
    if (!json.is_object()) return nothing;
    const auto found = json.find(name);
    return found == json.end() ? nothing : *found;
}

std::string TextOf(const Json& json, const char* name) {
    const Json& part = PartOf(json, name);
    return part.is_string() ? part.get<std::string>() : "";
}

bool FlagOf(const Json& json, const char* name) {
    const Json& part = PartOf(json, name);
    return part.is_boolean() && part.get<bool>();
}

double NumberOf(const Json& json, const char* name, double standard) {
    const Json& part = PartOf(json, name);
    return part.is_number() ? part.get<double>() : standard;
}

std::string OneLine(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }

fs::path ClaudeLink::Find() {
    std::vector<std::pair<fs::path, ProgramVersion>> found;
    std::error_code problem;
    const fs::path user = HomeFolder();
    // Where its installer puts it, also when the editor was opened by a program that does not know the new PATH. The
    // installer keeps each version that it took in a folder named after it, and the program is a copy of the newest.
    const fs::path own = user.empty() ? fs::path() : user / (std::string(".local/bin/claude") + kProgramEnding);
    ProgramVersion installed;
    if (!user.empty())
        for (const fs::directory_entry& entry : fs::directory_iterator(user / ".local/share/claude/versions", problem)) installed = std::max(installed, VersionOf(PathText(entry.path().filename())));
    const auto add = [&](const fs::path& program, ProgramVersion version) {
        if (fs::is_regular_file(program, problem) && std::ranges::none_of(found, [&](const auto& other) { return fs::equivalent(other.first, program, problem); })) found.emplace_back(program, std::move(version));
    };
    // On Linux the one of the installer is a link to the file of its version, so two names of a program are compared as files.
    if (const fs::path path = FindInPath("claude"); !path.empty()) add(path, fs::equivalent(path, own, problem) ? installed : ProgramVersion());
    if (!own.empty()) add(own, installed);
    // The extension for VS Code brings its own copy, which is often newer than the one of the terminal.
    if (!user.empty())
        for (const fs::directory_entry& entry : fs::directory_iterator(user / ".vscode/extensions", problem))
            if (const std::string name = PathText(entry.path().filename()); name.starts_with(kExtension)) add(entry.path() / (std::string("resources/native-binary/claude") + kProgramEnding), VersionOf(name.substr(std::strlen(kExtension))));
    const auto newest = std::ranges::max_element(found, [](const auto& a, const auto& b) { return a.second < b.second; }); // the first of the same version
    return newest == found.end() ? fs::path() : newest->first;
}

std::string ClaudeLink::Start(const ClaudeStart& start) {
    const fs::path python = FindPython();
    if (python.empty() && start.schema.empty()) return "Python was not found on this computer, and the tools of the editor need it";
    m_replies.clear(), m_waiting.clear(), m_lastWords.clear();
    m_isReady = false;
    fs::path program = start.program;
    std::vector<std::string> arguments = ArgumentsOf(start, python);
    m_asker = "editor";
    if (!PrepareScript(program, arguments)) return "Claude Code could not be started";
    std::vector<std::wstring> variables = start.variables;
    if (start.keeper) variables.push_back(fs::path(std::string(kSession) + "=" + start.session).wstring());
    const bool isStarted = start.keeper ? m_process.emplace<KeptProcess>().Start(*start.keeper, program, arguments, start.folder, VariablesOf(start.account, start.hasHourCache, variables))
                                        : StartHeld(m_process.emplace<ChildProcess>(), program, arguments, start.folder, start.account, start.hasHourCache, variables);
    return isStarted ? "" : "Claude Code could not be started";
}

bool ClaudeLink::Attach(const std::string& keeper, uint64_t after) {
    m_replies.clear(), m_waiting.clear(), m_lastWords.clear();
    if (!m_process.emplace<KeptProcess>().Attach(keeper, after)) return false;
    m_asker = "editor-" + NewUuid();
    return m_isReady = true;
}

void ClaudeLink::End() {
    std::visit([](auto& process) { process.Kill(); }, m_process);
    m_replies.clear(), m_waiting.clear();
    m_isReady = false;
}

void ClaudeLink::SendLine(const std::string& line) {
    std::visit([&](auto& process) { process.SendLine(line); }, m_process);
}

void ClaudeLink::Send(const Json& message) {
    if (m_isReady) SendLine(OneLine(message));
    else m_waiting.push_back(OneLine(message));
}

void ClaudeLink::Ask(Json request, Reply reply) {
    const std::string id = std::format("{}-{}", m_asker, ++m_requests);
    const bool isFirst = TextOf(request, "subtype") == "initialize";
    const std::string line = OneLine({{"type", "control_request"}, {"request_id", id}, {"request", std::move(request)}});
    m_replies[id] = std::move(reply);
    if (m_isReady || isFirst) SendLine(line);
    else m_waiting.push_back(line);
}

void ClaudeLink::Answer(const std::string& request, const Json& answer) {
    Send({{"type", "control_response"}, {"response", {{"subtype", "success"}, {"request_id", request}, {"response", answer}}}});
}

void ClaudeLink::TakeAnswer(const Json& response) {
    const auto found = m_replies.find(TextOf(response, "request_id"));
    if (found == m_replies.end()) return;
    const Reply reply = std::move(found->second);
    m_replies.erase(found);
    if (!m_isReady) {
        m_isReady = true;
        for (const std::string& line : std::exchange(m_waiting, {})) SendLine(line);
    }
    if (reply) reply(PartOf(response, "response"), TextOf(response, "subtype") == "success" ? "" : TextOf(response, "error"));
}

std::vector<Json> ClaudeLink::Read() {
    std::vector<Json> messages;
    for (const std::string& line : std::visit([](auto& process) { return process.ReadLines(); }, m_process)) {
        Json message = Json::parse(line, nullptr, false);
        if (!message.is_object()) {
            if (!line.empty()) m_lastWords = line;
        } else if (TextOf(message, "type") == "control_response") {
            TakeAnswer(PartOf(message, "response"));
        } else {
            messages.push_back(std::move(message));
        }
    }
    if (const KeptProcess* kept = Kept(); kept && m_lastWords.empty()) m_lastWords = kept->Problem();
    return messages;
}

bool OpenLogin(ChildProcess& process, const fs::path& program, const fs::path& account, bool isLogin) {
    fs::path file = program;
    std::vector<std::string> arguments = {"auth", isLogin ? "login" : "logout"};
    const bool isScript = file.extension() == ".py"; // a check has nobody to read a window
    if (!PrepareScript(file, arguments)) return false;
    return isScript ? process.Start(file, arguments, {}, VariablesOf(account, false)) : process.StartInTerminal(file, arguments, VariablesOf(account, false));
}

bool AskStatus(ChildProcess& process, const fs::path& program, const fs::path& account) {
    fs::path file = program;
    std::vector<std::string> arguments = {"auth", "status"};
    return PrepareScript(file, arguments) && StartHeld(process, file, arguments, {}, account, false);
}

bool StartServerChange(ChildProcess& process, const fs::path& program, const fs::path& account, const fs::path& folder, std::vector<std::string> arguments) {
    fs::path file = program;
    arguments.insert(arguments.begin(), "mcp");
    return PrepareScript(file, arguments) && StartHeld(process, file, arguments, folder, account, false);
}

const char* EditorAgentRole() { return kRole; }

std::string NewUuid() {
    static std::mt19937_64 random{std::random_device{}()};
    const uint64_t high = (random() & 0xffffffffffff0fffULL) | 0x4000, low = (random() & 0x3fffffffffffffffULL) | 0x8000000000000000ULL;
    return std::format("{:08x}-{:04x}-{:04x}-{:04x}-{:012x}", high >> 32, (high >> 16) & 0xffff, high & 0xffff, low >> 48, low & 0xffffffffffffULL);
}

} // namespace next

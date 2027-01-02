#include "agent/codex_link.h"
#include "agent/diff.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <format>
#include <iterator>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

fs::path EnvPath(const wchar_t* name) {
#ifdef _WIN32
    wchar_t buf[MAX_PATH] = {};
    return GetEnvironmentVariableW(name, buf, MAX_PATH) ? fs::path(buf) : fs::path();
#else
    if (!name) return {};
    const std::string key = PathText(fs::path(name));
    const char* val = std::getenv(key.c_str());
    return val && *val ? fs::path(val) : fs::path();
#endif
}

/// Of a thread of before, for the screen.
constexpr int kMostTurns = 100;

std::string RpcIdKey(const Json& id) {
    if (id.is_number_integer()) return std::to_string(id.get<int64_t>());
    if (id.is_string()) return id.get<std::string>();
    return OneLine(id);
}

/// The mode of Codex for one of the editor. What it does not have is the one that asks.
std::string KnownMode(const std::string& mode, bool canBypass) {
    if (mode == "plan" || mode == "acceptEdits" || mode == "auto" || (mode == "bypassPermissions" && canBypass)) return mode;
    return "default";
}

/// With "on-request" Codex changes the files of the folder without a question, so only "untrusted" asks before each edit.
std::string ApprovalPolicyOf(const std::string& mode) { return mode == "bypassPermissions" ? "never" : mode == "auto" ? "on-request" : "untrusted"; }

std::string SandboxOf(const std::string& mode) { return mode == "bypassPermissions" ? "danger-full-access" : mode == "plan" ? "read-only" : "workspace-write"; }

/// If the thread opened with more rights than the mode has, which the settings of the person can do. What Codex does not say counts as more.
bool HasMoreRights(const Json& thread, const std::string& mode) {
    if (mode == "bypassPermissions") return false;
    const std::string policy = TextOf(thread, "approvalPolicy"), sandbox = TextOf(PartOf(thread, "sandbox"), "type"), reviewer = TextOf(thread, "approvalsReviewer");
    const bool isPolicyRight = policy == "untrusted" || (policy == "on-request" && mode == "auto");
    const bool isSandboxRight = sandbox == "readOnly" || (sandbox == "workspaceWrite" && mode != "plan");
    return !isPolicyRight || !isSandboxRight || (!reviewer.empty() && reviewer != "user"); // a Codex without the field has no other reviewer
}

/// Says to Codex that the person trusts the folder, which their yes in the editor did. Without it Codex writes that into the settings of the person.
/// What a command line or a batch file could read in another way goes by its number.
std::string TrustOf(fs::path folder) {
    std::string name;
    for (const char32_t letter : folder.make_preferred().u32string()) {
        if (letter < 128 && std::isalnum(static_cast<int>(letter))) name += static_cast<char>(letter);
        else name += std::format("\\U{:08x}", static_cast<uint32_t>(letter));
    }
    return "projects={\"" + name + "\"={trust_level=\"trusted\"}}";
}

Json ToCodexInput(const Json& content) {
    Json items = Json::array();
    if (content.is_string()) {
        items.push_back({{"type", "text"}, {"text", content.get<std::string>()}});
        return items;
    }
    if (!content.is_array()) return items;
    for (const Json& part : content) {
        const std::string type = TextOf(part, "type");
        if (type == "text") {
            const std::string text = TextOf(part, "text");
            if (!text.empty()) items.push_back({{"type", "text"}, {"text", text}});
        } else if (type == "image") {
            const Json& source = PartOf(part, "source");
            const std::string data = TextOf(source, "data");
            const std::string mime = TextOf(source, "media_type");
            if (!data.empty()) items.push_back({{"type", "image"}, {"url", "data:" + (mime.empty() ? "image/png" : mime) + ";base64," + data}});
        }
    }
    return items;
}

/// Pictures come back as they went, in the address itself.
Json FromCodexInput(const Json& content) {
    Json parts = Json::array();
    for (const Json& each : content) {
        const std::string type = TextOf(each, "type"), url = TextOf(each, "url");
        const size_t mark = url.find(";base64,");
        if (type == "text") parts.push_back({{"type", "text"}, {"text", TextOf(each, "text")}});
        else if (type == "image" && url.starts_with("data:") && mark != std::string::npos)
            parts.push_back({{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", url.substr(5, mark - 5)}, {"data", url.substr(mark + 8)}}}});
    }
    return parts;
}

/// The words of a command, which Codex joins as a shell of Unix: in '' all stays as it is, in "" a backslash can stand before a sign. None when a quote has no end.
std::vector<std::string> WordsOf(std::string_view command) {
    std::vector<std::string> words;
    char quote = 0;
    bool isInWord = false;
    for (size_t i = 0; i < command.size(); ++i) {
        const char sign = command[i];
        if (!quote && sign == ' ') {
            isInWord = false;
            continue;
        }
        if (!std::exchange(isInWord, true)) words.emplace_back();
        const bool isEscape = sign == '\\' && quote != '\'' && i + 1 < command.size() && (!quote || std::string_view("$`\"\\").contains(command[i + 1]));
        if (isEscape) words.back() += command[++i];
        else if (quote ? sign == quote : sign == '\'' || sign == '"') quote = quote ? 0 : sign;
        else words.back() += sign;
    }
    return quote ? std::vector<std::string>{} : words;
}

/// What the person reads of a command: without the PowerShell around it, which Codex puts there. Any other program stays in the text, also a PowerShell of another folder.
std::string ShownCommand(const std::string& command) {
    constexpr std::string_view kShells[] = {R"(c:\program files\powershell\7\pwsh.exe)", R"(c:\windows\system32\windowspowershell\v1.0\powershell.exe)"};
    const std::vector<std::string> words = WordsOf(command);
    if (words.size() < 3) return command;
    std::string shell = words[0];
    std::ranges::transform(shell, shell.begin(), [](unsigned char sign) { return static_cast<char>(std::tolower(sign)); });
    const size_t at = words[1] == "-NoProfile" ? 2 : 1;
    return std::ranges::contains(kShells, shell) && words.size() == at + 2 && words[at] == "-Command" ? words.back() : command;
}

/// The shell of a command, by the first program that it names. On Windows Codex has PowerShell when it names none.
const char* ShellOf(const std::string& command) {
    const std::vector<std::string> words = WordsOf(command);
    std::string shell = words.empty() ? "" : words[0].substr(words[0].find_last_of("/\\") + 1);
    std::ranges::transform(shell, shell.begin(), [](unsigned char sign) { return static_cast<char>(std::tolower(sign)); });
    return shell == "bash" || shell == "bash.exe" || shell == "sh" || shell == "sh.exe" ? "Bash" : "PowerShell";
}

/// The parts of a change of one file, each with the numbers of its first line. Codex writes a new and a deleted file as the whole text, and any other as a patch.
Json PartsOf(const Json& change) {
    const Json& kind = PartOf(change, "kind");
    const std::string type = TextOf(kind, "type"), moved = TextOf(kind, "move_path");
    const char* sign = type == "add" ? "+" : type == "delete" ? "-" : "";
    std::string diff = TextOf(change, "diff");
    if (const std::string end = "\n\nMoved to: " + moved; !moved.empty() && diff.ends_with(end)) diff.resize(diff.size() - end.size());
    Json parts = Json::array();
    const auto begin = [&](int before, int after) { parts.push_back({{"oldStart", before}, {"newStart", after}, {"lines", Json::array()}}); };
    for (const std::string& line : LinesOf(diff)) {
        int before = 1, after = 1;
        if (!*sign && line.starts_with("@@")) {
            if (std::sscanf(line.c_str(), "@@ -%d,%*d +%d", &before, &after) != 2) std::sscanf(line.c_str(), "@@ -%d +%d", &before, &after);
            begin(before, after);
            continue;
        }
        if (parts.empty()) begin(1, 1);
        parts.back()["lines"].push_back(sign + line);
    }
    return parts;
}

/// The change of files as a tool of Claude Code: a file with other text is its Edit, and a new one its Write. Several files, or one that is deleted or moved, have a list, and each says what happens to it.
Json UseOfChanges(const Json& changes) {
    if (!changes.is_array() || changes.empty()) return {{"name", "Edit"}, {"input", Json::object()}};
    if (changes.size() == 1) {
        const Json& kind = PartOf(changes[0], "kind");
        const std::string type = TextOf(kind, "type"), path = TextOf(changes[0], "path");
        if (type == "add") return {{"name", "Write"}, {"input", {{"file_path", path}, {"content", TextOf(changes[0], "diff")}}}};
        if (type == "update" && TextOf(kind, "move_path").empty()) return {{"name", "Edit"}, {"input", {{"file_path", path}, {"structuredPatch", PartsOf(changes[0])}}}};
    }
    Json files = Json::array(), all = Json::array();
    for (const Json& change : changes) {
        const Json& kind = PartOf(change, "kind");
        const std::string type = TextOf(kind, "type");
        Json parts = PartsOf(change);
        if (parts.empty()) parts.push_back({{"lines", Json::array()}});
        parts[0]["file"] = TextOf(change, "path"), parts[0]["moved"] = TextOf(kind, "move_path"), parts[0]["what"] = type == "add" ? "new" : type == "delete" ? "deleted" : "";
        files.push_back(TextOf(change, "path"));
        for (Json& part : parts) all.push_back(std::move(part));
    }
    return {{"name", "Edit"}, {"input", {{"files", std::move(files)}, {"structuredPatch", std::move(all)}}}};
}

bool IsTool(const Json& item) {
    const std::string type = TextOf(item, "type");
    return type == "commandExecution" || type == "fileChange" || type == "mcpToolCall";
}

Json ToolUseOf(const Json& item) {
    const std::string type = TextOf(item, "type");
    std::string name = type == "commandExecution" ? ShellOf(TextOf(item, "command")) : TextOf(item, "tool");
    if (name.empty()) name = type;
    Json input = Json::object();
    if (type == "commandExecution") input["command"] = ShownCommand(TextOf(item, "command"));
    else if (type == "fileChange") {
        Json use = UseOfChanges(PartOf(item, "changes"));
        name = use["name"], input = std::move(use["input"]);
    }
    else if (PartOf(item, "arguments").is_object()) input = PartOf(item, "arguments");
    return {{"type", "tool_use"}, {"id", TextOf(item, "id")}, {"name", name}, {"input", std::move(input)}};
}

Json ToolAnswerOf(const Json& item) {
    std::string output = TextOf(item, "aggregatedOutput");
    if (output.empty()) output = TextOf(item, "output");
    const std::string status = TextOf(item, "status");
    if (status == "declined" && output.empty()) output = "The tool use was rejected"; // the words by which the editor shows it as not done
    return {{"type", "tool_result"}, {"tool_use_id", TextOf(item, "id")}, {"content", output}, {"is_error", status == "failed" || status == "declined"}};
}

/// The turns of a thread of before, the newest first, as the messages of a conversation that was read from a file.
Json PastOf(const Json& turns) {
    Json past = Json::array();
    for (auto turn = turns.rbegin(); turn != turns.rend(); ++turn) {
        const double began = NumberOf(*turn, "startedAt"), ended = NumberOf(*turn, "completedAt", began);
        const auto add = [&](const char* type, Json content, double time, bool isProblem = false) {
            const std::chrono::sys_seconds when{std::chrono::seconds(static_cast<int64_t>(time))};
            past.push_back({{"type", type}, {"message", {{"content", Json::array({std::move(content)})}}}, {"timestamp", time > 0 ? std::format("{:%FT%TZ}", when) : ""}, {"isApiErrorMessage", isProblem}});
        };
        for (const Json& item : PartOf(*turn, "items")) {
            const std::string type = TextOf(item, "type");
            if (type == "userMessage") {
                add("user", nullptr, began);
                past.back()["message"]["content"] = FromCodexInput(PartOf(item, "content"));
            } else if (type == "agentMessage") {
                add("assistant", {{"type", "text"}, {"text", TextOf(item, "text")}}, ended);
            } else if (type == "reasoning") {
                std::string thought;
                for (const Json& each : PartOf(item, "summary"))
                    if (each.is_string()) thought += (thought.empty() ? "" : "\n\n") + each.get<std::string>();
                if (!thought.empty()) add("assistant", {{"type", "thinking"}, {"thinking", thought}}, ended);
            } else if (IsTool(item)) {
                add("assistant", ToolUseOf(item), ended);
                if (TextOf(item, "status") != "inProgress") add("user", ToolAnswerOf(item), ended);
            }
        }
        const std::string status = TextOf(*turn, "status");
        if (status == "interrupted") add("user", {{"type", "text"}, {"text", "[Request interrupted by user]"}}, ended);
        if (const std::string why = TextOf(PartOf(*turn, "error"), "message"); status == "failed" && !why.empty()) add("assistant", {{"type", "text"}, {"text", why}}, ended, true);
    }
    return past;
}

/// The servers that the person turned on, as the settings of Codex have them. It puts these into the settings of the person, where one with the same name and
/// another kind stops the whole thread, so they have a name of their own. The editor asks about each use, so Codex does not ask too.
Json GivenServersOf(const LinkStart& start) {
    Json servers = Json::object();
    const fs::path python = start.given.empty() || start.server.empty() ? fs::path() : FindPython();
    if (python.empty()) return servers;
    for (const GivenServer& each : start.given)
        servers["nexteditor_" + each.name] = {
            {"command", PathText(python)},
            {"args", BridgeArguments(start, each)},
            {"env", {{"NEXTEDITOR", std::to_string(OwnId())}, {"NEXTEDITOR_CONVERSATION", start.asker}}},
            {"default_tools_approval_mode", "approve"},
        };
    return servers;
}

} // namespace

const std::vector<ProviderModeInfo>& CodexLink::Modes() {
    static const std::vector<ProviderModeInfo> modes = {
        {"default", "Default", "Asks before it changes a file or runs a command that does more than read."},
        {"acceptEdits", "Accept edits", "Changes the files of the folder by itself. Asks before a command that does more than read."},
        {"auto", "Auto", "Changes the files of the folder and runs commands in its sandbox by itself. Asks for the internet and for other files."},
        {"plan", "Plan", "Looks at the files and changes nothing."},
    };
    return modes;
}

void CodexLink::TellMode() { m_events.push_back({{"type", "system"}, {"subtype", "status"}, {"permissionMode", m_mode}}); }

bool CodexLink::NeedsNewStart(const std::string& mode) const { return KnownMode(mode, true) != m_mode; }

void CodexLink::SetMode(const std::string&) { TellMode(); }

void CodexLink::Fail(const std::string& why) {
    End();
    m_lastWords = why;
    m_events.push_back({{"type", "result"}, {"is_error", true}, {"result", why}});
}

fs::path CodexLink::Find() {
    const fs::path appData = EnvPath(L"APPDATA");
    const fs::path home = EnvPath(L"USERPROFILE");
    std::vector<fs::path> extra;
    if (!appData.empty()) extra.push_back(appData / "npm/codex.cmd");
    if (!home.empty()) {
        extra.push_back(home / ".cargo/bin/codex.exe");
        extra.push_back(home / ".local/bin/codex.exe");
    }
    return FindCliOnSystem({"codex.exe", "codex.cmd"}, extra);
}

std::string CodexLink::Start(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels) {
    if (start.program.empty()) return "Codex CLI was not found on this computer";
    m_replies.clear();
    m_permissions.clear();
    m_changes.clear();
    m_events.clear();
    m_waitingPrompts.clear();
    m_lastWords.clear();
    m_threadId.clear();
    m_activeTurnId.clear();
    m_helperTurns.clear();
    m_liveKind.clear();
    m_liveIndex = 0;
    m_isReady = false;
    m_turnActive = false;
    m_model = start.model;
    m_mode = KnownMode(start.mode, start.canBypass);
    m_effort = start.effort;

    std::vector<std::string> arguments = start.args;
    if (arguments.empty()) arguments = {"app-server"};
    arguments.insert(arguments.begin(), {"-c", TrustOf(start.folder)});
    fs::path executable = start.program;
    if (!PrepareProgramLaunch(executable, arguments)) return "Could not prepare Codex CLI executable";

    const std::wstring env = VariablesOfAgent(start.program, start.envHomeVar.empty() ? "CODEX_HOME" : start.envHomeVar, start.account);
    if (!m_process.Start(executable, arguments, start.folder, env, [](void* started) { GetAgentCeiling().Hold(started); }))
        return "Codex CLI could not be started";

    SendRpc("initialize",
            {{"clientInfo", {{"name", "nexteditor"}, {"title", "NextEditor"}, {"version", "0.1"}}}},
            [this, start, onSession = std::move(onSession), onModels = std::move(onModels)](const Json& msg) mutable {
                if (msg.contains("error")) return Fail(TextOf(PartOf(msg, "error"), "message"));
                SendNotification("initialized", Json::object());
                // Codex opens a thread also without a login, and says it only after the message, with several tries.
                SendRpc("account/read", Json::object(), [this, start, onSession = std::move(onSession), onModels = std::move(onModels)](const Json& told) mutable {
                    const Json& account = PartOf(told, "result");
                    if (FlagOf(account, "requiresOpenaiAuth") && !PartOf(account, "account").is_object()) return Fail("Codex is not logged in with this account. Log in on the page \"Accounts and limits\", and send the message again");
                    OpenThread(start, std::move(onSession), std::move(onModels));
                });
            });
    return "";
}

void CodexLink::OpenThread(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels) {
    const bool resume = start.goesOn && !start.session.empty();
    Json params = {
        {"cwd", PathText(start.folder)},
        {"approvalPolicy", ApprovalPolicyOf(m_mode)},
        {"sandbox", SandboxOf(m_mode)},
        {"approvalsReviewer", "user"}, // for some accounts another model answers the questions
    };
    if (!start.model.empty()) params["model"] = start.model;
    if (Json servers = GivenServersOf(start); !servers.empty()) params["config"] = {{"mcp_servers", std::move(servers)}};
    if (resume) params["threadId"] = start.session, params["excludeTurns"] = true; // Codex wants them asked for by pages

    const std::string method = resume ? "thread/resume" : "thread/start";
    SendRpc(method, std::move(params),
            [this, onSession = std::move(onSession), onModels = std::move(onModels), fallbackStart = start](const Json& msg) mutable {
                if (msg.contains("error")) {
                    const bool wasOld = fallbackStart.goesOn && !fallbackStart.session.empty();
                    // Nothing waits for a new one, so the old one stays the one of this conversation, and the next start or message tries it again.
                    if (wasOld && m_waitingPrompts.empty()) return Fail("This conversation could not be opened again: " + TextOf(PartOf(msg, "error"), "message"));
                    if (wasOld) {
                        fallbackStart.goesOn = false;
                        fallbackStart.session.clear();
                        OpenThread(fallbackStart, std::move(onSession), std::move(onModels));
                        return;
                    }
                    return Fail(TextOf(PartOf(msg, "error"), "message"));
                }
                const Json& res = PartOf(msg, "result");
                if (HasMoreRights(res, m_mode)) {
                    const auto mode = std::ranges::find(Modes(), m_mode, &ProviderModeInfo::id);
                    return Fail(std::format("Codex started with more rights than \"{}\" has, so it was stopped. Look at the approvals and the sandbox in its own settings", mode->name));
                }
                m_threadId = TextOf(PartOf(res, "thread"), "id");
                if (m_threadId.empty()) m_threadId = TextOf(res, "threadId");
                if (onSession && !m_threadId.empty()) onSession(m_threadId);

                const std::string currentModel = TextOf(res, "model");
                SendRpc("model/list", Json::object(), [this, onModels = std::move(onModels), currentModel](const Json& listMsg) {
                    if (!onModels) return;
                    std::vector<ProviderModelInfo> models;
                    const Json& data = PartOf(PartOf(listMsg, "result"), "data");
                    if (data.is_array()) {
                        for (const Json& each : data) {
                            const std::string id = TextOf(each, "id");
                            const std::string name = TextOf(each, "displayName");
                            if (!id.empty()) models.push_back({id, name.empty() ? id : name});
                        }
                    }
                    onModels(models, Modes(), currentModel, m_mode);
                });

                const auto begin = [this] {
                    m_isReady = true;
                    TellMode();
                    FlushWaiting();
                };
                if (!fallbackStart.goesOn || fallbackStart.session.empty() || fallbackStart.hasLines) return begin();
                // The next message waits for them, so that it comes after them. This costs no tokens: Codex reads its own files.
                SendRpc("thread/turns/list", {{"threadId", m_threadId}, {"limit", kMostTurns}, {"sortDirection", "desc"}, {"itemsView", "full"}}, [this, begin](const Json& told) {
                    const Json& turns = PartOf(PartOf(told, "result"), "data");
                    if (turns.is_array() && !turns.empty()) m_events.push_back({{"type", "system"}, {"subtype", "past"}, {"messages", PastOf(turns)}, {"is_cut", !TextOf(PartOf(told, "result"), "nextCursor").empty()}});
                    begin();
                });
            });
}

void CodexLink::End() {
    m_process.Kill();
    m_replies.clear();
    m_permissions.clear();
    m_changes.clear();
    m_waitingPrompts.clear();
    m_liveKind.clear();
    m_isReady = false;
    m_turnActive = false;
    m_activeTurnId.clear();
    m_helperTurns.clear();
}

void CodexLink::SendRpc(const std::string& method, Json params, std::function<void(const Json&)> onReply) {
    const int id = m_nextRpcId++;
    if (onReply) m_replies[id] = std::move(onReply);
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", std::move(params)}}));
}

void CodexLink::SendNotification(const std::string& method, Json params) {
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"method", method}, {"params", std::move(params)}}));
}

void CodexLink::FlushWaiting() {
    if (!m_isReady || m_turnActive || m_waitingPrompts.empty()) return;
    Json next = std::move(m_waitingPrompts.front());
    m_waitingPrompts.erase(m_waitingPrompts.begin());
    SendPrompt(next);
}

void CodexLink::SendPrompt(const Json& content, const std::string&) {
    if (!m_isReady || m_turnActive) {
        m_waitingPrompts.push_back(content);
        return;
    }
    m_turnActive = true;
    m_stopsTurn = m_isStopped = false;
    Json params = {{"threadId", m_threadId}, {"input", ToCodexInput(content)}};
    if (!m_model.empty()) params["model"] = m_model;
    if (!m_effort.empty()) params["effort"] = m_effort;
    SendRpc("turn/start", std::move(params), [this](const Json& msg) {
        if (msg.contains("error")) {
            m_turnActive = false;
            m_events.push_back({{"type", "result"}, {"is_error", true}, {"result", TextOf(PartOf(msg, "error"), "message")}});
            return FlushWaiting();
        }
        const Json& res = PartOf(msg, "result");
        m_activeTurnId = TextOf(PartOf(res, "turn"), "id");
        if (m_activeTurnId.empty()) m_activeTurnId = TextOf(res, "turnId");
        if (std::exchange(m_stopsTurn, false)) Interrupt();
    });
}

void CodexLink::Interrupt() {
    m_isStopped = true;
    for (const auto& [thread, turn] : m_helperTurns) SendRpc("turn/interrupt", {{"threadId", thread}, {"turnId", turn}}); // they go on without the turn that began them
    if (!m_turnActive && !m_waitingPrompts.empty()) { // Codex has no turn yet, so what waits to begin one does not go
        m_waitingPrompts.clear();
        m_events.push_back({{"type", "result"}, {"is_error", false}, {"stop_reason", "interrupted"}});
        return;
    }
    if (!m_turnActive) return;
    if (m_activeTurnId.empty()) return void(m_stopsTurn = true); // the turn has no name yet, and without one nothing stops it
    SendRpc("turn/interrupt", {{"threadId", m_threadId}, {"turnId", m_activeTurnId}});
}

void CodexLink::AnswerPermission(const std::string& requestId, const Json& answer) {
    const auto found = m_permissions.find(requestId);
    if (found == m_permissions.end()) return;
    const Json rpcId = std::move(found->second);
    m_permissions.erase(found);

    const bool allow = TextOf(answer, "behavior") == "allow";
    const bool always = PartOf(answer, "updatedPermissions").is_array() && !PartOf(answer, "updatedPermissions").empty();
    const char* decision = allow ? (always ? "acceptForSession" : "accept") : FlagOf(answer, "interrupt") ? "cancel" : "decline"; // after "decline" the turn goes on
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"id", rpcId}, {"result", {{"decision", decision}}}}));
    if (!allow && FlagOf(answer, "interrupt") && !m_helperTurns.empty()) Interrupt(); // "cancel" ends only the turn that asked, which can be the one of a helper
}

void CodexLink::CloseLiveBlock(std::vector<Json>& out) {
    if (m_liveKind.empty()) return;
    out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_stop"}, {"index", m_liveIndex}}}});
    m_liveKind.clear();
}

void CodexLink::HandleNotification(const std::string& method, const Json& params, std::vector<Json>& out) {
    const bool isOfThread = TextOf(params, "threadId") == m_threadId; // a helper of Codex has a thread of its own, and its words and its end are not ours
    if (method == "item/agentMessage/delta" || method == "item/reasoning/summaryTextDelta" || method == "item/reasoning/textDelta") {
        const bool isThought = method != "item/agentMessage/delta";
        const std::string target = isThought ? "thinking" : "text";
        const std::string delta = TextOf(params, "delta");
        if (!isOfThread || delta.empty()) return;
        if (m_liveKind != target) {
            CloseLiveBlock(out);
            m_liveKind = target;
            ++m_liveIndex;
            out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_start"}, {"index", m_liveIndex}, {"content_block", {{"type", target}}}}}});
        }
        const char* deltaType = isThought ? "thinking_delta" : "text_delta";
        const char* field = isThought ? "thinking" : "text";
        out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_delta"}, {"index", m_liveIndex}, {"delta", {{"type", deltaType}, {field, delta}}}}}});
        return;
    }

    if (!isOfThread && (method == "turn/started" || method == "turn/completed")) {
        const std::string thread = TextOf(params, "threadId"), turn = TextOf(PartOf(params, "turn"), "id");
        if (method == "turn/completed") m_helperTurns.erase(thread);
        else if (m_isStopped) SendRpc("turn/interrupt", {{"threadId", thread}, {"turnId", turn}}); // it began as the person stopped the work
        else m_helperTurns[thread] = turn;
        return;
    }

    if (method == "thread/tokenUsage/updated") {
        const Json& usage = PartOf(params, "tokenUsage");
        const Json& last = PartOf(usage, "last"); // what the context holds now, where `total` counts each request again
        if (!isOfThread || !last.is_object()) return;
        // Codex counts the cache in the input and the thoughts in the output, and the editor shows each apart.
        const double cached = NumberOf(last, "cachedInputTokens"), thought = NumberOf(last, "reasoningOutputTokens");
        Json told = {{"inputTokens", NumberOf(last, "inputTokens") - cached}, {"cachedInputTokens", cached}, {"outputTokens", NumberOf(last, "outputTokens") - thought}, {"reasoningTokens", thought}, {"totalTokens", NumberOf(last, "totalTokens")}};
        if (const Json& most = PartOf(usage, "modelContextWindow"); most.is_number()) told["maxTokens"] = most;
        out.push_back({{"type", "system"}, {"subtype", "context_usage"}, {"usage", std::move(told)}});
        return;
    }

    if (method == "serverRequest/resolved") {
        const std::string requestId = RpcIdKey(PartOf(params, "requestId"));
        if (m_permissions.erase(requestId) > 0) out.push_back({{"type", "control_cancel_request"}, {"request_id", requestId}}); // it was closed without the person
        return;
    }

    if (method == "error") {
        const std::string why = TextOf(PartOf(params, "error"), "message");
        if (!isOfThread) return;
        CloseLiveBlock(out);
        out.push_back({{"type", "system"}, {"subtype", "agent_error"}, {"goes_on", FlagOf(params, "willRetry")}, {"text", why.empty() ? "Codex had a problem and did not say which" : why}});
        return;
    }

    if (method == "item/started") {
        const Json& item = PartOf(params, "item");
        if (TextOf(item, "type") == "agentMessage" && isOfThread) CloseLiveBlock(out); // two messages can come with nothing between them
        if (IsTool(item)) {
            CloseLiveBlock(out);
            if (TextOf(item, "type") == "fileChange") m_changes[TextOf(item, "id")] = PartOf(item, "changes");
            Json use = ToolUseOf(item);
            out.push_back({{"type", "assistant"}, {"message", {{"content", Json::array({std::move(use)})}}}});
        }
        return;
    }

    if (method == "item/completed") {
        const Json& item = PartOf(params, "item");
        if (IsTool(item)) {
            CloseLiveBlock(out);
            m_changes.erase(TextOf(item, "id"));
            out.push_back({{"type", "user"}, {"message", {{"content", Json::array({ToolAnswerOf(item)})}}}});
        }
        return;
    }

    if (method == "turn/completed") {
        CloseLiveBlock(out);
        m_turnActive = false;
        m_activeTurnId.clear();
        m_changes.clear();
        const Json& turn = PartOf(params, "turn");
        const std::string status = TextOf(turn, "status");
        const bool isError = status == "failed";
        Json evt = {{"type", "result"}, {"is_error", isError}, {"stop_reason", status}};
        if (isError) evt["result"] = TextOf(PartOf(turn, "error"), "message");
        out.push_back(std::move(evt));
        FlushWaiting();
        return;
    }
}

void CodexLink::HandleApprovalRequest(const std::string& method, const Json& message, std::vector<Json>& out) {
    CloseLiveBlock(out);
    const Json& id = PartOf(message, "id");
    // A yes lifts the sandbox of Codex, also the one that only reads, so in this mode there is nothing to ask the person.
    if (m_mode == "plan") return void(m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"decision", "decline"}}}})));
    const std::string requestId = RpcIdKey(id);
    const Json& params = PartOf(message, "params");
    m_permissions[requestId] = id;

    const bool isCommand = method == "item/commandExecution/requestApproval";
    std::string toolName = ShellOf(TextOf(params, "command"));
    Json input = {{"command", ShownCommand(TextOf(params, "command"))}};
    if (!isCommand) {
        const auto found = m_changes.find(TextOf(params, "itemId"));
        Json use = UseOfChanges(found == m_changes.end() ? Json() : found->second);
        toolName = use["name"], input = std::move(use["input"]);
        // Only here Codex waits: without a question it writes at once, and saving the text of the editor after that would undo it.
        out.push_back({{"type", "system"}, {"subtype", "pre_tool_use"}, {"tool_name", toolName}, {"input", input}});
    }

    out.push_back({
        {"type", "control_request"},
        {"request_id", requestId},
        {"request",
         {
             {"subtype", "can_use_tool"},
             {"tool_use_id", TextOf(params, "itemId")},
             {"tool_name", toolName},
             {"kind", isCommand ? "execute" : "edit"},
             {"input", std::move(input)},
             {"permission_suggestions", Json::array()},
             {"decision_reason", TextOf(params, "reason")},
         }},
    });
}

void CodexLink::HandleRpcMessage(const Json& message, std::vector<Json>& out) {
    const std::string method = TextOf(message, "method");

    if (method.empty() && message.contains("id")) {
        const Json& idVal = PartOf(message, "id");
        if (idVal.is_number_integer()) {
            const int id = idVal.get<int>();
            if (const auto found = m_replies.find(id); found != m_replies.end()) {
                const auto callback = std::move(found->second);
                m_replies.erase(found);
                callback(message);
                return;
            }
        }
        return;
    }

    if (message.contains("id") && (method == "item/commandExecution/requestApproval" || method == "item/fileChange/requestApproval")) {
        HandleApprovalRequest(method, message, out);
        return;
    }

    if (!method.empty() && message.contains("id")) return void(m_process.SendLine(AnswerToUnknown(message)));
    if (!method.empty()) HandleNotification(method, PartOf(message, "params"), out);
}

std::vector<Json> CodexLink::Read() {
    std::vector<Json> messages = std::exchange(m_events, {});
    for (const std::string& line : m_process.ReadLines()) {
        Json message = Json::parse(line, nullptr, false);
        if (!message.is_object()) {
            if (!line.empty()) m_lastWords = line;
            continue;
        }
        HandleRpcMessage(message, messages);
        std::ranges::move(std::exchange(m_events, {}), std::back_inserter(messages));
    }
    return messages;
}

} // namespace next

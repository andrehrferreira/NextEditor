#include "agent/codex_link.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "platform/places.h"
#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

std::string RpcIdKey(const Json& id) {
    if (id.is_number_integer()) return std::to_string(id.get<int64_t>());
    if (id.is_string()) return id.get<std::string>();
    return OneLine(id);
}

/// The mode of Codex for one of the editor. What it does not have is the one that asks.
std::string KnownMode(const std::string& mode, bool canBypass) {
    if (mode == "plan" || mode == "auto" || (mode == "bypassPermissions" && canBypass)) return mode;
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

} // namespace

const std::vector<ProviderModeInfo>& CodexLink::Modes() {
    static const std::vector<ProviderModeInfo> modes = {
        {"default", "Ask before edits", "Asks before it changes a file or runs a command that does more than read."},
        {"auto", "Auto", "Changes the files of the folder and runs commands in its sandbox by itself. Asks for the internet and for other files."},
        {"plan", "Read only", "Looks at the files and changes nothing."},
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
    const fs::path appData = PathFrom(Variable("APPDATA"));
    const fs::path home = HomeFolder();
    std::vector<fs::path> extra;
    if (!appData.empty()) extra.push_back(appData / "npm/codex.cmd");
    if (!home.empty()) {
        extra.push_back(home / (std::string(".cargo/bin/codex") + kProgramEnding));
        extra.push_back(home / (std::string(".local/bin/codex") + kProgramEnding));
    }
    return FindCliOnSystem({std::string("codex") + kProgramEnding, "codex.cmd"}, extra);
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
    m_liveKind.clear();
    m_liveIndex = 0;
    m_isReady = false;
    m_turnActive = false;
    m_model = start.model;
    m_mode = KnownMode(start.mode, start.canBypass);
    m_effort = start.effort;

    std::vector<std::string> arguments = start.args;
    if (arguments.empty()) arguments = {"app-server"};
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
                OpenThread(start, std::move(onSession), std::move(onModels));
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
    if (resume) params["threadId"] = start.session;

    const std::string method = resume ? "thread/resume" : "thread/start";
    SendRpc(method, std::move(params),
            [this, onSession = std::move(onSession), onModels = std::move(onModels), fallbackStart = start](const Json& msg) mutable {
                if (msg.contains("error")) {
                    if (fallbackStart.goesOn && !fallbackStart.session.empty()) {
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

                m_isReady = true;
                TellMode();
                FlushWaiting();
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
    m_stopsTurn = false;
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
}

void CodexLink::CloseLiveBlock(std::vector<Json>& out) {
    if (m_liveKind.empty()) return;
    out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_stop"}, {"index", m_liveIndex}}}});
    m_liveKind.clear();
}

void CodexLink::HandleNotification(const std::string& method, const Json& params, std::vector<Json>& out) {
    if (method == "item/agentMessage/delta" || method == "item/reasoning/summaryTextDelta" || method == "item/reasoning/textDelta") {
        const bool isThought = method != "item/agentMessage/delta";
        const std::string target = isThought ? "thinking" : "text";
        const std::string delta = TextOf(params, "delta");
        if (delta.empty()) return;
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

    if (method == "item/started") {
        const Json& item = PartOf(params, "item");
        const std::string type = TextOf(item, "type");
        if (type == "commandExecution" || type == "fileChange" || type == "mcpToolCall") {
            CloseLiveBlock(out);
            const std::string id = TextOf(item, "id");
            std::string name = type == "commandExecution" ? "Bash" : type == "fileChange" ? "Edit" : TextOf(item, "tool");
            if (name.empty()) name = type;
            Json input = Json::object();
            if (type == "commandExecution") input["command"] = TextOf(item, "command");
            else if (type == "fileChange") input["changes"] = m_changes[id] = PartOf(item, "changes");
            else if (PartOf(item, "arguments").is_object()) input = PartOf(item, "arguments");
            out.push_back({{"type", "system"}, {"subtype", "pre_tool_use"}, {"tool_name", name}, {"input", input}});
            out.push_back({{"type", "assistant"}, {"message", {{"content", Json::array({{{"type", "tool_use"}, {"id", id}, {"name", name}, {"input", input}}})}}}});
        }
        return;
    }

    if (method == "item/completed") {
        const Json& item = PartOf(params, "item");
        const std::string type = TextOf(item, "type");
        if (type == "commandExecution" || type == "fileChange" || type == "mcpToolCall") {
            CloseLiveBlock(out);
            const std::string id = TextOf(item, "id");
            m_changes.erase(id);
            std::string output = TextOf(item, "aggregatedOutput");
            if (output.empty()) output = TextOf(item, "output");
            const bool isError = TextOf(item, "status") == "failed";
            out.push_back({{"type", "user"}, {"message", {{"content", Json::array({{{"type", "tool_result"}, {"tool_use_id", id}, {"content", output}, {"is_error", isError}}})}}}});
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
        if (const Json& usage = PartOf(params, "tokenUsage"); usage.is_object()) evt["usage"] = usage;
        out.push_back(std::move(evt));
        FlushWaiting();
        return;
    }
}

void CodexLink::HandleApprovalRequest(const std::string& method, const Json& message, std::vector<Json>& out) {
    CloseLiveBlock(out);
    const Json& id = PartOf(message, "id");
    const std::string requestId = RpcIdKey(id);
    const Json& params = PartOf(message, "params");
    m_permissions[requestId] = id;

    const bool isCommand = method == "item/commandExecution/requestApproval";
    const std::string toolName = isCommand ? "Bash" : "Edit";
    Json input = Json::object();
    if (isCommand) input["command"] = TextOf(params, "command");
    else if (const auto found = m_changes.find(TextOf(params, "itemId")); found != m_changes.end()) input["changes"] = found->second;

    out.push_back({
        {"type", "control_request"},
        {"request_id", requestId},
        {"request",
         {
             {"subtype", "can_use_tool"},
             {"tool_use_id", TextOf(params, "itemId")},
             {"tool_name", toolName},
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

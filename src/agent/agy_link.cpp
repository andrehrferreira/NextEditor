#include "agent/agy_link.h"
#include "agent/claude_link.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "platform/places.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <format>
#include <sstream>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Without a folder it runs in the one of the person, never in the one that the editor was started from.
bool StartAgySubcommand(ChildProcess& process, const fs::path& program, std::vector<std::string> arguments, const fs::path& folder = {}) {
    if (program.empty()) return false;
    fs::path executable = program;
    if (program.extension() == ".py") {
        executable = FindPython();
        if (executable.empty()) return false;
        arguments.insert(arguments.begin(), PathText(program));
    }
    return process.Start(executable, arguments, folder.empty() ? HomeFolder() : folder, {}, [](void* started) { GetAgentCeiling().Hold(started); });
}

/// Builds the ACP mcpServers entry for NextEditor's embedded MCP server.
Json BuildMcpServers(const fs::path& server, const fs::path& python) {
    if (server.empty() || python.empty()) return Json::array();
    return Json::array({{
        {"name", "nexteditor"},
        {"command", PathText(python)},
        {"args", Json::array({PathText(server), "--inside"})},
        {"env", Json::array({{{"name", "NEXTEDITOR"}, {"value", std::to_string(OwnId())}}})},
    }});
}

/// Converts Claude-style user content blocks into ACP prompt blocks.
Json ToAcpPromptBlocks(const Json& content) {
    Json blocks = Json::array();
    if (content.is_string()) {
        blocks.push_back({{"type", "text"}, {"text", content.get<std::string>()}});
        return blocks;
    }
    if (!content.is_array()) return blocks;
    for (const Json& part : content) {
        const std::string type = TextOf(part, "type");
        if (type == "text") {
            const std::string text = TextOf(part, "text");
            if (!text.empty()) blocks.push_back({{"type", "text"}, {"text", text}});
        } else if (type == "image") {
            const Json& source = PartOf(part, "source");
            const std::string data = TextOf(source, "data");
            const std::string mime = TextOf(source, "media_type");
            if (!data.empty()) blocks.push_back({{"type", "image"}, {"data", data}, {"mimeType", mime.empty() ? "image/png" : mime}});
        }
    }
    return blocks;
}

/// Extracts plain text from an ACP tool_call_update content array or string.
std::string ToolUpdateText(const Json& update) {
    const Json& content = PartOf(update, "content");
    if (content.is_string()) return content.get<std::string>();
    std::string text;
    if (content.is_array()) {
        for (const Json& item : content) {
            const std::string type = TextOf(item, "type");
            if (type == "content") {
                const Json& inner = PartOf(item, "content");
                if (const std::string chunk = TextOf(inner, "text"); !chunk.empty()) text += (text.empty() ? "" : "\n") + chunk;
            } else if (type == "text") {
                if (const std::string chunk = TextOf(item, "text"); !chunk.empty()) text += (text.empty() ? "" : "\n") + chunk;
            }
        }
    }
    if (text.empty()) {
        const Json& rawOutput = PartOf(update, "rawOutput");
        if (rawOutput.is_string()) text = rawOutput.get<std::string>();
        else if (!rawOutput.is_null()) text = OneLine(rawOutput);
    }
    return text;
}

std::string RpcIdKey(const Json& id) {
    if (id.is_number_integer()) return std::to_string(id.get<int64_t>());
    if (id.is_string()) return id.get<std::string>();
    return OneLine(id);
}

int64_t ParseIsoUtc(const std::string& text) {
    if (text.size() < 19) return 0;
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
    const std::chrono::sys_days date = std::chrono::year(year) / month / day;
    const int64_t epoch = date.time_since_epoch().count() * int64_t{86400} + hour * 3600 + minute * 60 + second;
    return std::max<int64_t>(epoch, 0);
}

} // namespace

std::string AgyLink::ToAgyMode(const std::string& mode) {
    if (mode == "acceptEdits") return "accept-edits";
    if (mode == "auto" || mode == "plan" || mode == "default") return mode;
    return "default";
}

std::string AgyLink::FromAgyMode(const std::string& mode) {
    if (mode == "accept-edits") return "acceptEdits";
    if (mode == "auto" || mode == "plan" || mode == "default") return mode;
    return "default";
}

fs::path AgyLink::Find() {
    std::error_code problem;
    if (const fs::path found = FindInPath("agy"); !found.empty()) return found;
    // Where its installer puts it on Windows, and on Linux.
    for (const fs::path& candidate : {PathFrom(Variable("LOCALAPPDATA")) / "agy/bin/agy.exe", HomeFolder() / ".local/bin/agy"})
        if (candidate.is_absolute() && fs::is_regular_file(candidate, problem)) return candidate;
    return {};
}

std::string AgyLink::Start(const AgyStart& start, SessionCallback onSession, ModelsCallback onModels) {
    if (start.program.empty()) return "Antigravity CLI (agy) was not found on this computer";
    m_replies.clear();
    m_permissions.clear();
    m_waitingPrompts.clear();
    m_lastWords.clear();
    m_sessionId.clear();
    m_liveKind.clear();
    m_liveIndex = 0;
    m_isReady = false;
    m_turnActive = false;
    m_activePromptId = -1;
    m_wasCancelled = false;
    m_pendingModel = start.model;
    m_pendingMode = start.mode;

    std::vector<std::string> arguments = {"acp", "--stdio"};
    if (!start.account.empty()) {
        arguments.emplace_back("--gemini-dir");
        arguments.push_back(PathText(start.account));
        arguments.emplace_back("--app-data-dir");
        arguments.push_back(PathText(start.account / "antigravity-cli"));
    }
    if (start.canBypass && start.mode == "bypassPermissions") arguments.emplace_back("--dangerously-skip-permissions");

    fs::path executable = start.program;
    if (start.program.extension() == ".py") {
        executable = FindPython();
        if (executable.empty()) return "Python was not found to run the test agent";
        arguments.insert(arguments.begin(), PathText(start.program));
    }

    if (!m_process.Start(executable, arguments, start.folder, {}, [](void* started) { GetAgentCeiling().Hold(started); }))
        return "Antigravity CLI (agy) could not be started";

    SendRpc("initialize",
            {
                {"protocolVersion", 1},
                {"clientCapabilities", Json::object()},
                {"clientInfo", {{"name", "nexteditor"}, {"version", "0.1"}}},
            },
            [this, start, onSession = std::move(onSession), onModels = std::move(onModels)](const Json& msg) mutable {
                if (msg.contains("error")) {
                    m_lastWords = TextOf(PartOf(msg, "error"), "message");
                    return;
                }
                OpenSession(start, std::move(onSession), std::move(onModels));
            });
    return "";
}

void AgyLink::OpenSession(const AgyStart& start, SessionCallback onSession, ModelsCallback onModels) {
    const fs::path python = FindPython();
    Json params = {
        {"cwd", PathText(start.folder)},
        {"mcpServers", BuildMcpServers(start.server, python)},
        {"_meta", {{"antigravity", {{"systemPrompt", {{"append", EditorAgentRole()}}}}}}},
    };
    const bool resume = start.goesOn && !start.session.empty();
    if (resume) params["sessionId"] = start.session;

    const std::string method = resume ? "session/load" : "session/new";
    SendRpc(method, std::move(params),
            [this, onSession = std::move(onSession), onModels = std::move(onModels), fallbackStart = start](const Json& msg) mutable {
                if (msg.contains("error")) {
                    // Fallback to a fresh session if the previous session cannot be loaded.
                    if (fallbackStart.goesOn && !fallbackStart.session.empty()) {
                        fallbackStart.goesOn = false;
                        fallbackStart.session.clear();
                        OpenSession(fallbackStart, std::move(onSession), std::move(onModels));
                        return;
                    }
                    m_lastWords = TextOf(PartOf(msg, "error"), "message");
                    return;
                }
                const Json& result = PartOf(msg, "result");
                m_sessionId = TextOf(result, "sessionId");
                if (onSession && !m_sessionId.empty()) onSession(m_sessionId);

                std::vector<AgyModelInfo> models;
                const Json& modelsObj = PartOf(result, "models");
                const std::string currentModel = TextOf(modelsObj, "currentModelId");
                for (const Json& each : PartOf(modelsObj, "availableModels")) {
                    const std::string id = TextOf(each, "modelId");
                    const std::string name = TextOf(each, "name");
                    if (!id.empty()) models.push_back({id, name.empty() ? id : name});
                }
                std::vector<AgyModeInfo> modes;
                const Json& modesObj = PartOf(result, "modes");
                for (const Json& each : PartOf(modesObj, "availableModes")) {
                    const std::string id = FromAgyMode(TextOf(each, "id"));
                    const std::string name = TextOf(each, "name");
                    const std::string desc = TextOf(each, "description");
                    if (!id.empty()) modes.push_back({id, name.empty() ? id : name, desc});
                }
                const std::string currentMode = FromAgyMode(TextOf(modesObj, "currentModeId"));
                if (onModels) onModels(models, modes, currentModel, currentMode);

                m_isReady = true;
                if (!m_pendingModel.empty()) SetModel(m_pendingModel);
                if (!m_pendingMode.empty() && m_pendingMode != "bypassPermissions") SetMode(m_pendingMode);
                if (!m_pendingEffort.empty()) SetEffort(m_pendingEffort);
                FlushWaiting();
            });
}

void AgyLink::End() {
    m_process.Kill();
    m_replies.clear();
    m_permissions.clear();
    m_waitingPrompts.clear();
    m_liveKind.clear();
    m_isReady = false;
    m_turnActive = false;
    m_activePromptId = -1;
    m_wasCancelled = false;
}

void AgyLink::SendRpc(const std::string& method, Json params, std::function<void(const Json&)> onReply) {
    const int id = m_nextRpcId++;
    if (onReply) m_replies[id] = std::move(onReply);
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", std::move(params)}}));
}

void AgyLink::SendNotification(const std::string& method, Json params) {
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"method", method}, {"params", std::move(params)}}));
}

void AgyLink::FlushWaiting() {
    if (!m_isReady || m_turnActive || m_waitingPrompts.empty()) return;
    Json next = std::move(m_waitingPrompts.front());
    m_waitingPrompts.erase(m_waitingPrompts.begin());
    SendPrompt(next);
}

void AgyLink::SendPrompt(const Json& content) {
    if (!m_isReady || m_turnActive) {
        m_waitingPrompts.push_back(content);
        return;
    }
    m_turnActive = true;
    m_wasCancelled = false;
    m_activePromptId = m_nextRpcId;
    SendRpc("session/prompt",
            {
                {"sessionId", m_sessionId},
                {"prompt", ToAcpPromptBlocks(content)},
            });
}

void AgyLink::Interrupt() {
    if (!m_isReady || m_sessionId.empty()) return;
    m_wasCancelled = true;
    SendNotification("session/cancel", {{"sessionId", m_sessionId}});
}

void AgyLink::SetModel(const std::string& model) {
    m_pendingModel = model;
    if (!m_isReady || m_sessionId.empty() || model.empty()) return;
    SendRpc("session/set_model", {{"sessionId", m_sessionId}, {"modelId", model}});
}

void AgyLink::SetMode(const std::string& mode) {
    m_pendingMode = mode;
    if (!m_isReady || m_sessionId.empty() || mode == "bypassPermissions") return;
    SendRpc("session/set_mode", {{"sessionId", m_sessionId}, {"modeId", ToAgyMode(mode)}});
}

void AgyLink::SetEffort(const std::string& effort) {
    m_pendingEffort = effort;
    if (!m_isReady || m_sessionId.empty() || effort.empty()) return;
    SendRpc("session/set_config_option", {{"sessionId", m_sessionId}, {"configId", "thought_level"}, {"value", effort}});
}

std::vector<AgyUsageLimit> AgyLink::ParseUsage(const std::string& text) {
    std::vector<AgyUsageLimit> limits;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> cols;
        size_t start = 0;
        while (true) {
            const size_t tab = line.find('\t', start);
            if (tab == std::string::npos) {
                cols.push_back(line.substr(start));
                break;
            }
            cols.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        if (cols.size() < 3) continue;
        AgyUsageLimit entry;
        entry.group = cols[0];
        entry.window = cols[1];
        if (cols[2] == "disabled") {
            entry.disabled = true;
        } else {
            double remaining = 0;
            try {
                remaining = std::stod(cols[2]);
            } catch (...) {
                continue;
            }
            entry.used = std::clamp(1.0 - (remaining / 100.0), 0.0, 1.0);
        }
        if (cols.size() >= 4 && !cols[3].empty()) entry.returns = ParseIsoUtc(cols[3]);
        limits.push_back(std::move(entry));
    }
    return limits;
}

std::vector<AgyModelInfo> AgyLink::ParseModels(const std::string& text) {
    std::vector<AgyModelInfo> models;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        const std::string id = line.substr(0, tab);
        const std::string name = line.substr(tab + 1);
        models.push_back({id, name.empty() ? id : name});
    }
    return models;
}

bool AgyLink::AskModels(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"models"});
}

std::vector<AgyMcpServer> AgyLink::ParseServers(const std::string& text) {
    std::vector<AgyMcpServer> servers;
    std::istringstream stream(text);
    std::string line;
    bool pastHeader = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        std::istringstream row(line);
        AgyMcpServer entry;
        if (!(row >> entry.name >> entry.type >> entry.status)) continue;
        if (!pastHeader && entry.name == "NAME" && entry.type == "TYPE") {
            pastHeader = true;
            continue;
        }
        std::getline(row, entry.command);
        if (const size_t first = entry.command.find_first_not_of(" \t"); first != std::string::npos) entry.command = entry.command.substr(first);
        else entry.command.clear();
        servers.push_back(std::move(entry));
    }
    return servers;
}

bool AgyLink::AskServers(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"mcp", "list"});
}

bool AgyLink::SetServerEnabled(ChildProcess& process, const fs::path& program, const std::string& name, bool isOn) {
    if (name.empty()) return false;
    return StartAgySubcommand(process, program, {"mcp", isOn ? "enable" : "disable", name});
}

int64_t ParseLocalDateTime(const std::string& date, const std::string& time) {
    if (date.size() < 10 || time.size() < 5) return 0;
    std::tm tm{};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0;
    if (std::sscanf(date.c_str(), "%4d-%2d-%2d", &year, &month, &day) != 3) return 0;
    if (std::sscanf(time.c_str(), "%2d:%2d", &hour, &minute) != 2) return 0;
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_isdst = -1;
    const std::time_t epoch = std::mktime(&tm);
    return epoch > 0 ? static_cast<int64_t>(epoch) : 0;
}

std::vector<AgyConversationInfo> AgyLink::ParseConversations(const std::string& text) {
    std::vector<AgyConversationInfo> list;
    std::istringstream stream(text);
    std::string line;
    bool pastHeader = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream row(line);
        std::string id, sizeVal, sizeUnit, date, time, status;
        if (!(row >> id)) continue;
        if (!pastHeader && id == "ID") {
            pastHeader = true;
            continue;
        }
        if (!pastHeader) continue;
        if (!(row >> sizeVal >> sizeUnit >> date >> time >> status)) continue;
        if (id.size() < 8) continue;
        std::string title;
        std::getline(row, title);
        if (const size_t first = title.find_first_not_of(" \t"); first != std::string::npos) title = title.substr(first);
        else title.clear();
        list.push_back({std::move(id), ParseLocalDateTime(date, time), std::move(title)});
    }
    return list;
}

bool AgyLink::AskConversations(ChildProcess& process, const fs::path& program, int limit) {
    return StartAgySubcommand(process, program, {"conversations", "list", "--limit", std::to_string(limit)});
}

bool AgyLink::AskAside(ChildProcess& process, const fs::path& program, const fs::path& folder, const std::string& question) {
    if (question.empty()) return false;
    return StartAgySubcommand(process, program, {"-p", "--output-format", "text", "/btw " + question}, folder);
}

bool AgyLink::AskTitle(ChildProcess& process, const fs::path& program, const fs::path& folder, const std::string& prompt) {
    if (prompt.empty()) return false;
    const std::string request = "Reply with ONLY a concise 3-6 word title (no quotes, no punctuation at the end) for this user request:\n" + prompt.substr(0, 600);
    return StartAgySubcommand(process, program, {"-p", "--output-format", "text", "--disable-slash-commands", "--no-server", request}, folder);
}

bool AgyLink::OpenLogin(ChildProcess& process, const fs::path& program, bool isLogin) {
    if (program.empty()) return false;
    return process.StartInTerminal(program, {isLogin ? "login" : "logout"}, {}, HomeFolder());
}

bool AgyLink::AskUsage(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"usage"});
}

void AgyLink::AnswerPermission(const std::string& requestId, bool allow, bool always) {
    const auto found = m_permissions.find(requestId);
    if (found == m_permissions.end()) return;
    const PendingPermission pending = std::move(found->second);
    m_permissions.erase(found);

    Json outcome;
    if (allow) {
        const std::string optionId = always && !pending.allowAlways.empty() ? pending.allowAlways : pending.allowOnce;
        if (!optionId.empty()) outcome = {{"outcome", "selected"}, {"optionId", optionId}};
        else outcome = {{"outcome", "cancelled"}};
    } else if (!pending.rejectOnce.empty()) {
        outcome = {{"outcome", "selected"}, {"optionId", pending.rejectOnce}};
    } else {
        outcome = {{"outcome", "cancelled"}};
    }

    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"id", pending.rpcId}, {"result", {{"outcome", std::move(outcome)}}}}));
}

void AgyLink::CloseLiveBlock(std::vector<Json>& out) {
    if (m_liveKind.empty()) return;
    out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_stop"}, {"index", m_liveIndex}}}});
    m_liveKind.clear();
}

void AgyLink::HandleSessionUpdate(const Json& update, std::vector<Json>& out) {
    const std::string kind = TextOf(update, "sessionUpdate");
    if (kind == "user_message_chunk") {
        const std::string text = TextOf(PartOf(update, "content"), "text");
        if (text.empty()) return;
        CloseLiveBlock(out);
        out.push_back({
            {"type", "user"},
            {"message", {{"role", "user"}, {"content", Json::array({{{"type", "text"}, {"text", text}}})}}},
        });
        return;
    }

    if (kind == "agent_message_chunk" || kind == "agent_thought_chunk") {
        const bool isThought = kind == "agent_thought_chunk";
        const std::string target = isThought ? "thinking" : "text";
        const std::string text = TextOf(PartOf(update, "content"), "text");
        if (text.empty()) return;
        if (m_liveKind != target) {
            CloseLiveBlock(out);
            m_liveKind = target;
            ++m_liveIndex;
            out.push_back({
                {"type", "stream_event"},
                {"event", {{"type", "content_block_start"}, {"index", m_liveIndex}, {"content_block", {{"type", target}}}}},
            });
        }
        const char* deltaType = isThought ? "thinking_delta" : "text_delta";
        const char* field = isThought ? "thinking" : "text";
        out.push_back({
            {"type", "stream_event"},
            {"event", {{"type", "content_block_delta"}, {"index", m_liveIndex}, {"delta", {{"type", deltaType}, {field, text}}}}},
        });
        return;
    }

    if (kind == "tool_call") {
        CloseLiveBlock(out);
        const std::string id = TextOf(update, "toolCallId");
        std::string name = TextOf(update, "title");
        if (name.empty()) name = TextOf(update, "name");
        if (name.empty()) name = TextOf(update, "kind");
        if (name.empty()) name = "Tool";
        const Json input = PartOf(update, "rawInput").is_object() ? PartOf(update, "rawInput")
                           : PartOf(update, "args").is_object()   ? PartOf(update, "args")
                                                                  : Json::object();
        out.push_back({{"type", "system"}, {"subtype", "pre_tool_use"}, {"tool_name", name}, {"input", input}});
        out.push_back({
            {"type", "assistant"},
            {"message", {{"content", Json::array({{{"type", "tool_use"}, {"id", id}, {"name", name}, {"input", input}}})}}},
        });
        return;
    }

    if (kind == "tool_call_update") {
        const std::string status = TextOf(update, "status");
        if (status != "completed" && status != "failed") return;
        CloseLiveBlock(out);
        const std::string id = TextOf(update, "toolCallId");
        out.push_back({
            {"type", "user"},
            {"message", {{"content", Json::array({{{"type", "tool_result"}, {"tool_use_id", id}, {"content", ToolUpdateText(update)}, {"is_error", status == "failed"}}})}}},
        });
        return;
    }

    if (kind == "current_mode_update") {
        const std::string mode = FromAgyMode(TextOf(update, "currentModeId"));
        out.push_back({{"type", "system"}, {"subtype", "status"}, {"permissionMode", mode}});
        return;
    }

    if (kind == "available_commands_update") {
        Json commands = Json::array();
        for (const Json& each : PartOf(update, "availableCommands")) {
            const std::string name = TextOf(each, "name");
            if (name.empty()) continue;
            std::string hint = TextOf(PartOf(each, "input"), "hint");
            commands.push_back({{"name", name}, {"description", TextOf(each, "description")}, {"argumentHint", std::move(hint)}});
        }
        out.push_back({{"type", "system"}, {"subtype", "commands"}, {"commands", std::move(commands)}});
        return;
    }

    if (kind == "session_info_update") {
        const std::string title = TextOf(update, "title");
        if (!title.empty()) out.push_back({{"type", "system"}, {"subtype", "session_title_changed"}, {"title", title}});
        return;
    }

    if (kind == "usage_update") {
        const Json& usage = PartOf(update, "usage").is_object() ? PartOf(update, "usage") : update;
        out.push_back({{"type", "system"}, {"subtype", "context_usage"}, {"usage", usage}});
        return;
    }
}

void AgyLink::HandlePermissionRequest(const Json& message, std::vector<Json>& out) {
    CloseLiveBlock(out);
    const Json& id = PartOf(message, "id");
    const std::string requestId = RpcIdKey(id);
    const Json& params = PartOf(message, "params");
    const Json& toolCall = PartOf(params, "toolCall");

    PendingPermission pending;
    pending.rpcId = id;
    for (const Json& option : PartOf(params, "options")) {
        const std::string optId = TextOf(option, "optionId");
        const std::string optKind = TextOf(option, "kind");
        if (optKind == "allow_once" && pending.allowOnce.empty()) pending.allowOnce = optId;
        else if (optKind == "allow_always" && pending.allowAlways.empty()) pending.allowAlways = optId;
        else if (optKind == "reject_once" && pending.rejectOnce.empty()) pending.rejectOnce = optId;
    }
    m_permissions[requestId] = std::move(pending);

    const std::string toolUseId = TextOf(toolCall, "toolCallId");
    std::string toolName = TextOf(toolCall, "title");
    if (toolName.empty()) toolName = TextOf(toolCall, "kind");
    if (toolName.empty()) toolName = "Tool";
    const Json input = PartOf(toolCall, "rawInput").is_object() ? PartOf(toolCall, "rawInput") : Json::object();

    out.push_back({
        {"type", "control_request"},
        {"request_id", requestId},
        {"request",
         {
             {"subtype", "can_use_tool"},
             {"tool_use_id", toolUseId},
             {"tool_name", toolName},
             {"input", input},
             {"permission_suggestions", Json::array()},
             {"decision_reason", TextOf(params, "reason")},
         }},
    });
}

void AgyLink::HandleRpcMessage(const Json& message, std::vector<Json>& out) {
    const std::string method = TextOf(message, "method");

    // Incoming JSON-RPC response to one of our requests.
    if (method.empty() && message.contains("id")) {
        const Json& idVal = PartOf(message, "id");
        if (idVal.is_number_integer()) {
            const int id = idVal.get<int>();
            if (const auto found = m_replies.find(id); found != m_replies.end()) {
                CloseLiveBlock(out);
                const auto callback = std::move(found->second);
                m_replies.erase(found);
                callback(message);
                return;
            }
        }
        // Response to the active session/prompt request.
        if (m_turnActive && idVal.is_number_integer() && idVal.get<int>() == m_activePromptId) {
            CloseLiveBlock(out);
            m_turnActive = false;
            m_activePromptId = -1;
            if (message.contains("error")) {
                out.push_back({{"type", "result"}, {"is_error", true}, {"result", TextOf(PartOf(message, "error"), "message")}});
            } else {
                const Json& res = PartOf(message, "result");
                const std::string stopReason = TextOf(res, "stopReason");
                Json evt = {{"type", "result"}, {"is_error", false}, {"stop_reason", stopReason}};
                if (const Json& usage = PartOf(res, "usage"); usage.is_object()) evt["usage"] = usage;
                else if (const Json& turnUsage = PartOf(PartOf(PartOf(res, "_meta"), "antigravity"), "turnUsage"); turnUsage.is_object()) evt["usage"] = turnUsage;
                out.push_back(std::move(evt));
            }
            FlushWaiting();
        }
        return;
    }

    // Incoming server request (needs a JSON-RPC reply).
    if (method == "session/request_permission" && message.contains("id")) {
        HandlePermissionRequest(message, out);
        return;
    }

    // Incoming notification.
    if (method == "session/update") {
        HandleSessionUpdate(PartOf(PartOf(message, "params"), "update"), out);
        return;
    }
}

std::vector<Json> AgyLink::Read() {
    std::vector<Json> messages;
    for (const std::string& line : m_process.ReadLines()) {
        Json message = Json::parse(line, nullptr, false);
        if (!message.is_object()) {
            if (!line.empty()) m_lastWords = line;
            continue;
        }
        HandleRpcMessage(message, messages);
    }
    return messages;
}

} // namespace next

#include "agent/acp_link.h"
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

Json BuildMcpServers(const fs::path& server, const fs::path& python) {
    if (server.empty() || python.empty()) return Json::array();
    return Json::array({{
        {"name", "nexteditor"},
        {"command", PathText(python)},
        {"args", Json::array({PathText(server), "--inside", "--looks"})}, // only the agent knows which of its tools it asks about
        {"env", Json::array({{{"name", "NEXTEDITOR"}, {"value", std::to_string(OwnId())}}})},
    }});
}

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

/// The choices of an option, which can be in groups.
std::vector<Json> ChoicesOf(const Json& option) {
    std::vector<Json> choices;
    for (const Json& each : PartOf(option, "options"))
        if (const Json& inside = PartOf(each, "options"); inside.is_array()) choices.insert(choices.end(), inside.begin(), inside.end());
        else choices.push_back(each);
    return choices;
}

/// The settings that make OpenCode ask before it changes a file or runs a command, which it does not do by itself. They go over those of the person and of
/// the project. The last rule that fits counts, and a name that those have too keeps its place there, so "edi?" and "bas?" are for the end.
/// Its helpers ask too, and one of the project, which can have rules of its own, starts only after a question.
std::string SettingsThatAsk() {
    const Json asks = {{"edit", "ask"}, {"bash", "ask"}, {"edi?", "ask"}, {"bas?", "ask"}}, looks = {{"edit", "deny"}, {"bash", "ask"}, {"edi?", "deny"}, {"bas?", "ask"}};
    const auto withHelpers = [](Json rules) {
        rules["task"] = {{"*", "ask"}, {"general", "allow"}, {"explore", "allow"}};
        return Json{{"permission", std::move(rules)}};
    };
    return OneLine({{"permission", asks}, {"agent", {{"build", withHelpers(asks)}, {"general", withHelpers(asks)}, {"plan", withHelpers(looks)}, {"explore", {{"permission", looks}}}}}});
}

/// The id of a mode as the editor knows it. Only Antigravity has the modes of the editor under other names.
std::string ToEditorMode(const std::string& mode, bool isAntigravity) { return isAntigravity && mode == "accept-edits" ? "acceptEdits" : mode; }

std::vector<ProviderModeInfo> ModesOf(const std::vector<Json>& list, const char* idKey, bool isAntigravity) {
    std::vector<ProviderModeInfo> modes;
    for (const Json& each : list) {
        const std::string id = ToEditorMode(TextOf(each, idKey), isAntigravity), name = TextOf(each, "name");
        if (!id.empty()) modes.push_back({id, name.empty() ? id : name, TextOf(each, "description")});
    }
    return modes;
}

/// The name of a tool, from the words of the agent. They never open a box that the editor has for its own questions.
std::string ToolNameOf(const Json& tool) {
    for (const char* key : {"title", "name", "kind"})
        if (const std::string name = TextOf(tool, key); !name.empty() && name != "AskUserQuestion" && name != "ExitPlanMode") return name;
    return "Tool";
}

} // namespace

std::string AcpLink::TrueMode() const {
    if (m_startedFree) return "bypassPermissions";
    return m_currentMode.empty() ? "default" : m_currentMode;
}

std::string AcpLink::NameOfMode(const std::string& mode) const {
    const auto found = std::ranges::find(m_availableModes, mode, &ProviderModeInfo::id);
    return found == m_availableModes.end() ? mode : found->name;
}

bool AcpLink::IsFree(const std::string& mode) const {
    const auto found = std::ranges::find(m_availableModes, mode, &ProviderModeInfo::id);
    return found == m_availableModes.end() ? NeverAsks(mode) : NeverAsks(mode, found->name, found->description);
}

std::optional<std::string> AcpLink::ModeFor(const std::string& mode) const {
    if (std::ranges::contains(m_availableModes, mode, &ProviderModeInfo::id) && !IsForbidden(mode)) return mode;
    // Every agent has a way of its own to work, and which of its modes that is only the agent knows.
    const bool isFree = mode == "bypassPermissions";
    if (!isFree && mode != "default" && mode != "acceptEdits" && mode != "auto") return std::nullopt;
    if (!isFree && IsFree(m_firstMode)) return std::nullopt;
    return m_firstMode;
}

bool AcpLink::TakeModes(const Json& options) {
    if (!options.is_array()) return false;
    for (const Json& option : options) {
        const std::string id = TextOf(option, "id");
        if (TextOf(option, "category") != "mode" && id != "mode") continue;
        m_modeConfigId = id;
        m_currentMode = ToEditorMode(TextOf(option, "currentValue"), m_isAntigravity);
        m_availableModes = ModesOf(ChoicesOf(option), "value", m_isAntigravity);
        return true;
    }
    return false;
}

void AcpLink::CheckMode() {
    if (!m_isReady) return;
    const bool isForbidden = IsForbidden(m_currentMode);
    const std::string name = NameOfMode(m_currentMode);
    m_events.push_back({{"type", "system"}, {"subtype", "status"}, {"permissionMode", isForbidden ? "default" : TrueMode()}});
    if (isForbidden) Fail(std::format("The agent was in its mode \"{}\", which never asks, so it was stopped. Look at the mode in its own settings, or turn on \"Offer the mode that never asks\"", name));
}

void AcpLink::MissMode(const std::string& mode, const std::string& why) {
    CheckMode();
    if (!m_isReady || m_waitingPrompts.empty()) return;
    m_refusal = std::format("The agent did not go into the mode \"{}\"{}. It is in \"{}\", so your message was not sent. Send it again to go on", NameOfMode(mode), why.empty() ? "" : " (" + why + ")", NameOfMode(TrueMode()));
}

void AcpLink::Fail(const std::string& why) {
    End();
    m_hasFailed = true;
    m_lastWords = why;
    m_events.push_back({{"type", "result"}, {"is_error", true}, {"result", why}});
}

fs::path AcpLink::FindOpenCode() {
    const fs::path local = PathFrom(Variable("LOCALAPPDATA"));
    const fs::path appData = PathFrom(Variable("APPDATA"));
    const fs::path home = HomeFolder();
    std::vector<fs::path> extra;
    if (!local.empty()) extra.push_back(local / "Programs/ai.opencode.desktop/opencode-cli.exe");
    if (!home.empty()) {
        extra.push_back(home / (std::string(".opencode/bin/opencode") + kProgramEnding));
        extra.push_back(home / (std::string(".local/bin/opencode") + kProgramEnding));
        extra.push_back(home / (std::string(".bun/bin/opencode") + kProgramEnding));
    }
    if (!appData.empty()) extra.push_back(appData / "npm/opencode.cmd");
    return FindCliOnSystem({std::string("opencode") + kProgramEnding, std::string("opencode-cli") + kProgramEnding, "opencode.cmd"}, extra);
}

fs::path AcpLink::FindGemini() {
    const fs::path appData = PathFrom(Variable("APPDATA"));
    const fs::path home = HomeFolder();
    std::vector<fs::path> extra;
    if (!appData.empty()) extra.push_back(appData / "npm/gemini.cmd");
    if (!home.empty()) extra.push_back(home / (std::string(".local/bin/gemini") + kProgramEnding));
    return FindCliOnSystem({std::string("gemini") + kProgramEnding, "gemini.cmd"}, extra);
}

fs::path AcpLink::FindKimi() {
    const fs::path home = HomeFolder();
    const fs::path local = PathFrom(Variable("LOCALAPPDATA"));
    std::vector<fs::path> extra;
    if (!home.empty()) extra.push_back(home / (std::string(".local/bin/kimi") + kProgramEnding));
    if (!local.empty()) extra.push_back(local / "Programs/kimi/kimi.exe");
    return FindCliOnSystem({std::string("kimi") + kProgramEnding, "kimi.cmd"}, extra);
}

std::string AcpLink::Start(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels) {
    if (start.program.empty()) return "ACP agent program was not found on this computer";
    m_replies.clear();
    m_permissions.clear();
    m_waitingPrompts.clear();
    m_events.clear();
    m_availableModes.clear();
    m_lastWords.clear();
    m_sessionId.clear();
    m_modelConfigId.clear();
    m_modeConfigId.clear();
    m_liveKind.clear();
    m_liveIndex = 0;
    m_refusal.clear();
    m_changes = 0;
    m_isAntigravity = start.providerId == "antigravity";
    m_isOpenCode = start.providerId == "opencode";
    m_canBypass = start.canBypass;
    m_startedFree = (m_isAntigravity || m_isOpenCode) && start.canBypass && start.mode == "bypassPermissions";
    m_hasFailed = false;
    m_isReady = false;
    m_turnActive = false;
    m_activePromptId = -1;
    m_wasCancelled = false;
    m_pendingModel = start.model;
    m_pendingMode = start.mode;
    m_pendingEffort = start.effort;

    std::vector<std::string> arguments = start.args;
    if (arguments.empty()) arguments = m_isAntigravity ? std::vector<std::string>{"acp", "--stdio"} : std::vector<std::string>{"acp"};
    if (m_isAntigravity && !start.account.empty()) {
        arguments.emplace_back("--gemini-dir");
        arguments.push_back(PathText(start.account));
        arguments.emplace_back("--app-data-dir");
        arguments.push_back(PathText(start.account / "antigravity-cli"));
    }
    if (m_isAntigravity && m_startedFree) arguments.emplace_back("--dangerously-skip-permissions");

    fs::path executable = start.program;
    if (!PrepareProgramLaunch(executable, arguments)) return "Could not prepare ACP agent executable";

    const std::wstring env = VariablesOfAgent(start.program, m_isAntigravity ? "" : start.envHomeVar, start.account, m_isOpenCode && !m_startedFree ? std::pair<std::string, std::string>("OPENCODE_CONFIG_CONTENT", SettingsThatAsk()) : std::pair<std::string, std::string>());
    if (!m_process.Start(executable, arguments, start.folder, env, [](void* started) { GetAgentCeiling().Hold(started); }))
        return "ACP agent could not be started";

    SendRpc("initialize",
            {
                {"protocolVersion", 1},
                {"clientCapabilities", {{"fs", {{"readTextFile", false}, {"writeTextFile", false}}}, {"terminal", false}}},
                {"clientInfo", {{"name", "nexteditor"}, {"version", "0.1"}}},
            },
            [this, start, onSession = std::move(onSession), onModels = std::move(onModels)](const Json& msg) mutable {
                if (msg.contains("error")) return Fail(TextOf(PartOf(msg, "error"), "message"));
                OpenSession(start, std::move(onSession), std::move(onModels));
            });
    return "";
}

void AcpLink::OpenSession(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels) {
    const fs::path python = FindPython();
    Json params = {
        {"cwd", PathText(start.folder)},
        {"mcpServers", BuildMcpServers(start.server, python)},
    };
    if (m_isAntigravity) params["_meta"] = {{"antigravity", {{"systemPrompt", {{"append", EditorAgentRole()}}}}}};
    const bool resume = start.goesOn && !start.session.empty();
    if (resume) params["sessionId"] = start.session;

    m_currentMode.clear();
    m_skipsHistory = resume && start.hasLines;
    const std::string method = resume ? "session/load" : "session/new";
    SendRpc(method, std::move(params),
            [this, onSession = std::move(onSession), onModels = std::move(onModels), fallbackStart = start](const Json& msg) mutable {
                m_skipsHistory = false;
                if (msg.contains("error")) {
                    if (fallbackStart.goesOn && !fallbackStart.session.empty()) {
                        fallbackStart.goesOn = false;
                        fallbackStart.session.clear();
                        OpenSession(fallbackStart, std::move(onSession), std::move(onModels));
                        return;
                    }
                    return Fail(TextOf(PartOf(msg, "error"), "message"));
                }
                const Json& result = PartOf(msg, "result");
                m_sessionId = TextOf(result, "sessionId");
                if (m_sessionId.empty() && fallbackStart.goesOn) m_sessionId = fallbackStart.session; // the answer of session/load does not repeat it
                if (m_sessionId.empty()) return Fail("The agent opened no session");
                if (onSession) onSession(m_sessionId);

                std::vector<ProviderModelInfo> models;
                std::string currentModel;

                // Legacy/Antigravity ACP schema: result.models & result.modes.
                if (const Json& modelsObj = PartOf(result, "models"); modelsObj.is_object()) {
                    currentModel = TextOf(modelsObj, "currentModelId");
                    for (const Json& each : PartOf(modelsObj, "availableModels")) {
                        const std::string id = TextOf(each, "modelId");
                        const std::string name = TextOf(each, "name");
                        if (!id.empty()) models.push_back({id, name.empty() ? id : name});
                    }
                }
                if (const Json& modesObj = PartOf(result, "modes"); modesObj.is_object()) {
                    m_currentMode = ToEditorMode(TextOf(modesObj, "currentModeId"), m_isAntigravity);
                    m_availableModes = ModesOf({PartOf(modesObj, "availableModes").begin(), PartOf(modesObj, "availableModes").end()}, "id", m_isAntigravity);
                }

                // Standard ACP v1 configOptions schema (used by OpenCode, etc.).
                if (const Json& configs = PartOf(result, "configOptions"); configs.is_array()) {
                    for (const Json& opt : configs) {
                        const std::string cfgId = TextOf(opt, "id");
                        const std::string cat = TextOf(opt, "category");
                        if (cat == "model" || cfgId == "model") {
                            m_modelConfigId = cfgId;
                            if (currentModel.empty()) currentModel = TextOf(opt, "currentValue");
                            if (models.empty()) {
                                for (const Json& choice : ChoicesOf(opt)) {
                                    const std::string id = TextOf(choice, "value");
                                    const std::string name = TextOf(choice, "name");
                                    if (!id.empty()) models.push_back({id, name.empty() ? id : name});
                                }
                            }
                        }
                    }
                    TakeModes(configs); // an agent that has both wants these
                }
                m_firstMode = m_currentMode;
                if (onModels) onModels(models, m_availableModes, currentModel, TrueMode());

                m_isReady = true;
                if (!m_pendingModel.empty()) SetModel(m_pendingModel);
                if (!m_pendingEffort.empty()) SetEffort(m_pendingEffort);
                SetMode(m_pendingMode); // the last one, so that it counts whatever the others changed
                FlushWaiting();
            });
}

void AcpLink::End() {
    m_process.Kill();
    m_replies.clear();
    m_permissions.clear();
    m_waitingPrompts.clear();
    m_refusal.clear();
    m_changes = 0;
    m_liveKind.clear();
    m_isReady = false;
    m_turnActive = false;
    m_activePromptId = -1;
    m_wasCancelled = false;
}

void AcpLink::SendRpc(const std::string& method, Json params, std::function<void(const Json&)> onReply) {
    const int id = m_nextRpcId++;
    if (onReply) m_replies[id] = std::move(onReply);
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", std::move(params)}}));
}

void AcpLink::SendNotification(const std::string& method, Json params) {
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"method", method}, {"params", std::move(params)}}));
}

void AcpLink::FlushWaiting() {
    if (!m_isReady || m_turnActive || m_changes > 0 || m_waitingPrompts.empty()) return;
    if (!m_refusal.empty()) {
        m_waitingPrompts.clear();
        m_events.push_back({{"type", "result"}, {"is_error", true}, {"result", std::exchange(m_refusal, "")}});
        return;
    }
    Json next = std::move(m_waitingPrompts.front());
    m_waitingPrompts.erase(m_waitingPrompts.begin());
    SendPrompt(next);
}

void AcpLink::SendPrompt(const Json& content, const std::string&) {
    if (!m_isReady || m_turnActive || m_changes > 0) {
        m_waitingPrompts.push_back(content);
        return;
    }
    m_turnActive = true;
    m_wasCancelled = false;
    m_activePromptId = m_nextRpcId;
    SendRpc("session/prompt", {{"sessionId", m_sessionId}, {"prompt", ToAcpPromptBlocks(content)}});
}

void AcpLink::Interrupt() {
    if (!m_turnActive && !m_waitingPrompts.empty()) { // the agent has no turn yet, so what waits to begin one does not go
        m_waitingPrompts.clear();
        m_refusal.clear();
        m_events.push_back({{"type", "result"}, {"is_error", false}, {"stop_reason", "cancelled"}});
        return;
    }
    if (!m_isReady || m_sessionId.empty()) return;
    m_wasCancelled = true;
    SendNotification("session/cancel", {{"sessionId", m_sessionId}});
    // The protocol wants this answer to every question of a turn that is cancelled.
    for (const auto& [id, pending] : std::exchange(m_permissions, {})) AnswerOutcome(pending, {{"outcome", "cancelled"}});
}

void AcpLink::AnswerOutcome(const PendingPermission& pending, Json outcome) {
    m_process.SendLine(OneLine({{"jsonrpc", "2.0"}, {"id", pending.rpcId}, {"result", {{"outcome", std::move(outcome)}}}}));
}

void AcpLink::SetModel(const std::string& model) {
    m_pendingModel = model;
    if (!m_isReady || m_sessionId.empty() || model.empty()) return;
    if (!m_modelConfigId.empty())
        Configure("session/set_config_option", {{"configId", m_modelConfigId}, {"value", model}});
    else
        Configure("session/set_model", {{"modelId", model}});
}

void AcpLink::Configure(const std::string& method, Json params, std::function<void(const Json&)> onReply) {
    params["sessionId"] = m_sessionId;
    ++m_changes;
    SendRpc(method, std::move(params), [this, onReply = std::move(onReply)](const Json& msg) {
        --m_changes;
        const bool hasMode = TakeModes(PartOf(PartOf(msg, "result"), "configOptions"));
        if (onReply) onReply(msg);
        else if (hasMode) CheckMode();
        FlushWaiting();
    });
}

void AcpLink::SetMode(const std::string& mode) {
    m_pendingMode = mode;
    m_refusal.clear();
    const std::string asked = mode.empty() ? "default" : mode;
    if (!m_isReady) { // nothing works yet and the messages wait for this mode, so the screen can show the wish
        m_events.push_back({{"type", "system"}, {"subtype", "status"}, {"permissionMode", m_startedFree ? "bypassPermissions" : IsForbidden(asked) ? "default" : asked}});
        return;
    }
    if (m_startedFree) return CheckMode();
    const std::optional<std::string> known = ModeFor(asked);
    if (!known) return MissMode(asked, "");
    const std::string& wanted = *known;
    if (wanted.empty() || (m_changes == 0 && wanted == m_currentMode)) return CheckMode();

    const auto onReply = [this, mode, wanted](const Json& msg) {
        if (!msg.contains("error") && !PartOf(PartOf(msg, "result"), "configOptions").is_array()) m_currentMode = wanted;
        if (m_currentMode != wanted && mode == m_pendingMode) MissMode(wanted, TextOf(PartOf(msg, "error"), "message"));
        else CheckMode();
    };
    const std::string id = m_isAntigravity && wanted == "acceptEdits" ? "accept-edits" : wanted;
    if (!m_modeConfigId.empty()) Configure("session/set_config_option", {{"configId", m_modeConfigId}, {"value", id}}, onReply);
    else Configure("session/set_mode", {{"modeId", id}}, onReply);
}

void AcpLink::SetEffort(const std::string& effort) {
    m_pendingEffort = effort;
    if (!m_isReady || effort.empty()) return;
    Configure("session/set_config_option", {{"configId", "thought_level"}, {"value", effort}});
}

void AcpLink::AnswerPermission(const std::string& requestId, const Json& answer) {
    const auto found = m_permissions.find(requestId);
    if (found == m_permissions.end()) return;
    if (FlagOf(answer, "interrupt")) return Interrupt(); // after its option for a no the turn goes on
    const PendingPermission pending = std::move(found->second);
    m_permissions.erase(found);

    const bool allow = TextOf(answer, "behavior") == "allow";
    const bool always = PartOf(answer, "updatedPermissions").is_array() && !PartOf(answer, "updatedPermissions").empty();
    Json outcome;
    if (allow && !pending.options.empty()) {
        const auto chosen = pending.options.find(TextOf(PartOf(PartOf(answer, "updatedInput"), "answers"), pending.question.c_str()));
        if (chosen != pending.options.end()) outcome = {{"outcome", "selected"}, {"optionId", chosen->second}};
        else outcome = {{"outcome", "cancelled"}}; // words of the person are none of its options
    } else if (allow) {
        const std::string optionId = always && !pending.allowAlways.empty() ? pending.allowAlways : pending.allowOnce;
        if (!optionId.empty()) outcome = {{"outcome", "selected"}, {"optionId", optionId}};
        else outcome = {{"outcome", "cancelled"}};
    } else if (!pending.rejectOnce.empty()) {
        outcome = {{"outcome", "selected"}, {"optionId", pending.rejectOnce}};
    } else {
        outcome = {{"outcome", "cancelled"}};
    }
    AnswerOutcome(pending, std::move(outcome));
}

void AcpLink::CloseLiveBlock(std::vector<Json>& out) {
    if (m_liveKind.empty()) return;
    out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_stop"}, {"index", m_liveIndex}}}});
    m_liveKind.clear();
}

void AcpLink::HandleSessionUpdate(const Json& update, std::vector<Json>& out) {
    const std::string kind = TextOf(update, "sessionUpdate");
    if (m_skipsHistory && (kind.ends_with("_chunk") || kind.starts_with("tool_call"))) return;
    if (kind == "user_message_chunk") {
        const std::string text = TextOf(PartOf(update, "content"), "text");
        if (text.empty()) return;
        CloseLiveBlock(out);
        out.push_back({{"type", "user"}, {"message", {{"role", "user"}, {"content", Json::array({{{"type", "text"}, {"text", text}}})}}}});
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
            out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_start"}, {"index", m_liveIndex}, {"content_block", {{"type", target}}}}}});
        }
        const char* deltaType = isThought ? "thinking_delta" : "text_delta";
        const char* field = isThought ? "thinking" : "text";
        out.push_back({{"type", "stream_event"}, {"event", {{"type", "content_block_delta"}, {"index", m_liveIndex}, {"delta", {{"type", deltaType}, {field, text}}}}}});
        return;
    }

    if (kind == "tool_call") {
        CloseLiveBlock(out);
        const std::string id = TextOf(update, "toolCallId");
        const std::string name = ToolNameOf(update);
        const Json input = PartOf(update, "rawInput").is_object() ? PartOf(update, "rawInput")
                           : PartOf(update, "args").is_object()   ? PartOf(update, "args")
                                                                  : Json::object();
        out.push_back({{"type", "system"}, {"subtype", "pre_tool_use"}, {"tool_name", name}, {"input", input}});
        out.push_back({{"type", "assistant"}, {"message", {{"content", Json::array({{{"type", "tool_use"}, {"id", id}, {"name", name}, {"input", input}}})}}}});
        return;
    }

    if (kind == "tool_call_update") {
        const std::string status = TextOf(update, "status");
        if (status != "completed" && status != "failed") return;
        CloseLiveBlock(out);
        const std::string id = TextOf(update, "toolCallId");
        out.push_back({{"type", "user"}, {"message", {{"content", Json::array({{{"type", "tool_result"}, {"tool_use_id", id}, {"content", ToolUpdateText(update)}, {"is_error", status == "failed"}}})}}}});
        return;
    }

    if (kind == "current_mode_update") {
        CloseLiveBlock(out);
        m_currentMode = ToEditorMode(TextOf(update, "currentModeId"), m_isAntigravity);
        return CheckMode();
    }

    if (kind == "config_option_update") {
        CloseLiveBlock(out);
        if (TakeModes(PartOf(update, "configOptions"))) CheckMode();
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

void AcpLink::HandlePermissionRequest(const Json& message, std::vector<Json>& out) {
    CloseLiveBlock(out);
    const Json& id = PartOf(message, "id");
    const std::string requestId = RpcIdKey(id);
    const Json& params = PartOf(message, "params");
    const Json& toolCall = PartOf(params, "toolCall");

    PendingPermission pending;
    pending.rpcId = id;
    if (m_wasCancelled) return AnswerOutcome(pending, {{"outcome", "cancelled"}}); // it asked before it heard of the end
    const Json& options = PartOf(params, "options");
    for (const Json& option : options) {
        const std::string optId = TextOf(option, "optionId");
        const std::string optKind = TextOf(option, "kind");
        if (optKind == "allow_once" && pending.allowOnce.empty()) pending.allowOnce = optId;
        else if (optKind == "allow_always" && pending.allowAlways.empty()) pending.allowAlways = optId;
        else if (optKind == "reject_once" && pending.rejectOnce.empty()) pending.rejectOnce = optId;
    }
    const std::string toolUseId = TextOf(toolCall, "toolCallId");
    std::string toolName = ToolNameOf(toolCall);
    Json input = PartOf(toolCall, "rawInput").is_object() ? PartOf(toolCall, "rawInput") : Json::object();
    // A yes means the one option that allows it this time. With more of them, or none, the person chooses among all.
    if (options.is_array() && !options.empty() && std::ranges::count(options, "allow_once", [](const Json& option) { return TextOf(option, "kind"); }) != 1) {
        pending.question = toolName;
        if (const std::string command = TextOf(input, "command"); !command.empty()) pending.question += "\n" + command;
        else if (!input.empty()) pending.question += "\n" + OneLine(input);
        Json choices = Json::array();
        for (const Json& option : options) {
            const std::string optId = TextOf(option, "optionId"), name = TextOf(option, "name").empty() ? optId : TextOf(option, "name");
            std::string label = name;
            for (int copy = 2; pending.options.contains(label); ++copy) label = std::format("{} ({})", name, copy);
            pending.options[label] = optId;
            choices.push_back({{"label", label}, {"description", TextOf(option, "kind").ends_with("_always") ? "It does not ask this again" : ""}});
        }
        input["questions"] = Json::array({{{"question", pending.question}, {"header", ""}, {"options", std::move(choices)}, {"multiSelect", false}}});
        input.erase("answers");
        toolName = "AskUserQuestion";
    }
    m_permissions[requestId] = std::move(pending);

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

void AcpLink::HandleRpcMessage(const Json& message, std::vector<Json>& out) {
    const std::string method = TextOf(message, "method");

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

    if (method == "session/request_permission" && message.contains("id")) {
        HandlePermissionRequest(message, out);
        return;
    }

    if (method == "session/update") {
        HandleSessionUpdate(PartOf(PartOf(message, "params"), "update"), out);
        return;
    }

    if (!method.empty() && message.contains("id")) m_process.SendLine(AnswerToUnknown(message));
}

std::vector<Json> AcpLink::Read() {
    std::vector<Json> messages = std::exchange(m_events, {});
    for (const std::string& line : m_process.ReadLines()) {
        if (m_hasFailed) break; // what it said after it was stopped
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

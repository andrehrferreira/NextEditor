#include "agent/acp_link.h"
#include "agent/agy_link.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include <algorithm>
#include <charconv>
#include <format>
#include <iterator>
#include <map>
#include <ranges>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

Json BuildMcpServers(const fs::path& python, const LinkStart& start, bool fullTools) {
    if (start.server.empty() || python.empty()) return Json::array();
    Json variables = Json::array({{{"name", "NEXTEDITOR"}, {"value", std::to_string(OwnId())}}});
    if (start.handsIn && !start.isAgent) variables.push_back({{"name", "NEXTEDITOR_STEPS"}, {"value", "1"}});
    if (!start.conversation.empty()) variables.push_back({{"name", "NEXTEDITOR_CONVERSATION"}, {"value", start.conversation}});
    Json args = Json::array({PathText(start.server), "--inside"});
    if (!fullTools) args.push_back("--looks"); // only the agent knows which of its tools it asks about
    Json servers = Json::array({{
        {"name", "nexteditor"},
        {"command", PathText(python)},
        {"args", std::move(args)},
        {"env", std::move(variables)},
    }});
    for (const GivenServer& each : start.given)
        servers.push_back({
            {"name", each.name},
            {"command", PathText(python)},
            {"args", BridgeArguments(start, each)},
            {"env", Json::array({{{"name", "NEXTEDITOR"}, {"value", std::to_string(OwnId())}}, {{"name", "NEXTEDITOR_CONVERSATION"}, {"value", start.asker}}})},
        });
    return servers;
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

/// A mode of the editor that an agent has under another name. An empty title keeps the name that the agent tells.
struct ModeName {
    std::string_view provider, ofAgent, ofEditor, title;
};
/// "yolo" of Kimi still asks before a dangerous command, a secret file and the inside of .git, as the auto mode of Claude Code does. Its "auto" never asks.
constexpr ModeName kModeNames[] = {{"antigravity", "accept-edits", "acceptEdits", ""}, {"kimi", "yolo", "auto", "Auto"}, {"kimi", "auto", "bypassPermissions", "Never ask"}};

const ModeName* FindModeName(std::string_view provider, std::string_view mode, std::string_view ModeName::* side) {
    const auto found = std::ranges::find_if(kModeNames, [&](const ModeName& each) { return each.provider == provider && each.*side == mode; });
    return found == std::end(kModeNames) ? nullptr : found;
}

std::string ToEditorMode(const std::string& mode, std::string_view provider) {
    const ModeName* name = FindModeName(provider, mode, &ModeName::ofAgent);
    return name ? std::string(name->ofEditor) : mode;
}

std::vector<ProviderModeInfo> ModesOf(const std::vector<Json>& list, const char* idKey, std::string_view provider) {
    std::vector<ProviderModeInfo> modes;
    for (const Json& each : list) {
        const ModeName* known = FindModeName(provider, TextOf(each, idKey), &ModeName::ofAgent);
        const std::string id = ToEditorMode(TextOf(each, idKey), provider), name = known && !known->title.empty() ? std::string(known->title) : TextOf(each, "name");
        if (!id.empty()) modes.push_back({id, name.empty() ? id : name, TextOf(each, "description")});
    }
    return modes;
}

/// If a prompt is the command of Grok after which it never asks.
bool StopsTheQuestions(const Json& blocks) {
    return std::ranges::any_of(blocks, [](const Json& block) {
        const std::string text = TextOf(block, "text");
        return std::string_view(text).substr(std::min(text.find_first_not_of(" \t\r\n"), text.size())).starts_with("/always-approve");
    });
}

/// The name of a tool, from the words of the agent. They never open a box that the editor has for its own questions.
std::string ToolNameOf(const Json& tool) {
    for (const char* key : {"title", "name", "kind"})
        if (const std::string name = TextOf(tool, key); !name.empty() && name != "AskUserQuestion" && name != "ExitPlanMode") return name;
    return "Tool";
}

/// Grok puts the hook that asked behind the title, after a dash: "use_tool — hook 'its name' asks: its reason".
std::string WithoutHook(const std::string& title, const std::string& hook) {
    const size_t name = title.rfind(" hook '" + hook + "'");
    const size_t dash = name == std::string::npos || name == 0 ? std::string::npos : title.rfind(' ', name - 1);
    return dash == std::string::npos ? title : title.substr(0, dash);
}

/// The name of a tool of the editor as Claude Code and Kimi tell it. OpenCode says nexteditor_board, and Grok nexteditor__board.
/// Only for what stands on the screen: in a question of the agent a name proves nothing.
std::string EditorNameOf(std::string name) {
    constexpr std::string_view kServer = "nexteditor_";
    if (!name.starts_with(kServer) || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) return name;
    const size_t start = name.find_first_not_of('_', kServer.size());
    return start == std::string::npos ? name : "mcp__nexteditor__" + name.substr(start);
}

/// Grok calls the tools of MCP servers through one of its own. The one that it means, empty for any other.
std::string ToolInside(const std::string& name, const Json& input) {
    return name == "use_tool" && PartOf(input, "tool_input").is_object() ? EditorNameOf(TextOf(input, "tool_name")) : "";
}

/// Antigravity calls lazy MCP tools through `call_mcp_tool` with ServerName, ToolName and Arguments.
std::string LazyMcpInside(const std::string& /*name*/, const Json& input, Json& argsOut) {
    if (!input.is_object() || !PartOf(input, "Arguments").is_object()) return "";
    const std::string server = TextOf(input, "ServerName"), tool = TextOf(input, "ToolName");
    if (server.empty() || tool.empty()) return "";
    argsOut = Json(PartOf(input, "Arguments"));
    return "mcp__" + server + "__" + tool;
}

/// What an agent asks about when it tells that only as content: a change of a file, or its command and then the words about it.
Json InputFrom(const Json& content) {
    std::vector<Json> changes;
    std::vector<std::string> texts;
    for (const Json& each : content.is_array() ? content : Json::array()) {
        const Json& inside = PartOf(each, "content");
        if (TextOf(each, "type") == "diff") changes.push_back({{"file_path", TextOf(each, "path")}, {"old_string", TextOf(each, "oldText")}, {"new_string", TextOf(each, "newText")}, {"content", TextOf(each, "newText")}});
        else if (const std::string text = inside.is_object() ? TextOf(inside, "text") : TextOf(each, "text"); !text.empty()) texts.push_back(text);
    }
    Json input = changes.size() == 1 ? changes.front() : Json::object();
    if (changes.size() > 1) input["changes"] = changes;
    else if (changes.empty() && !texts.empty()) input["command"] = texts.front(), texts.erase(texts.begin());
    std::string about;
    for (const std::string& text : texts) about += (about.empty() ? "" : "\n") + text;
    if (!about.empty()) input["description"] = std::move(about);
    return input;
}

/// A message about something that works by itself, as Claude Code tells it. The editor cannot stop one of Kimi.
Json TaskEvent(const char* subtype, const std::string& task, const std::string& tool, Json more) {
    more.update({{"type", "system"}, {"subtype", subtype}, {"task_id", task}, {"tool_use_id", tool}, {"cannot_stop", true}});
    return more;
}

/// A value of the messages that only Grok has. Their names are read from its program and not seen in a true run, so both ways to write one count.
const Json& GrokPart(const Json& from, const char* name, const char* other) {
    const Json& found = PartOf(from, name);
    return found.is_null() ? PartOf(from, other) : found;
}

std::string GrokText(const Json& from, const char* name, const char* other) {
    const Json& found = GrokPart(from, name, other);
    return found.is_string() ? found.get<std::string>() : "";
}

/// Its own session messages, in the two names that its manual has, with and without the mark of an extension.
bool IsGrokUpdate(std::string_view method) {
    if (method.starts_with('_')) method.remove_prefix(1);
    return method == "x.ai/session/update" || method == "x.ai/session_notification";
}

/// The rest of the line with this start, only among the first ones: after them come the words of an agent.
std::string LineAfter(const std::string& text, std::string_view start) {
    int seen = 0;
    for (const auto part : std::views::split(text, '\n')) {
        std::string_view line(part.begin(), part.end());
        if (++seen > 6) break;
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.starts_with(start)) return std::string(line.substr(start.size()));
    }
    return "";
}

/// An id that Kimi made: the name of the tool and eight letters, such as "bash-a1b2c3d4".
bool IsTaskId(std::string_view text) {
    const size_t mark = text.rfind('-');
    return mark != std::string_view::npos && mark > 0 && text.size() - mark == 9 && std::ranges::all_of(text, [](char letter) { return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') || letter == '-'; });
}

/// The result says that its tool goes on in the background. Kimi moves a command there by itself when its time is over, and the
/// person can do it, so its input does not always say it.
bool WentToBackground(const std::string& answer) {
    return answer.contains("\nautomatic_notification: true") || answer.ends_with(" moved to the background.") || (!LineAfter(answer, "task_id: ").empty() && LineAfter(answer, "status: ") == "running");
}

/// What /tasks of Kimi answers.
struct TaskList {
    std::map<std::string, std::string> tasks; ///< what each is for that still runs, by its id
    bool isKnown = false;                     ///< false when it could not tell, or not all of them were understood
};

/// Nothing for a text that is not wholly such an answer. Version 0.29 says "- id: running \u00b7 what it is for \u00b7 more", also of those that
/// ended, and later ones say "- id: what it is for (running)" only of those that run.
std::optional<TaskList> TasksIn(const std::string& text) {
    constexpr std::string_view kEnds[] = {"completed", "failed", "timed_out", "killed", "lost"}, kApart = " \u00b7 ";
    constexpr std::string_view kNone = "No background tasks.", kNoneYet = "No background tasks for this session.", kSome = "Background tasks (", kProblem = "/tasks failed: ";
    const std::string whole = text.substr(0, text.find_last_not_of("\r\n ") + 1);
    if (whole == kNone || whole == kNoneYet) return TaskList{{}, true};
    if (whole.starts_with(kProblem)) return TaskList{};
    if (!whole.starts_with(kSome)) return {};
    size_t count = 0;
    const char* const end = whole.data() + whole.size();
    const auto [after, problem] = std::from_chars(whole.data() + kSome.size(), end, count);
    if (problem != std::errc() || !std::string_view(after, end).starts_with("):\n- ")) return {};
    TaskList list;
    size_t seen = 0;
    for (const auto part : std::views::split(std::string_view(after, end), '\n')) {
        std::string_view line(part.begin(), part.end());
        if (line.starts_with("- question-")) ++seen; // of Kimi to the person
        if (!line.starts_with("- ") || line.starts_with("- question-")) continue;
        line.remove_prefix(2);
        const size_t to = line.find(": ");
        if (to == std::string_view::npos || !IsTaskId(line.substr(0, to))) continue; // another line of what one is for
        ++seen;
        std::string_view about = line.substr(to + 2);
        const std::string_view state = about.substr(0, about.find(kApart));
        if (std::ranges::contains(kEnds, state)) continue;
        if (state == "running" && state.size() < about.size()) about.remove_prefix(state.size() + kApart.size()), about = about.substr(0, about.find(kApart));
        else about = about.substr(0, about.rfind(" ("));
        list.tasks[std::string(line.substr(0, to))] = about;
    }
    list.isKnown = seen >= count;
    return list;
}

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

} // namespace

bool AcpLink::EditorFills() const {
    if (m_editorMode.empty() || m_startedFree || !m_isReady) return false;
    const std::optional<std::string> usual = ModeFor("default"); // the agent can go into another one by itself, such as its plan
    return usual && *usual == m_currentMode;
}

std::string AcpLink::TrueMode() const {
    if (m_startedFree) return "bypassPermissions";
    if (EditorFills()) return m_editorMode;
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
    // The lock of the steps needs the questions of Kimi. The editor says yes to all others by itself, so the person has none more.
    if (m_handsIn && m_isKimi && mode == "bypassPermissions")
        if (const std::optional<std::string> asks = ModeFor("default")) return asks;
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
        m_currentMode = ToEditorMode(TextOf(option, "currentValue"), m_provider);
        m_availableModes = ModesOf(ChoicesOf(option), "value", m_provider);
        return true;
    }
    return false;
}

void AcpLink::TakeEffort(const Json& options) {
    if (!options.is_array()) return;
    const bool wasKnown = !m_effortConfigId.empty();
    m_effortConfigId = UnlistedEffort();
    for (const Json& option : options)
        if (TextOf(option, "category") == "thought_level") m_effortConfigId = TextOf(option, "id");
    if (!wasKnown && !m_effortConfigId.empty() && !m_pendingEffort.empty()) SetEffort(m_pendingEffort); // another model can think
}

bool AcpLink::IsLoginMissing(const Json& message) const {
    const Json& code = PartOf(PartOf(message, "error"), "code");
    return (m_isKimi || m_isGrok) && code.is_number_integer() && code.get<int>() == -32000;
}

std::string AcpLink::WhyOf(const Json& message) const {
    if (IsLoginMissing(message)) return std::format("{} is not logged in with this account. Log in on the page \"Accounts and limits\", and send the message again", m_isGrok ? "Grok" : "Kimi");
    return TextOf(PartOf(message, "error"), "message");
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
    const fs::path local = EnvPath(L"LOCALAPPDATA");
    const fs::path appData = EnvPath(L"APPDATA");
    const fs::path home = EnvPath(L"USERPROFILE");
    std::vector<fs::path> native;
    if (!local.empty()) native.push_back(local / "Programs/ai.opencode.desktop/opencode-cli.exe");
    if (!home.empty()) {
        native.push_back(home / ".opencode/bin/opencode.exe");
        native.push_back(home / ".local/bin/opencode.exe");
        native.push_back(home / ".bun/bin/opencode.exe");
    }
    if (fs::path found = FindCliOnSystem({"opencode.exe", "opencode-cli.exe"}, native); !found.empty()) return found;
    std::vector<fs::path> scripts;
    if (!appData.empty()) scripts.push_back(appData / "npm/opencode.cmd");
    return FindCliOnSystem({"opencode.cmd"}, scripts);
}

fs::path AcpLink::FindGemini() {
    const fs::path appData = EnvPath(L"APPDATA");
    const fs::path home = EnvPath(L"USERPROFILE");
    std::vector<fs::path> extra;
    if (!appData.empty()) extra.push_back(appData / "npm/gemini.cmd");
    if (!home.empty()) extra.push_back(home / ".local/bin/gemini.exe");
    return FindCliOnSystem({"gemini.exe", "gemini.cmd"}, extra);
}

fs::path AcpLink::FindKimi() {
    const fs::path home = EnvPath(L"USERPROFILE");
    const fs::path local = EnvPath(L"LOCALAPPDATA");
    std::vector<fs::path> extra;
    if (const fs::path appData = EnvPath(L"APPDATA"); !appData.empty()) extra.push_back(appData / "npm/kimi.cmd");
    if (!home.empty()) extra.push_back(home / ".local/bin/kimi.exe"); // which can be the older program, so it comes after
    if (!local.empty()) extra.push_back(local / "Programs/kimi/kimi.exe");
    return FindCliOnSystem({"kimi.cmd", "kimi.exe"}, extra);
}

fs::path AcpLink::FindGrok() {
    std::vector<fs::path> extra;
    if (const fs::path own = EnvPath(L"GROK_HOME"); !own.empty()) extra.push_back(own / "bin/grok.exe");
    if (const fs::path home = EnvPath(L"USERPROFILE"); !home.empty()) extra.push_back(home / ".grok/bin/grok.exe");
    if (const fs::path appData = EnvPath(L"APPDATA"); !appData.empty()) extra.push_back(appData / "npm/grok.cmd");
    return FindCliOnSystem({"grok.exe", "grok.cmd"}, extra);
}

std::string AcpLink::Start(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels) {
    if (start.program.empty()) return "ACP agent program was not found on this computer";
    m_replies.clear();
    m_permissions.clear();
    m_waitingPrompts.clear();
    m_works.clear();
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
    m_provider = start.providerId;
    m_isAntigravity = m_provider == "antigravity";
    m_isOpenCode = start.providerId == "opencode";
    m_isKimi = start.providerId == "kimi";
    m_isGrok = start.providerId == "grok";
    m_handsIn = start.handsIn;
    m_effortConfigId = UnlistedEffort();
    m_canBypass = start.canBypass;
    m_startedFree = (m_isAntigravity || m_isOpenCode) && start.canBypass && start.mode == "bypassPermissions";
    m_hasFailed = false;
    m_isLoading = m_listsTasks = m_seeksTasks = false;
    m_tasksPromptId = -1;
    m_asksTasksEvery = std::chrono::duration<double>(start.asksTasksEvery);
    m_isReady = false;
    m_turnActive = false;
    m_activePromptId = -1;
    m_wasCancelled = false;
    m_pendingModel = start.model;
    m_pendingMode = start.mode, m_editorMode.clear();
    m_pendingEffort = start.effort;

    m_startAgain = {}, m_isTooOld = false;
    if (!m_isGrok) return Launch(start, std::move(onSession), std::move(onModels), {});
    std::error_code error;
    const fs::path asks = start.server.parent_path() / "grok_asks";
    if (fs::is_regular_file(asks / "hooks/hooks.json", error)) {
        m_startAgain = [this, start, onSession, onModels] {
            TellUnasked("This Grok is too old for the hook of the editor. Update Grok");
            if (const std::string problem = Launch(start, onSession, onModels, {}); !problem.empty()) Fail(problem);
        };
        return Launch(start, std::move(onSession), std::move(onModels), asks);
    }
    TellUnasked("A part of the editor is missing, the folder python/grok_asks. Install the editor again");
    return Launch(start, std::move(onSession), std::move(onModels), {});
}

void AcpLink::TellUnasked(const std::string& why) {
    m_events.push_back({{"type", "system"}, {"subtype", "agent_error"}, {"text", "Grok does not ask before everything here, in Default too: what its settings or those of Claude Code allow goes without a question, and the lock of the steps does not see it. " + why}});
}

std::string AcpLink::Launch(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels, const fs::path& asks) {
    m_asksAll = !asks.empty();
    std::vector<std::string> arguments = start.args;
    if (m_asksAll) arguments.insert(std::ranges::find(arguments, "stdio"), {"--plugin-dir", PathText(asks)});
    if (arguments.empty()) arguments = m_isAntigravity ? std::vector<std::string>{"acp", "--stdio"} : std::vector<std::string>{"acp"};
#ifdef _WIN32
    if (m_isAntigravity && !start.account.empty()) {
        arguments.emplace_back("--gemini-dir");
        arguments.push_back(PathText(start.account));
        arguments.emplace_back("--app-data-dir");
        arguments.push_back(PathText(start.account / "antigravity-cli"));
    }
    if (m_isAntigravity && m_startedFree) arguments.emplace_back("--dangerously-skip-permissions");

    fs::path executable = start.program;
    if (!PrepareProgramLaunch(executable, arguments)) return "Could not prepare ACP agent executable";

    if (m_isAntigravity) {
        const std::string accountId = start.account.empty() ? std::string() : start.account.filename().string();
        if (AgyLink::HasSavedSecretFor(accountId)) AgyLink::ActivateSecretFor(accountId);
    }
    const std::wstring env = VariablesOfAgent(start.program, m_isAntigravity ? "" : m_isGrok ? "GROK_HOME" : start.envHomeVar, start.account, m_isOpenCode && !m_startedFree ? std::pair<std::string, std::string>("OPENCODE_CONFIG_CONTENT", SettingsThatAsk()) : std::pair<std::string, std::string>());
#else
    if (m_isAntigravity && m_startedFree) arguments.emplace_back("--dangerously-skip-permissions");

    fs::path executable = start.program;
    if (!PrepareProgramLaunch(executable, arguments)) return "Could not prepare ACP agent executable";

    if (m_isAntigravity) {
        const std::string accountId = start.account.empty() ? std::string() : start.account.filename().string();
        if (AgyLink::HasSavedSecretFor(accountId)) AgyLink::ActivateSecretFor(accountId);
    }
    const std::wstring env = VariablesOfAgent(start.program, m_isAntigravity ? "HOME" : m_isGrok ? "GROK_HOME" : start.envHomeVar, start.account, m_isOpenCode && !m_startedFree ? std::pair<std::string, std::string>("OPENCODE_CONFIG_CONTENT", SettingsThatAsk()) : std::pair<std::string, std::string>());
#endif
    if (!m_process.Start(executable, arguments, start.folder, env, [](void* started) { GetAgentCeiling().Hold(started); }))
        return "ACP agent could not be started";

    SendRpc("initialize",
            {
                {"protocolVersion", 1},
                {"clientCapabilities", {{"fs", {{"readTextFile", false}, {"writeTextFile", false}}}, {"terminal", false}}},
                {"clientInfo", {{"name", "nexteditor"}, {"version", "0.1"}}},
            },
            [this, start, onSession = std::move(onSession), onModels = std::move(onModels)](const Json& msg) mutable {
                m_startAgain = {};
                if (msg.contains("error")) return Fail(WhyOf(msg));
                OpenSession(start, std::move(onSession), std::move(onModels));
            });
    return "";
}

void AcpLink::OpenSession(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels) {
    const fs::path python = FindPython();
    Json params = {
        {"cwd", PathText(start.folder)},
        {"mcpServers", BuildMcpServers(python, start, m_isAntigravity)},
    };
    if (m_isAntigravity) params["_meta"] = {{"antigravity", {{"systemPrompt", {{"append", EditorAgentRole()}}}}}};
    if (m_isGrok) params["_meta"] = {{"yoloMode", false}}; // whatever its own settings say
    const bool resume = start.goesOn && !start.session.empty();
    if (resume) params["sessionId"] = start.session;

    m_currentMode.clear();
    m_skipsHistory = resume && start.hasLines;
    m_isLoading = resume;
    const std::string method = resume ? "session/load" : "session/new";
    SendRpc(method, std::move(params),
            [this, onSession = std::move(onSession), onModels = std::move(onModels), fallbackStart = start](const Json& msg) mutable {
                m_skipsHistory = false;
                const bool wasLoaded = std::exchange(m_isLoading, false);
                if (msg.contains("error")) {
                    const bool wasOld = fallbackStart.goesOn && !fallbackStart.session.empty() && !IsLoginMissing(msg);
                    // Nothing waits for a new one, so the old one stays the one of this conversation, and the next start or message tries it again.
                    if (wasOld && m_waitingPrompts.empty()) return Fail("This conversation could not be opened again: " + WhyOf(msg));
                    if (wasOld) {
                        fallbackStart.goesOn = false;
                        fallbackStart.session.clear();
                        OpenSession(fallbackStart, std::move(onSession), std::move(onModels));
                        return;
                    }
                    return Fail(WhyOf(msg));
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
                    m_currentMode = ToEditorMode(TextOf(modesObj, "currentModeId"), m_provider);
                    m_availableModes = ModesOf({PartOf(modesObj, "availableModes").begin(), PartOf(modesObj, "availableModes").end()}, "id", m_provider);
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
                    TakeEffort(configs);
                }
                if (m_isGrok && m_availableModes.empty()) { // it takes these two and does not list them
                    m_availableModes = {{"default", "Default", ""}, {"plan", "Plan", ""}};
                    m_currentMode = "default";
                }
                m_firstMode = m_currentMode;
                if (onModels) onModels(models, m_availableModes, currentModel, TrueMode());

                m_isReady = true;
                m_seeksTasks = m_isKimi && wasLoaded;
                if (!m_pendingModel.empty()) SetModel(m_pendingModel);
                if (!m_pendingEffort.empty()) SetEffort(m_pendingEffort);
                // A "defaultMode": "auto" of Claude Code turns this on in Grok, whatever mode it is told. Its reviewer would then decide before the
                // person is asked, with a request of the plan for each command.
                if (m_isGrok) SendNotification("_x.ai/yolo_mode_changed", {{"sessionId", m_sessionId}, {"yolo_mode", false}, {"auto_mode", false}});
                SetMode(m_pendingMode); // the last one, so that it counts whatever the others changed
                FlushWaiting();
            });
}

void AcpLink::End() {
    m_process.Kill();
    m_replies.clear();
    m_permissions.clear();
    m_waitingPrompts.clear();
    m_openTools.clear();
    m_works.clear();
    m_tasksPromptId = -1;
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
    Json blocks = ToAcpPromptBlocks(content);
    if (m_isGrok && StopsTheQuestions(blocks)) {
        m_events.push_back({{"type", "result"}, {"is_error", true}, {"result", "The editor does not send /always-approve, because after it Grok never asks"}});
        return FlushWaiting();
    }
    CloseLiveBlock(m_events); // Kimi can speak by itself, without an end
    m_turnActive = true;
    m_wasCancelled = false;
    m_activePromptId = m_nextRpcId;
    SendRpc("session/prompt", {{"sessionId", m_sessionId}, {"prompt", std::move(blocks)}});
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
        TakeEffort(PartOf(PartOf(msg, "result"), "configOptions"));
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
    const bool isOfEditor = (asked == "acceptEdits" || asked == "auto") && !std::ranges::contains(m_availableModes, asked, &ProviderModeInfo::id);
    m_editorMode = isOfEditor ? asked : "";
    const std::optional<std::string> known = ModeFor(isOfEditor ? "default" : asked);
    if (!known) return MissMode(asked, "");
    const std::string& wanted = *known;
    if (wanted.empty() || (m_changes == 0 && wanted == m_currentMode)) return CheckMode();

    const auto onReply = [this, mode, wanted](const Json& msg) {
        if (!msg.contains("error") && !PartOf(PartOf(msg, "result"), "configOptions").is_array()) m_currentMode = wanted;
        if (m_currentMode != wanted && mode == m_pendingMode) MissMode(wanted, TextOf(PartOf(msg, "error"), "message"));
        else CheckMode();
    };
    const ModeName* name = FindModeName(m_provider, wanted, &ModeName::ofEditor);
    const std::string id = name ? std::string(name->ofAgent) : wanted;
    if (!m_modeConfigId.empty()) Configure("session/set_config_option", {{"configId", m_modeConfigId}, {"value", id}}, onReply);
    else Configure("session/set_mode", {{"modeId", id}}, onReply);
}

void AcpLink::SetEffort(const std::string& effort) {
    m_pendingEffort = effort;
    if (!m_isReady || effort.empty() || m_effortConfigId.empty()) return;
    Configure("session/set_config_option", {{"configId", m_effortConfigId}, {"value", effort}});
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

void AcpLink::TellTool(const std::string& id, const std::string& name, const Json& input, std::vector<Json>& out) {
    out.push_back({{"type", "system"}, {"subtype", "pre_tool_use"}, {"tool_name", name}, {"input", input}});
    out.push_back({{"type", "assistant"}, {"message", {{"content", Json::array({{{"type", "tool_use"}, {"id", id}, {"name", name}, {"input", input}}})}}}});
    if (m_isKimi && !m_isLoading) BeginWork(id, name, input, out);
}

void AcpLink::BeginWork(const std::string& id, const std::string& name, const Json& input, std::vector<Json>& out) {
    const bool isAgent = name == "Agent";
    if (id.empty() || m_works.contains(id) || (isAgent ? input.empty() : name != "Bash" || !FlagOf(input, "run_in_background"))) return;
    m_works[id] = {.isAgent = isAgent, .about = TextOf(input, "description"), .command = TextOf(input, "command")};
    if (!isAgent) return; // it gets its row when it truly went to the background
    out.push_back(TaskEvent("task_started", id, id, {{"task_type", "local_agent"}, {"description", TextOf(input, "description")}, {"subagent_type", TextOf(input, "subagent_type")}}));
    out.push_back(TaskEvent("task_progress", id, id, {{"description", "Working"}}));
}

void AcpLink::FollowWork(const std::string& id, const std::string& answer, bool hasFailed, std::vector<Json>& out) {
    const auto found = m_works.find(id);
    if (found == m_works.end()) return void(m_seeksTasks |= m_isKimi && !m_isLoading && !hasFailed && WentToBackground(answer)); // its list says what it is
    Work& work = found->second;
    const std::string task = LineAfter(answer, "task_id: ");
    if (!hasFailed && task.starts_with(work.isAgent ? "agent-" : "bash-")) {
        work.task = task, m_tasksSeen = std::chrono::steady_clock::now();
        if (!work.isAgent) out.push_back(TaskEvent("task_started", id, id, {{"task_type", "local_bash"}, {"is_backgrounded", true}}));
        out.push_back(TaskEvent("task_progress", id, id, {{"description", "In the background"}, {"is_backgrounded", true}}));
        return;
    }
    if (work.isAgent || work.isBehind) out.push_back(TaskEvent("task_notification", id, id, {{"status", hasFailed || LineAfter(answer, "status: ") == "failed" ? "failed" : "completed"}}));
    m_works.erase(found);
}

void AcpLink::KeepOpenWork(bool isCut, std::vector<Json>& out) {
    for (const auto& [id, tool] : std::exchange(m_openTools, {})) {
        if (!FlagOf(tool.input, "run_in_background") && (isCut || !m_listsTasks)) { // its list tells if one of these is there after all
            m_seeksTasks |= isCut;
            continue;
        }
        if (isCut && !m_listsTasks) continue;
        Work& work = m_works[id];
        work = {.isAgent = tool.name == "Agent", .isBehind = true, .wasCut = isCut, .about = TextOf(tool.input, "description"), .command = TextOf(tool.input, "command")};
        m_seeksTasks = true;
        if (!work.isAgent) out.push_back(TaskEvent("task_started", id, id, {{"task_type", "local_bash"}, {"description", work.about.empty() ? work.command.empty() ? tool.name : work.command : work.about}, {"is_backgrounded", true}}));
        out.push_back(TaskEvent("task_progress", id, id, {{"description", "In the background"}, {"is_backgrounded", true}}));
    }
    std::erase_if(m_works, [](const auto& each) { return each.second.task.empty() && !each.second.isBehind; }); // the turn took them with it
}

void AcpLink::MatchWorks(const std::map<std::string, std::string>& tasks, std::vector<Json>& out) {
    const auto isAgentTask = [](const std::string& task) { return task.starts_with("agent-"); };
    const auto isOpen = [&](const auto& each) { return each.second.isBehind && each.second.task.empty() && m_askedTasks.contains(each.first); };
    const auto isFree = [&](const auto& listed) { return std::ranges::none_of(m_works, [&](const auto& each) { return each.second.task == listed.first; }); };
    const auto firstLine = [](const std::string& text) { return text.substr(0, text.find_first_of("\r\n")); };
    for (auto& each : m_works) {
        if (!isOpen(each)) continue;
        Work& work = each.second;
        const auto found = std::ranges::find_if(tasks, [&](const auto& listed) {
            return !listed.second.empty() && isAgentTask(listed.first) == work.isAgent && (listed.second == firstLine(work.about) || listed.second == firstLine(work.command)) && isFree(listed);
        });
        if (found != tasks.end()) work.task = found->first;
    }
    for (const bool isAgent : {true, false}) { // the list can name it in other words, and then only one that is alone is sure
        const auto isOfKind = [&](const auto& each) { return isOpen(each) && each.second.isAgent == isAgent; };
        const auto isTaskOfKind = [&](const auto& listed) { return isAgentTask(listed.first) == isAgent && isFree(listed); };
        if (std::ranges::count_if(m_works, isOfKind) == 1 && std::ranges::count_if(tasks, isTaskOfKind) == 1)
            std::ranges::find_if(m_works, isOfKind)->second.task = std::ranges::find_if(tasks, isTaskOfKind)->first;
    }
    std::erase_if(m_works, [&](const auto& each) {
        if (!isOpen(each)) return false;
        out.push_back(TaskEvent("task_notification", each.first, each.first, {{"status", each.second.wasCut ? "stopped" : "ended"}}));
        return true;
    });
}

void AcpLink::TakeSubagent(const Json& update, std::vector<Json>& out) {
    const std::string kind = GrokText(update, "sessionUpdate", "session_update"), id = GrokText(update, "subagent_id", "subagentId");
    const bool begins = kind == "subagent_spawned" || kind == "SubagentSpawned", ends = kind == "subagent_finished" || kind == "SubagentFinished";
    if (id.empty() || (!begins && !ends && kind != "subagent_progress" && kind != "SubagentProgress")) return;
    const auto tell = [&](const char* subtype, Json more) {
        more["tells_moves"] = true;
        out.push_back(TaskEvent(subtype, id, id, std::move(more)));
    };
    const bool isKnown = m_subagents.contains(id);
    if (!isKnown && ends) return;
    Subagent& agent = m_subagents[id];
    if (!isKnown || (begins && agent.isOver)) { // one that goes on has the same id. Its first message can be missing too
        agent = {};
        tell("task_started", {{"task_type", "local_agent"}, {"description", TextOf(update, "description")}, {"subagent_type", GrokText(update, "subagent_type", "subagentType")}, {"is_backgrounded", true}});
        tell("task_progress", {{"description", "Working"}});
    }
    if (agent.isOver || begins) return;
    if (ends) {
        const std::string status = TextOf(update, "status");
        const bool isStopped = status == "cancelled" || status == "canceled" || status == "stopped" || status == "killed", hasFailed = status == "failed" || status == "error" || (status.empty() && !TextOf(update, "error").empty());
        agent.isOver = true;
        return tell("task_notification", {{"status", isStopped ? "stopped" : hasFailed ? "failed" : "completed"}});
    }
    // It may tell this by the clock, and only what it used more is a sign of it.
    const Json &tools = GrokPart(update, "tool_call_count", "toolCallCount"), &turns = GrokPart(update, "turn_count", "turnCount"), &tokens = GrokPart(update, "tokens_used", "tokensUsed");
    std::string numbers = Json::array({tools, turns, tokens}).dump();
    if (numbers == std::exchange(agent.numbers, numbers) && !(tools.is_null() && turns.is_null() && tokens.is_null())) return;
    const int64_t used = tools.is_number() ? tools.get<int64_t>() : 0;
    tell("task_progress", {{"description", used > 0 ? std::format("Working, {} {} used", used, used == 1 ? "tool" : "tools") : "Working"}});
}

void AcpLink::TakeCommand(const Json& update, std::vector<Json>& out) {
    const std::string kind = GrokText(update, "sessionUpdate", "session_update");
    const bool begins = kind == "task_backgrounded" || kind == "TaskBackgrounded";
    if (!begins && kind != "task_completed" && kind != "TaskCompleted") return;
    const Json& snapshot = GrokPart(update, "task_snapshot", "taskSnapshot");
    const Json& told = begins || !snapshot.is_object() ? update : snapshot;
    const std::string id = GrokText(told, "task_id", "taskId");
    if (id.empty() || m_subagents.contains(id)) return;
    if (begins) {
        if (!m_commands.insert(id).second) return;
        std::string about = TextOf(told, "description");
        for (const auto& [name, other] : {std::pair{"monitor_description", "monitorDescription"}, std::pair{"command", "command"}})
            if (about.empty()) about = GrokText(told, name, other);
        out.push_back(TaskEvent("task_started", id, GrokText(told, "tool_call_id", "toolCallId"), {{"task_type", "local_bash"}, {"description", about}, {"is_backgrounded", true}, {"output_file", GrokText(told, "output_file", "outputFile")}}));
    } else if (m_commands.erase(id)) {
        const Json& code = GrokPart(told, "exit_code", "exitCode");
        const bool isStopped = FlagOf(told, "explicitly_killed") || FlagOf(told, "explicitlyKilled"), hasFailed = code.is_number() && code.get<double>() != 0;
        out.push_back(TaskEvent("task_notification", id, "", {{"status", isStopped ? "stopped" : hasFailed ? "failed" : "completed"}}));
    }
}

void AcpLink::AskTasks() {
    if (!m_isReady || m_hasFailed || m_turnActive || m_changes > 0 || !m_listsTasks || m_tasksPromptId != -1) return;
    m_askedTasks.clear();
    for (const auto& [id, work] : m_works)
        if (!work.task.empty() || work.isBehind) m_askedTasks.insert(id);
    if (!m_seeksTasks && (m_askedTasks.empty() || std::chrono::steady_clock::now() - m_tasksSeen < m_asksTasksEvery)) return;
    m_isTasksHeard = false;
    m_tasksPromptId = m_nextRpcId;
    SendRpc("session/prompt", {{"sessionId", m_sessionId}, {"prompt", Json::array({{{"type", "text"}, {"text", "/tasks"}}})}});
}

bool AcpLink::TakeTasks(const std::string& text, std::vector<Json>& out) {
    const std::optional<TaskList> list = m_tasksPromptId == -1 || m_isTasksHeard ? std::nullopt : TasksIn(text);
    if (!list) return false;
    m_isTasksHeard = true;
    if (!list->isKnown) return true;
    MatchWorks(list->tasks, out);
    std::erase_if(m_works, [&](const auto& each) {
        const auto& [id, work] = each;
        if (work.task.empty() || !m_askedTasks.contains(id) || list->tasks.contains(work.task)) return false;
        out.push_back(TaskEvent("task_notification", id, id == work.task ? "" : id, {{"status", "ended"}})); // nobody tells how
        return true;
    });
    if (!std::exchange(m_seeksTasks, false)) return true;
    // One whose call has no result yet is in the answer too, and nothing says which one it is.
    if (std::ranges::any_of(m_works, [](const auto& each) { return each.second.task.empty(); })) return true;
    for (const auto& [task, about] : list->tasks) {
        if (std::ranges::any_of(m_works, [&](const auto& each) { return each.second.task == task; })) continue;
        const bool isAgent = task.starts_with("agent-");
        m_works[task] = {.task = task, .isAgent = isAgent};
        out.push_back(TaskEvent("task_started", task, "", {{"task_type", isAgent ? "local_agent" : "local_bash"}, {"description", about}, {"is_backgrounded", true}}));
        out.push_back(TaskEvent("task_progress", task, "", {{"description", "In the background"}}));
    }
    return true;
}

void AcpLink::FillTool(const std::string& id, const Json& update, std::vector<Json>& out) {
    const auto found = m_openTools.find(id);
    if (found == m_openTools.end()) return;
    OpenTool& tool = found->second;
    const Json& input = PartOf(update, "rawInput");
    if (!tool.input.empty() || !input.is_object() || input.empty()) return;
    // The title of an update is mostly a sentence about the work, so a name that is known stays.
    if (const std::string title = EditorNameOf(TextOf(update, "title")); !title.empty() && (!tool.isNamed || title.starts_with("mcp__"))) tool.name = EditorNameOf(ToolNameOf(update));
    Json innerArgs;
    if (const std::string inner = LazyMcpInside(tool.name, input, innerArgs); !inner.empty()) {
        tool.name = inner;
        tool.input = std::move(innerArgs);
    } else {
        tool.input = input;
    }
    TellTool(id, tool.name, tool.input, out); // the same id, so the entry on the screen takes it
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
        if (text.empty() || (!isThought && TakeTasks(text, out))) return;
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
        std::string name = EditorNameOf(ToolNameOf(update));
        Json input = PartOf(update, "rawInput").is_object() ? PartOf(update, "rawInput")
                     : PartOf(update, "args").is_object()   ? PartOf(update, "args")
                                                            : Json::object();
        if (const std::string inside = m_isGrok ? ToolInside(name, input) : ""; !inside.empty()) {
            name = inside;
            input = Json(PartOf(input, "tool_input"));
        } else {
            Json innerArgs;
            if (const std::string inner = LazyMcpInside(name, input, innerArgs); !inner.empty()) {
                name = inner;
                input = std::move(innerArgs);
            }
        }
        TellTool(id, name, input, out);
        if (!id.empty()) m_openTools[id] = {name, !TextOf(update, "title").empty() || !TextOf(update, "name").empty(), std::move(input)};
        return;
    }

    if (kind == "tool_call_update") {
        const std::string status = TextOf(update, "status"), id = TextOf(update, "toolCallId");
        FillTool(id, update, out);
        if (status != "completed" && status != "failed") return;
        CloseLiveBlock(out);
        m_openTools.erase(id);
        out.push_back({{"type", "user"}, {"message", {{"content", Json::array({{{"type", "tool_result"}, {"tool_use_id", id}, {"content", ToolUpdateText(update)}, {"is_error", status == "failed"}}})}}}});
        FollowWork(id, ToolUpdateText(update), status == "failed", out);
        return;
    }

    if (kind == "current_mode_update") {
        CloseLiveBlock(out);
        m_currentMode = ToEditorMode(TextOf(update, "currentModeId"), m_provider);
        return CheckMode();
    }

    if (kind == "config_option_update") {
        CloseLiveBlock(out);
        TakeEffort(PartOf(update, "configOptions"));
        if (TakeModes(PartOf(update, "configOptions"))) CheckMode();
        return;
    }

    if (kind == "available_commands_update") {
        Json commands = Json::array();
        for (const Json& each : PartOf(update, "availableCommands")) {
            const std::string name = TextOf(each, "name");
            if (m_isKimi && name == "tasks") m_listsTasks = true;
            if (name.empty() || (m_isGrok && name == "always-approve")) continue; // after it Grok never asks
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
        if (!m_turnActive) { // a turn that Kimi began by itself has no other end
            CloseLiveBlock(out);
            if (m_isKimi && !m_isLoading) KeepOpenWork(false, out);
        }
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
    if (m_wasCancelled && m_turnActive) return AnswerOutcome(pending, {{"outcome", "cancelled"}}); // it asked before it heard of the end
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
    const Json& hook = PartOf(PartOf(params, "_meta"), "hookAsk");
    if (hook.is_object()) toolName = WithoutHook(toolName, TextOf(hook, "hookName"));
    // Grok itself writes this name there, and no word of the model. The title of a call of a server is the tool inside.
    const std::string grokTool = m_isGrok ? TextOf(PartOf(PartOf(toolCall, "_meta"), "x.ai/tool"), "name") : "";
    if (grokTool == "use_tool") toolName = grokTool;
    const Json& rawInput = PartOf(toolCall, "rawInput");
    const bool isTold = rawInput.is_object() && !rawInput.empty();
    Json input = isTold ? rawInput : InputFrom(PartOf(toolCall, "content"));
    if (const auto told = m_openTools.find(toolUseId); !isTold && input.empty() && told != m_openTools.end()) input = told->second.input; // OpenCode asks for a command without it
    if (!isTold && input.contains("changes")) toolName = "Changes of files"; // the box of an edit shows only one
    const std::string inside = m_isGrok ? ToolInside(toolName, input) : "", called = inside.empty() ? toolName : inside;
    // A yes means the one option that allows it this time. With more of them, or none, the person chooses among all.
    if (options.is_array() && !options.empty() && std::ranges::count(options, "allow_once", [](const Json& option) { return TextOf(option, "kind"); }) != 1) {
        pending.question = toolName;
        if (const std::string command = TextOf(input, "command"); !command.empty()) {
            pending.question += "\n" + command;
            if (const std::string about = TextOf(input, "description"); !about.empty()) pending.question += "\n" + about;
        } else if (!input.empty()) pending.question += "\n" + OneLine(input);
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
    const bool startsAgent = m_asksAll && grokTool == "spawn_subagent"; // what it does asks by the plugin, as the calls of its parent
    Json paths = Json::array();
    for (const char* list : {"locations", "content"})
        for (const Json& each : PartOf(toolCall, list))
            if (const std::string path = TextOf(each, "path"); !path.empty()) paths.push_back(path);
    m_permissions[requestId] = std::move(pending);

    out.push_back({
        {"type", "control_request"},
        {"request_id", requestId},
        {"request",
         {
             {"subtype", "can_use_tool"},
             {"tool_use_id", toolUseId},
             {"tool_name", toolName},
             {"kind", TextOf(toolCall, "kind")},
             {"paths", std::move(paths)},
             {"called", called}, // for the lock of the steps, whatever box the question gets
             {"starts_agent", startsAgent},
             {"input", input},
             {"permission_suggestions", Json::array()},
             {"decision_reason", TextOf(hook, "hookName").starts_with("plugin/nexteditor-asks/") || !hook.is_object() ? TextOf(params, "reason") : TextOf(hook, "reason")},
         }},
    });
}

void AcpLink::HandleRpcMessage(const Json& message, std::vector<Json>& out) {
    const std::string method = TextOf(message, "method");

    if (method.empty() && message.contains("id")) {
        const Json& idVal = PartOf(message, "id");
        if (idVal.is_number_integer()) {
            const int id = idVal.get<int>();
            if (id == m_tasksPromptId) { // no turn, so nothing of the screen ends with it
                if (!m_isTasksHeard && !message.contains("error")) m_listsTasks = false; // in other words, which are on the screen now, once and not every time
                m_tasksPromptId = -1, m_seeksTasks = false, m_tasksSeen = std::chrono::steady_clock::now();
                return;
            }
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
            if (m_isKimi) KeepOpenWork(message.contains("error") || TextOf(PartOf(message, "result"), "stopReason") == "cancelled", out);
            if (message.contains("error")) {
                out.push_back({{"type", "result"}, {"is_error", true}, {"result", WhyOf(message)}});
            } else {
                const Json& res = PartOf(message, "result");
                const std::string stopReason = TextOf(res, "stopReason");
                Json evt = {{"type", "result"}, {"is_error", false}, {"stop_reason", stopReason}};
                if (const Json& usage = PartOf(res, "usage"); usage.is_object()) evt["usage"] = usage;
                else if (const Json& turnUsage = PartOf(PartOf(PartOf(res, "_meta"), "antigravity"), "turnUsage"); turnUsage.is_object()) evt["usage"] = turnUsage;
                else if (const Json& metaUsage = PartOf(PartOf(res, "_meta"), "usage"); metaUsage.is_object()) {
                    evt["usage"] = metaUsage;
                    if (metaUsage.contains("cachedReadTokens")) evt["usage"]["cacheReadTokens"] = metaUsage["cachedReadTokens"];
                }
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
        const Json& params = PartOf(message, "params");
        const size_t before = out.size();
        HandleSessionUpdate(PartOf(params, "update"), out);
        if (!m_isLoading) return;
        const auto time = static_cast<int64_t>(NumberOf(PartOf(params, "_meta"), "agentTimestampMs") / 1000); // only Grok tells it
        for (size_t i = before; i < out.size(); ++i) out[i]["past_time"] = time;
        return;
    }

    if (m_isGrok && IsGrokUpdate(method) && !message.contains("id")) {
        const Json &params = PartOf(message, "params"), &update = PartOf(params, "update");
        const bool isPast = m_isLoading || FlagOf(PartOf(params, "_meta"), "isReplay") || FlagOf(PartOf(update, "_meta"), "isReplay");
        const Json& told = update.is_object() ? update : params;
        if (!isPast) TakeSubagent(told, out), TakeCommand(told, out); // those of before ended with their program
        return;
    }

    if (!method.empty() && message.contains("id")) m_process.SendLine(AnswerToUnknown(message));
}

std::vector<Json> AcpLink::Read() {
    const bool isAlive = m_process.IsRunning(); // asked before reading, so that the last lines are not lost
    std::vector<Json> messages = std::exchange(m_events, {});
    for (const std::string& line : m_process.ReadLines()) {
        if (m_hasFailed) break; // what it said after it was stopped
        Json message = Json::parse(line, nullptr, false);
        if (!message.is_object()) {
            if (!line.empty()) m_lastWords = line;
            m_isTooOld |= line.contains("--plugin-dir");
            continue;
        }
        HandleRpcMessage(message, messages);
        std::ranges::move(std::exchange(m_events, {}), std::back_inserter(messages));
    }
    if (m_isTooOld && !isAlive && m_startAgain) {
        m_replies.clear(), m_lastWords.clear(), m_isTooOld = false;
        std::exchange(m_startAgain, {})();
    }
    AskTasks();
    return messages;
}

} // namespace next

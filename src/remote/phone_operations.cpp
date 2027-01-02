#include "agent/tool_look.h"
#include "app/app.h"
#include "platform/secrets.h"
#include "remote/host_asks.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <functional>
#include <imgui.h>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <utility>

/// What the page of the phone shows of a conversation. Only the host asks for it. See docs/specs/phone.md.
namespace next {
namespace {

using Kind = ChatEntry::Kind;

/// The last ones, which is what the person looks at on a phone.
constexpr size_t kMostEntries = 80;
constexpr size_t kLongestText = 6000, kLongestLine = 300, kLongestDetail = 16000, kLongestOutput = 12000; // bytes
constexpr size_t kMostChanged = 400; // lines

/// A key in the answer of a tool has no reason to be on another screen.
std::string Shown(std::string text, size_t most) { return Start(HasKey(text) ? HideSecrets(text) : std::move(text), most); }

const char* NameOf(Kind kind) {
    switch (kind) {
    case Kind::Person: return "person";
    case Kind::Text: return "text";
    case Kind::Thinking: return "thinking";
    case Kind::Tool: return "tool";
    case Kind::Local: return "local";
    case Kind::Notice: return "notice";
    case Kind::Problem: return "problem";
    case Kind::Relayed: return "relayed";
    }
    return "";
}

const char* NameOf(ToolUse::State state) {
    switch (state) {
    case ToolUse::State::Writing: return "writing";
    case ToolUse::State::Working: return "working";
    case ToolUse::State::Asking: return "asking";
    case ToolUse::State::Done: return "done";
    case ToolUse::State::Failed: return "failed";
    case ToolUse::State::Refused: return "refused";
    }
    return "";
}

const char* NameOf(EndedAgent::End end) {
    switch (end) {
    case EndedAgent::End::Done: return "done";
    case EndedAgent::End::Failed: return "failed";
    case EndedAgent::End::Stopped: return "stopped";
    case EndedAgent::End::Ended: return "ended";
    }
    return "";
}

Json Describe(const App& app, const ChatEntry& entry) {
    Json json = {{"number", entry.number}, {"kind", NameOf(entry.kind)}, {"time", entry.time}};
    if (entry.isLive) json["isLive"] = true;
    if (!entry.from.empty()) json["from"] = entry.from;
    if (entry.kind != Kind::Tool) {
        json["text"] = Shown(entry.kind == Kind::Relayed ? ReportText(entry.text) : entry.text, kLongestText);
        if (!entry.attachments.empty()) json["attachments"] = entry.attachments.size();
        return json;
    }
    const ToolUse& tool = entry.tool;
    const ToolLook look = LookOf(app, tool, InputOf(tool));
    json["tool"] = {{"id", tool.id}, {"name", look.name}, {"what", Shown(look.what, kLongestLine)}, {"note", Shown(look.note, kLongestLine)}, {"state", NameOf(tool.state)}};
    if (!tool.progress.empty()) json["tool"]["progress"] = Shown(tool.progress, kLongestLine);
    if (IsOfAgent(tool)) json["tool"]["agent"] = AgentNameOf(tool);
    return json;
}

/// Those that work first, and then the ones that ended, the last one first.
Json AgentsOf(const App& app, const Conversation& tab) {
    Json agents = Json::array();
    const auto add = [&](const RunningAgent& agent, const char* state, int64_t since) {
        const ChatEntry* entry = tab.Lines().FindTool(agent.tool);
        const TokenUse tokens = tab.Lines().TokensOf(agent.tool);
        Json each = {{"tool", agent.tool}, {"name", agent.name}, {"kind", agent.kind}, {"about", Shown(agent.about, kLongestLine)}, {"state", state}, {"since", since}, {"tokens", tokens.input + tokens.output}, {"hasSteps", entry && !entry->tool.steps.empty()}};
        if (std::string_view(state) == "working") each["doing"] = Shown(DoingOf(app, agent, entry), kLongestLine);
        agents.push_back(std::move(each));
    };
    for (const RunningAgent& agent : tab.Lines().Agents()) add(agent, agent.isWaiting ? "waiting" : "working", agent.started);
    for (const EndedAgent& ended : tab.Lines().Ended() | std::views::reverse)
        if (std::ranges::none_of(tab.Lines().Agents(), [&](const RunningAgent& agent) { return agent.tool == ended.agent.tool; })) add(ended.agent, NameOf(ended.end), ended.time);
    return agents;
}

const char* NameOf(TodoStep::State state) { return state == TodoStep::State::Done ? "done" : state == TodoStep::State::Working ? "working" : "waiting"; }

/// The entries of a conversation, or the steps of one of its agents.
const std::vector<ChatEntry>& EntriesOf(const Conversation& tab, const std::string& agent) {
    if (agent.empty()) return tab.Lines().Entries();
    const ChatEntry* entry = tab.Lines().FindTool(agent);
    if (!entry || !IsOfAgent(entry->tool)) throw std::runtime_error("That agent is not in this conversation any more");
    return entry->tool.steps;
}

std::optional<Json> GiveConversation(App& app, RemoteCall& call) {
    const Conversation& tab = Asked(app, call);
    const std::vector<ChatEntry>& all = EntriesOf(tab, call.Get<std::string>("agent", ""));
    const size_t from = all.size() > kMostEntries ? all.size() - kMostEntries : 0;
    Json entries = Json::array();
    for (const ChatEntry& entry : all | std::views::drop(from))
        if (entry.kind == Kind::Tool || !entry.text.empty() || !entry.attachments.empty()) entries.push_back(Describe(app, entry));
    Json todos = Json::array();
    for (const TodoStep& step : tab.Lines().Todos()) todos.push_back({{"text", Shown(step.text, kLongestLine)}, {"state", NameOf(step.state)}});
    Json answer = {{"title", tab.Title()}, {"isWorking", tab.IsWorking()}, {"earlier", from}, {"entries", std::move(entries)}, {"todos", std::move(todos)}, {"agents", AgentsOf(app, tab)}};
    if (!tab.Questions().empty()) answer["question"] = DescribeQuestion(app, tab, kLongestDetail);
    // The page asks again and again, and mostly nothing changed.
    const std::string version = std::format("{:016x}", std::hash<std::string>()(answer.dump(-1, ' ', false, Json::error_handler_t::replace)));
    if (call.Get<std::string>("after", "") == version) return Json{{"version", version}, {"isSame", true}};
    answer["version"] = version;
    return answer;
}

std::optional<Json> GiveStep(App& app, RemoteCall& call) {
    const ChatEntry* entry = Asked(app, call).Lines().FindTool(call.Get<std::string>("tool", ""));
    if (!entry) throw std::runtime_error("That step is not in this conversation any more");
    const ToolUse& tool = entry->tool;
    const Json input = InputOf(tool);
    Json change = Json::array();
    const std::vector<DiffLine> lines = ChangeOf(app, tool, input);
    for (const DiffLine& line : lines | std::views::take(kMostChanged)) {
        const char* kind = line.kind == DiffLine::Kind::Added ? "+" : line.kind == DiffLine::Kind::Removed ? "-" : line.kind == DiffLine::Kind::Gap ? "~" : " ";
        change.push_back({{"kind", kind}, {"line", line.after ? line.after : line.before}, {"text", Shown(line.text, kLongestLine)}});
    }
    std::string asked;
    if (lines.empty())
        for (const auto& [name, value] : input.items()) {
            const std::string text = value.is_string() ? value.get<std::string>() : value.dump(2, ' ', false, Json::error_handler_t::replace);
            asked += (asked.empty() ? "" : "\n") + (name == "command" ? text : name + ": " + text);
        }
    return Json{{"state", NameOf(tool.state)}, {"asked", Shown(std::move(asked), kLongestOutput)}, {"change", std::move(change)}, {"isCut", lines.size() > kMostChanged}, {"output", Shown(tool.output, kLongestOutput)}, {"pictures", tool.pictures.size()}};
}

constexpr double kLongestStart = 90;

/// Waits until Tailscale gives the page, or says what the person has to do. It opens nothing for a phone that is not connected.
std::optional<Json> StartPage(App& app, RemoteCall& call) {
    if (!GetSettings().On("remote.enabled")) throw std::runtime_error("The setting remote.enabled is off, and the page needs it");
    if (!call.frames) {
        PhoneLink::TurnOn();
        GetSettings().Update(ImGui::GetTime(), true); // the host reads the file, which waits while the person is in the message box
    }
    Json& notes = call.notes;
    if (!call.take) {
        // The host may have to start first, and the page a moment after it.
        if (notes.contains("state") && FlagOf(notes["state"], "isOn") && NumberOf(notes["state"], "port") > 0) {
            const Json& net = PartOf(notes["state"], "tailscale");
            const std::string problem = TextOf(net, "problem"), link = TextOf(net, "link");
            const bool isShared = FlagOf(net, "isShared"), hasLooked = isShared || !problem.empty() || !TextOf(net, "address").empty();
            if (isShared || !FlagOf(net, "isInstalled")) {
                if (isShared || !problem.empty()) {
                    app.phone.Show();
                    return Json{{"isShared", isShared}, {"address", TextOf(net, "address")}, {"problem", problem}, {"next", isShared ? "The person makes a code in the window that is open now, scans it with the phone and presses Allow. Only the person can" : "The person does what the problem says"}};
                }
            } else if (notes.value("hasStarted", false) && !FlagOf(net, "isChanging") && !problem.empty() && call.seconds > notes.value("started", 0.0) + 3) {
                app.phone.Show();
                return Json{{"isShared", false}, {"problem", problem}, {"link", link}, {"next", "The person does what the problem says, in the window that is open now"}};
            }
            if (hasLooked && !notes.value("hasStarted", false)) {
                notes["hasStarted"] = true, notes["started"] = call.seconds;
                app.link.Ask("phone.start", Json::object(), [](const Json&, const std::string&) {});
            }
        }
        if (call.seconds > kLongestStart) throw std::runtime_error("The page did not start in time: " + app.link.Problem());
        if (call.seconds < notes.value("next", 0.0)) return std::nullopt;
        notes["next"] = call.seconds + 1;
        const auto said = std::make_shared<std::pair<bool, Json>>();
        app.link.Ask("phone.state", Json::object(), [said](const Json& state, const std::string&) { *said = {true, state.is_object() ? state : Json::object()}; });
        call.take = [said]() -> Json { return said->first ? said->second : Json(); };
    }
    if (const Json state = call.take(); !state.is_null()) notes["state"] = state, call.take = nullptr;
    return std::nullopt;
}

} // namespace

std::vector<RemoteOperation> PhoneOperations() {
    return {
        {"start_phone_page", "Turns on the page that shows the editors and agents of the person on their phone, connects Tailscale and shares the page with their own devices. Opens the window where the person connects a phone: only the person can do that. Use it when the person asks for it.", "{}", {}, RemoteEffect::Changes, StartPage},
        {"conversation", "What a conversation says and does, for the page of the phone.", R"({"session": {"type": "string"}, "agent": {"type": "string"}, "after": {"type": "string"}})", {"session"}, RemoteEffect::Reads, GiveConversation, true},
        {"step", "One use of a tool with what it was asked and what it answered, for the page of the phone.", R"({"session": {"type": "string"}, "tool": {"type": "string"}})", {"session", "tool"}, RemoteEffect::Reads, GiveStep, true},
    };
}

} // namespace next

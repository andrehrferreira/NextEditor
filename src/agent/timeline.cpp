#include "agent/timeline.h"
#include "agent/accounts.h"
#include "agent/claude_link.h"
#include "agent/relay.h"
#include "agent/work.h"
#include <algorithm>
#include <format>
#include <optional>
#include <utility>

namespace next {
namespace {

using Kind = ChatEntry::Kind;
using State = ToolUse::State;
using End = EndedAgent::End;

/// What the programs around Claude Code put in a message of the person, for the model and not for people.
constexpr std::string_view kHidden[] = {"<system-reminder>", "<ide_", "<local-command-caveat>", "<task-notification>", "<user-prompt-submit-hook>", "Caveat: The messages below"};
constexpr std::string_view kInterrupted = "[Request interrupted by user";
/// The seconds in which Claude Code wakes an agent whose command ended. It takes 0.1, and its row stays as long.
constexpr int64_t kWakesIn = 2;
/// Seconds without a sign of an agent before its row says so, and before it says so in the colour of a warning.
constexpr int64_t kStillAfter = 120, kStillLong = 600;

/// What is between <name> and </name>, empty when it is not there.
std::string Between(const std::string& text, const std::string& name) {
    const std::string open = "<" + name + ">", close = "</" + name + ">";
    const size_t from = text.find(open), to = text.find(close);
    return from == std::string::npos || to == std::string::npos || to < from ? "" : text.substr(from + open.size(), to - from - open.size());
}

/// All the text of a message, in one string.
std::string AllText(const Json& content) {
    if (content.is_string()) return content.get<std::string>();
    std::string text;
    if (content.is_array())
        for (const Json& part : content)
            if (TextOf(part, "type") == "text") text += (text.empty() ? "" : "\n") + TextOf(part, "text");
    return text;
}

/// Whether Claude Code wrote it for itself, such as the summary of what was compacted. The file of the conversation says what it is, and the stream only this.
bool IsOfClaudeCode(const Json& message) { return FlagOf(message, "isMeta") || FlagOf(message, "isCompactSummary") || FlagOf(message, "isSynthetic"); }

/// Who sent a message that came as one of the person and that the person did not write, empty when the person wrote it.
std::string SenderOf(const Json& message, const std::string& text) {
    const Json& origin = PartOf(message, "origin");
    std::string kind = TextOf(origin, "kind");
    constexpr std::string_view kOthers[] = {"Another Claude session", kFromBot, kFromAgent, kFromOwnAgent, kFromParent, "<agent-message", "<cross-session-message", "[Subagent hand-back]"};
    const bool isOther = kind == "peer" || std::ranges::any_of(kOthers, [&](std::string_view start) { return text.starts_with(start); });
    if (const size_t at = text.find("<agent-message from=\""); isOther && at != std::string::npos) {
        const size_t from = at + std::string_view("<agent-message from=\"").size();
        if (std::string name = text.substr(from, text.find('"', from) - from); !name.empty()) return name; // never as if the person wrote it
    }
    if (isOther) return TextOf(origin, "from").empty() ? "Another session" : TextOf(origin, "from");
    if (kind == "task-notification" || text.starts_with("<task-notification>")) return "Task";
    if (text.starts_with("[SYSTEM NOTIFICATION")) return "Claude Code";
    if (!kind.empty() && IsOfClaudeCode(message)) return kind;
    return "";
}

/// Without the codes that colour the text of a terminal.
std::string WithoutColors(const std::string& text) {
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\x1b') {
            plain += text[i];
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == '[')
            for (i += 2; i < text.size() && !(text[i] >= '@' && text[i] <= '~');) ++i;
    }
    return plain;
}

std::vector<std::string> PicturesIn(const Json& content) {
    std::vector<std::string> pictures;
    if (content.is_array())
        for (const Json& part : content)
            if (TextOf(part, "type") == "image")
                if (std::string data = TextOf(PartOf(part, "source"), "data"); !data.empty()) pictures.push_back(std::move(data));
    return pictures;
}

TodoStep::State StateNamed(const std::string& name) {
    return name == "completed" ? TodoStep::State::Done : name == "in_progress" ? TodoStep::State::Working : TodoStep::State::Waiting;
}

ChatEntry* FindIn(std::vector<ChatEntry>& entries, const std::string& id) {
    for (auto entry = entries.rbegin(); entry != entries.rend(); ++entry) {
        if (entry->kind != Kind::Tool) continue;
        if (entry->tool.id == id) return &*entry;
        if (ChatEntry* inner = FindIn(entry->tool.steps, id)) return inner;
    }
    return nullptr;
}

/// What the agents that still work do is left alone.
void Finish(std::vector<ChatEntry>& entries, const std::vector<RunningAgent>& agents, const std::vector<const BackgroundTask*>& tasks) {
    for (ChatEntry& entry : entries) {
        if (entry.isLive) entry.isLive = false, ++entry.revision;
        if (entry.kind != Kind::Tool || std::ranges::contains(agents, entry.tool.id, &RunningAgent::tool)) continue;
        if (std::ranges::any_of(tasks, [&](const BackgroundTask* task) { return !task->ended && task->tool == entry.tool.id; })) continue;
        Finish(entry.tool.steps, agents, tasks);
        const State state = entry.tool.state;
        if (state == State::Writing || state == State::Working || state == State::Asking) entry.tool.state = State::Refused, ++entry.revision;
    }
}

void ForgetTasks(std::vector<ChatEntry>& entries) {
    for (ChatEntry& entry : entries) {
        if (!entry.tool.task.empty()) entry.tool.task.clear(), ++entry.revision;
        ForgetTasks(entry.tool.steps);
    }
}

/// What an agent was told is part of its conversation. It is told by more than one message.
void AddOrder(ToolUse& tool, const std::string& order) {
    const auto isIt = [&](const ChatEntry& entry) { return entry.kind == Kind::Person && entry.text == order; };
    if (order.empty() || std::ranges::any_of(tool.steps, isIt)) return;
    ChatEntry& entry = tool.steps.emplace_back();
    entry.kind = Kind::Person, entry.text = order, entry.time = Now();
}

} // namespace

bool IsOfAgent(const ToolUse& tool) { return tool.name == "Agent" || tool.name == "Task" || !tool.agent.empty(); }

bool IsInStep(const ToolUse& tool) {
    return std::ranges::any_of(tool.steps, [](const ChatEntry& step) { return step.kind == ChatEntry::Kind::Tool && step.tool.state == ToolUse::State::Working; });
}

std::string StillText(const RunningAgent& agent, const ToolUse* tool) {
    const int64_t still = TaskClock() - agent.moved;
    if (still <= kStillAfter || !agent.tellsMoves || agent.isWaiting || agent.isStopping || (tool && IsInStep(*tool))) return "";
    return std::format("no sign for {} min", still / 60);
}

bool IsStillLong(const RunningAgent& agent) { return TaskClock() - agent.moved > kStillLong; }

std::string AgentNameOf(const ToolUse& tool) {
    if (!tool.agent.empty()) return tool.agent;
    for (const char* name : {"name", "description", "subagent_type"})
        if (std::string text = TextOf(tool.input, name); !text.empty()) return text;
    return "Agent";
}

std::string ReportText(const std::string& relayed) {
    constexpr std::string_view kOpen = "<result>", kClose = "</result>";
    if (!relayed.contains("<task-notification>")) return relayed;
    // The answer of an agent can have the end of the frame in it, and the last one is that of Claude Code.
    const size_t from = relayed.find(kOpen), to = relayed.rfind(kClose);
    std::string report = from == std::string::npos || to == std::string::npos || to < from ? "" : relayed.substr(from + kOpen.size(), to - from - kOpen.size());
    if (report.find_first_not_of(" \r\n\t") == std::string::npos) report = Between(relayed, "summary");
    return report.empty() ? relayed : report;
}

std::string AnswerText(const Json& content) {
    if (content.is_string()) return WithoutColors(content.get<std::string>());
    std::string text;
    if (content.is_array())
        for (const Json& part : content)
            if (const std::string piece = TextOf(part, "text"); !piece.empty()) text += (text.empty() ? "" : "\n") + piece;
    return WithoutColors(text);
}

ChatEntry& Timeline::Add(Kind kind, std::string text) {
    ChatEntry& entry = m_entries.emplace_back();
    entry.kind = kind;
    entry.text = std::move(text);
    entry.time = Now();
    entry.before = m_last;
    return entry;
}

TokenUse Timeline::TokensOf(const std::string& tool) const {
    const auto found = m_tokens.find(tool);
    return found == m_tokens.end() ? TokenUse() : found->second.Total();
}

int64_t Timeline::ContextOf(const std::string& tool) const {
    const auto found = m_tokens.find(tool);
    return found == m_tokens.end() ? 0 : found->second.Context();
}

void Timeline::SetMoved(const std::string& tool, const std::string& task) {
    for (RunningAgent& agent : m_agents)
        if ((!tool.empty() && agent.tool == tool) || (!task.empty() && agent.task == task)) agent.moved = TaskClock();
}

void Timeline::CountTokens(const std::string& tool, const Json& message) {
    SetMoved(tool, "");
    if (PartOf(message, "usage").is_object()) m_tokens[tool].Take(TextOf(message, "id"), PartOf(message, "usage"));
}

const ChatEntry* Timeline::AgentOf(const std::string& tool) const {
    const auto find = [&](const auto& self, const std::vector<ChatEntry>& entries, const ChatEntry* agent) -> std::optional<const ChatEntry*> {
        for (const ChatEntry& entry : entries) {
            if (entry.kind != Kind::Tool) continue;
            if (entry.tool.id == tool) return agent;
            if (const auto found = self(self, entry.tool.steps, IsOfAgent(entry.tool) ? &entry : agent)) return found;
        }
        return std::nullopt;
    };
    return tool.empty() ? nullptr : find(find, m_entries, nullptr).value_or(nullptr);
}

ChatEntry* Timeline::FindTool(const std::string& id) { return id.empty() ? nullptr : FindIn(m_entries, id); }

const std::string& Timeline::BegunBy(const std::string& id) const {
    const auto again = m_calledAgain.find(id);
    return again == m_calledAgain.end() ? id : again->second;
}

ChatEntry& Timeline::ToolOf(const std::string& id, const std::string& name, const Json& input) {
    ChatEntry* found = FindTool(id);
    ChatEntry& entry = found ? *found : Add(Kind::Tool, "");
    entry.tool.id = id, entry.tool.name = name;
    if (input.is_object()) entry.tool.input = input;
    ++entry.revision;
    return entry;
}

std::vector<ChatEntry>& Timeline::PlaceOf(const Json& message) {
    ChatEntry* tool = FindTool(BegunBy(TextOf(message, "parent_tool_use_id")));
    return tool ? tool->tool.steps : m_entries;
}

// ─── The answer while it is written ─────────────────────────────────────────

void Timeline::TakePiece(const Json& event, int64_t now) {
    const std::string type = TextOf(event, "type");
    const int index = static_cast<int>(NumberOf(event, "index"));
    if (type == "message_start") {
        m_writing = TextOf(PartOf(event, "message"), "id");
        CountTokens("", PartOf(event, "message"));
        return m_live.clear();
    }
    if (type == "message_delta") return m_tokens[""].Take(m_writing, PartOf(event, "usage"));
    if (type == "content_block_start") {
        const Json& block = PartOf(event, "content_block");
        const std::string kind = TextOf(block, "type");
        if (kind != "text" && kind != "thinking" && kind != "tool_use") return;
        ChatEntry& entry = Add(kind == "text" ? Kind::Text : kind == "thinking" ? Kind::Thinking : Kind::Tool, "");
        entry.isLive = true;
        entry.tool.id = TextOf(block, "id"), entry.tool.name = TextOf(block, "name");
        entry.time = entry.tool.started = now;
        m_live.emplace_back(index, m_entries.size() - 1);
        return;
    }
    const auto live = std::ranges::find(m_live, index, &std::pair<int, size_t>::first);
    if (type == "content_block_stop") {
        if (live != m_live.end() && live->second < m_entries.size()) m_entries[live->second].isLive = false, ++m_entries[live->second].revision;
        if (live != m_live.end()) m_live.erase(live);
        return;
    }
    if (type != "content_block_delta" || live == m_live.end() || live->second >= m_entries.size()) return;
    ChatEntry& entry = m_entries[live->second];
    const Json& delta = PartOf(event, "delta");
    entry.text += TextOf(delta, "text") + TextOf(delta, "thinking");
    entry.tool.arriving += TextOf(delta, "partial_json");
    entry.seconds = entry.time ? static_cast<double>(now - entry.time) : 0;
    ++entry.revision;
}

void Timeline::TakeAssistant(const Json& message, std::vector<ChatEntry>& place, News& news) {
    const bool isTop = &place == &m_entries;
    const bool isProblem = PartOf(message, "error").is_string() || FlagOf(message, "isApiErrorMessage");
    // The entry of this kind that is still being written, or a new one.
    const auto entryOf = [&](Kind kind) -> ChatEntry& {
        if (isTop)
            for (const auto& live : m_live)
                if (live.second < m_entries.size() && m_entries[live.second].isLive && m_entries[live.second].kind == kind) return m_entries[live.second];
        if (isTop) return Add(kind, "");
        ChatEntry& entry = place.emplace_back();
        entry.kind = kind, entry.time = Now();
        return entry;
    };
    for (const Json& part : PartOf(PartOf(message, "message"), "content")) {
        const std::string type = TextOf(part, "type"), text = TextOf(part, "text");
        if (type == "text" && !text.empty() && text != "No response requested." && text != "(no content)") {
            ChatEntry& entry = entryOf(isProblem ? Kind::Problem : Kind::Text);
            entry.text = text, entry.isLive = false, entry.id = TextOf(message, "uuid"), ++entry.revision;
            news.didSomething |= isTop && !isProblem;
        } else if (type == "thinking") {
            ChatEntry& entry = entryOf(Kind::Thinking);
            if (const std::string thought = TextOf(part, "thinking"); !thought.empty()) entry.text = thought;
            entry.isLive = false, ++entry.revision;
        } else if (type == "tool_use" || type == "server_tool_use") {
            const std::string id = TextOf(part, "id");
            ChatEntry* found = FindTool(id);
            ChatEntry& entry = found ? *found : entryOf(Kind::Tool);
            entry.isLive = false, entry.id = TextOf(message, "uuid"), ++entry.revision;
            entry.tool.id = id, entry.tool.name = TextOf(part, "name");
            entry.tool.input = PartOf(part, "input").is_object() ? PartOf(part, "input") : Json::object();
            entry.tool.arriving.clear();
            if (entry.tool.state == State::Writing) entry.tool.state = State::Working;
            if (!entry.tool.started && !message.contains("past_time")) entry.tool.started = Now();
            news.didSomething = true;
        }
    }
}

// ─── What comes back ────────────────────────────────────────────────────────

void Timeline::TakeResult(const Json& part, const Json& message, News& news) {
    ChatEntry* entry = FindTool(TextOf(part, "tool_use_id"));
    if (!entry) return;
    ToolUse& tool = entry->tool;
    const Json& content = PartOf(part, "content");
    tool.output = AnswerText(content);
    tool.pictures = PicturesIn(content);
    const Json& details = PartOf(message, "tool_use_result");
    tool.details = details.is_null() ? PartOf(message, "toolUseResult") : details;
    if (tool.state != State::Refused) tool.state = FlagOf(part, "is_error") ? State::Failed : State::Done;
    if (tool.state == State::Failed && (tool.output.starts_with("The user doesn't want") || tool.output.starts_with("The tool use was rejected"))) tool.state = State::Refused;
    ++entry->revision;
    news.didSomething = true;
    news.changedFiles |= tool.state == State::Done &&
                         (tool.name == "Edit" || tool.name == "Write" || tool.name == "NotebookEdit" || tool.name == "Bash" || tool.name == "PowerShell" ||
                          tool.name == "edit_file" || tool.name == "write_file" || tool.name == "run_command");
    if (tool.state == State::Done) FollowTodos(tool);
    // The file of the conversation says it too, so an agent that is called again after a restart is known by who began it.
    if (const std::string agent = TextOf(tool.details, "agentId"); !agent.empty() && IsOfAgent(tool)) m_begun.try_emplace(agent, tool.id);
    // The answer waited for this one, and its result can be the only thing that says that it ended.
    if (TextOf(tool.details, "status") == "completed") EndAgents([&](const RunningAgent& agent) { return agent.tool == tool.id && !agent.isBackground ? std::optional(End::Done) : std::nullopt; });
}

void Timeline::FollowTodos(const ToolUse& tool) {
    if (tool.name == "TodoWrite" || tool.name == "TaskCreate" || tool.name == "TaskUpdate") ++m_todoChanges;
    if (tool.name == "TodoWrite") {
        m_todos.clear();
        for (const Json& each : PartOf(tool.input, "todos")) m_todos.push_back({"", TextOf(each, "content"), StateNamed(TextOf(each, "status"))});
    } else if (tool.name == "TaskCreate") {
        std::string id = TextOf(PartOf(tool.details, "task"), "id");
        if (const size_t mark = tool.output.find('#'); id.empty() && mark != std::string::npos) id = tool.output.substr(mark + 1, tool.output.find_first_not_of("0123456789", mark + 1) - mark - 1);
        // What is done stays only until the next list begins.
        if (std::ranges::all_of(m_todos, [](const TodoStep& step) { return step.state == TodoStep::State::Done; })) m_todos.clear();
        m_todos.push_back({id, TextOf(tool.input, "subject"), TodoStep::State::Waiting});
    } else if (tool.name == "TaskUpdate") {
        const auto step = std::ranges::find(m_todos, TextOf(tool.input, "taskId"), &TodoStep::id);
        if (step == m_todos.end()) return;
        const std::string status = TextOf(tool.input, "status"), subject = TextOf(tool.input, "subject");
        if (!subject.empty()) step->text = subject;
        if (status == "deleted") m_todos.erase(step);
        else if (!status.empty()) step->state = StateNamed(status);
    }
}

bool IsOnlyForModel(std::string_view piece) {
    return piece.starts_with(kSeenStart) || piece == kGoOn || piece.starts_with(kAfterRestart) || piece.starts_with(kWorkStart) || std::ranges::any_of(kHidden, [&](std::string_view start) { return piece.starts_with(start); });
}

namespace {

/// The parts of a message of the person that people wrote or chose.
struct Written {
    std::string text;
    std::vector<Attachment> attachments;

    void Take(const std::string& piece) {
        if (IsOnlyForModel(piece)) return;
        if (piece.starts_with(kHandoffStart)) return void(attachments.push_back({Attachment::Kind::Text, "What was said before", piece, "", ""}));
        if (!piece.starts_with(kContextStart)) return void(text += (text.empty() ? "" : "\n") + piece);
        if (const auto context = ReadContext(piece)) attachments.push_back({Attachment::Kind::Text, context->first, context->second, "", ""});
    }
};

Written ReadWritten(const Json& content) {
    Written written;
    if (content.is_string()) written.Take(content.get<std::string>());
    if (content.is_array())
        for (const Json& part : content)
            if (TextOf(part, "type") == "text") written.Take(TextOf(part, "text"));
    for (std::string& data : PicturesIn(content)) written.attachments.push_back({Attachment::Kind::Picture, "Picture", "", std::move(data), "image/png"});
    return written;
}

} // namespace

ChatEntry& Timeline::AddRelayed(const std::string& whole, const std::string& id, std::string from) {
    const std::optional<CarriedOrder> order = ReadOrder(whole);
    ChatEntry& entry = Add(order ? Kind::Person : Kind::Relayed, order ? order->words : SentText(whole));
    entry.id = id, entry.from = order ? MarkOf(*order) : std::move(from);
    if (order) entry.note = order->note;
    return entry;
}

void Timeline::TakePerson(const Json& message, const Json& whole) {
    const std::string id = TextOf(message, "uuid");
    const auto isShown = [&](const ChatEntry& entry) { return (entry.kind == Kind::Person || entry.kind == Kind::Relayed) && entry.id == id; };
    if (!id.empty() && std::ranges::any_of(m_entries, isShown)) return;
    // Claude Code writes all the messages that waited as one, so what came from another window can be in one with what the person wrote.
    Json content = whole;
    if (content.is_array() && content.size() > 1) {
        bool hasRelayed = false;
        for (const Json& part : whole) {
            const std::string text = TextOf(part, "text");
            if (!IsRelayed(text)) continue;
            AddRelayed(text, id, SenderOf(Json::object(), text)), hasRelayed = true;
        }
        if (hasRelayed) content.erase(std::remove_if(content.begin(), content.end(), [](const Json& part) { return IsRelayed(TextOf(part, "text")); }), content.end());
        if (content.empty()) return;
    }
    const std::string all = AllText(content);
    const auto relay = [&](std::string from) { AddRelayed(all, id, std::move(from)); };
    if (all.starts_with(kFromBar) || all.starts_with(kFromPhone)) return relay("");
    if (std::string from = SenderOf(message, all); !from.empty()) {
        // "Task" does not say which one, and with many agents each answer would look the same.
        const ChatEntry* agent = from == "Task" ? FindTool(BegunBy(Between(all.substr(0, all.find("<result>")), "tool-use-id"))) : nullptr;
        return relay(agent && IsOfAgent(agent->tool) ? AgentNameOf(agent->tool) : std::move(from));
    }
    if (IsOfClaudeCode(message)) return;
    Written written = ReadWritten(content);
    std::string& text = written.text;
    // Only a reminder, such as that of the editor about the agents that ended with the process: the person reads it in the work.
    if (text.empty() && written.attachments.empty()) return all.starts_with("<system-reminder>") ? relay("Notice") : void();
    if (text.starts_with(kInterrupted)) return void(Add(Kind::Notice, "Interrupted"));
    if (const std::string said = Between(text, "local-command-stdout") + Between(text, "local-command-stderr"); !said.empty()) return void(Add(Kind::Local, WithoutColors(said)));
    if (text.contains("<local-command-stdout>")) return;
    if (const std::string command = Between(text, "command-name"); !command.empty()) {
        const std::string rest = Between(text, "command-args");
        text = rest.empty() ? command : command + " " + rest;
    }
    ChatEntry& entry = Add(Kind::Person, std::move(text));
    entry.id = id;
    entry.attachments = std::move(written.attachments);
}

void Timeline::TakeUser(const Json& message, bool isInner, News& news) {
    const Json& content = PartOf(PartOf(message, "message"), "content");
    bool isAnswer = false;
    if (content.is_array())
        for (const Json& part : content)
            if (TextOf(part, "type") == "tool_result") TakeResult(part, message, news), isAnswer = true;
    if (isAnswer) return;
    if (!isInner) return TakePerson(message, content);
    if (IsOfClaudeCode(message) && SenderOf(message, AllText(content)).empty()) return;
    if (ChatEntry* agent = FindTool(BegunBy(TextOf(message, "parent_tool_use_id")))) AddOrder(agent->tool, ReadWritten(content).text);
}

template <typename EndOf>
void Timeline::EndAgents(EndOf endOf) {
    std::vector<std::string> gone;
    for (RunningAgent& agent : m_agents) {
        const std::optional<End> end = endOf(agent);
        if (!end) continue;
        if (end == End::Done && !agent.isWaiting && !WaitOf(agent.task).empty()) agent.isWaiting = true, agent.waited = TaskClock();
        if (end == End::Done && agent.isWaiting) continue;
        m_ended.push_back({agent, *end, Now()});
        gone.push_back(agent.task);
    }
    std::erase_if(m_agents, [&](const RunningAgent& agent) { return std::ranges::contains(gone, agent.task); });
}

bool Timeline::HasAgentAtWork() const { return std::ranges::any_of(m_agents, [](const RunningAgent& agent) { return !agent.isWaiting && agent.canStop; }); }

std::string Timeline::WaitOf(const std::string& agent) const {
    if (const BackgroundTask* job = m_background.WorkOf(agent)) return job->about.empty() ? "Waits for its job" : "Waits for its job: " + job->about;
    const auto its = std::ranges::find_if(m_agents, [&](const RunningAgent& each) { return !agent.empty() && each.owner == agent; });
    return its == m_agents.end() ? "" : "Waits for its agent: " + its->name;
}

void Timeline::FollowWaiting() {
    // The end of one can be what another waited for.
    for (bool hasEnd = true; std::exchange(hasEnd, false);)
        for (size_t i = 0; i < m_agents.size() && !hasEnd; ++i) {
            RunningAgent& agent = m_agents[i];
            if (!agent.isWaiting) continue;
            if (std::string wait = WaitOf(agent.task); !wait.empty()) agent.doing = std::move(wait), agent.waited = TaskClock();
            if (TaskClock() - agent.waited < kWakesIn) continue;
            m_ended.push_back({agent, End::Done, Now()});
            m_agents.erase(m_agents.begin() + static_cast<std::ptrdiff_t>(i));
            hasEnd = true;
        }
}

void Timeline::TakeAgent(const Json& message, const std::string& subtype, bool isOver) {
    const std::string task = TextOf(message, "task_id"), type = TextOf(message, "task_type"), told = TextOf(message, "description");
    const auto isIt = [&](const EndedAgent& ended) { return ended.agent.task == task; };
    if (isOver) {
        const std::string said = TextOf(message, "status"), status = said.empty() ? TextOf(PartOf(message, "patch"), "status") : said;
        const End end = status == "failed" ? End::Failed : status == "stopped" || status == "killed" ? End::Stopped : status == "ended" ? End::Ended : End::Done;
        EndAgents([&](const RunningAgent& agent) { return agent.task == task ? std::optional(end) : std::nullopt; });
        for (EndedAgent& ended : m_ended)
            if (isIt(ended)) ended.end = end; // that it ended can come before how
        return;
    }
    auto agent = std::ranges::find(m_agents, task, &RunningAgent::task);
    if (subtype == "task_started" && (agent == m_agents.end() || agent->isWaiting)) {
        std::string& begun = m_begun[task];
        const std::string caller = TextOf(message, "tool_use_id");
        if (!FindTool(begun)) begun = caller;
        else if (!caller.empty() && caller != begun) m_calledAgain[caller] = begun;
        ChatEntry* entry = FindTool(begun);
        const bool isAgent = type.empty() ? entry && IsOfAgent(entry->tool) : type == "local_agent" || type == "local_workflow" || type == "in_process_teammate" || type == "remote_agent";
        if (!isAgent || FlagOf(message, "skip_transcript")) return;
        const Json input = entry ? entry->tool.input : Json::object();
        std::erase_if(m_ended, isIt);
        RunningAgent& made = agent == m_agents.end() ? m_agents.emplace_back() : (*agent = {}); // one that waited keeps its place
        made.task = task, made.tool = begun, made.started = Now(), made.moved = TaskClock(), made.owner = TextOf(message, "parent_task_id");
        made.canStop = !FlagOf(message, "cannot_stop"), made.tellsMoves = made.canStop || FlagOf(message, "tells_moves");
        made.about = TextOf(input, "description").empty() ? told : TextOf(input, "description");
        made.kind = TextOf(message, "subagent_type").empty() ? TextOf(input, "subagent_type") : TextOf(message, "subagent_type");
        // A message to it has no name in its input, only the words that Claude Code tells.
        if (entry && !IsOfAgent(entry->tool)) entry->tool.agent = !told.empty() ? told : made.kind;
        made.name = entry && IsOfAgent(entry->tool) ? AgentNameOf(entry->tool) : !told.empty() ? told : made.kind.empty() ? "Agent" : made.kind;
        if (entry) AddOrder(entry->tool, TextOf(input, "prompt")), ++entry->revision;
        agent = m_agents.begin() + (&made - m_agents.data());
    }
    if (agent == m_agents.end()) return;
    agent->moved = TaskClock();
    agent->isBackground |= FlagOf(message, "is_backgrounded") || FlagOf(PartOf(message, "patch"), "is_backgrounded");
    if (subtype != "task_progress") return;
    const std::string summary = TextOf(message, "summary");
    if (const std::string doing = !summary.empty() ? summary : told != agent->name && !told.empty() ? told : TextOf(message, "last_tool_name"); !doing.empty()) agent->doing = doing;
}

void Timeline::TakeTask(const Json& message, const std::string& subtype) {
    const std::string status = TextOf(PartOf(message, "patch"), "status");
    const bool isOver = subtype == "task_notification" || status == "completed" || status == "failed" || status == "killed";
    TakeAgent(message, subtype, isOver);
    ChatEntry* entry = FindTool(TextOf(message, "tool_use_id"));
    const std::string task = TextOf(message, "task_id");
    for (ChatEntry& each : m_entries)
        if (!entry && each.kind == Kind::Tool && !task.empty() && each.tool.task == task) entry = &each;
    if (!entry) return;
    entry->tool.task = isOver || FlagOf(message, "cannot_stop") ? "" : task;
    if (isOver && FlagOf(message, "cannot_stop") && entry->tool.state == State::Working) { // Kimi gives no result of what ends after its turn
        const std::string end = TextOf(message, "status");
        entry->tool.state = end == "failed" ? State::Failed : end == "stopped" ? State::Refused : State::Done;
    }
    if (const std::string said = TextOf(message, isOver ? "summary" : "description"); !said.empty()) entry->tool.progress = said;
    ++entry->revision;
}

void Timeline::TakeSystem(const Json& message, bool isPast) {
    const std::string subtype = TextOf(message, "subtype");
    if (subtype == "compact_boundary") {
        m_tokens[BegunBy(TextOf(message, "parent_tool_use_id"))].ForgetContext();
        const double before = std::max(NumberOf(PartOf(message, "compact_metadata"), "pre_tokens"), NumberOf(PartOf(message, "compactMetadata"), "preTokens"));
        Add(Kind::Notice, before > 0 ? std::format("The conversation was compacted. It had {:.0f}k tokens", before / 1000) : "The conversation was compacted");
    } else if (subtype == "local_command" && isPast) {
        if (const std::string said = Between(TextOf(message, "content"), "local-command-stdout"); !said.empty()) Add(Kind::Local, WithoutColors(said));
    } else if (subtype == "background_tasks_changed" && !isPast) {
        const auto isListed = [&](const RunningAgent& agent) { return std::ranges::any_of(PartOf(message, "tasks"), [&](const Json& each) { return TextOf(each, "task_id") == agent.task; }); };
        EndAgents([&](const RunningAgent& agent) { return !agent.isBackground || agent.isWaiting || isListed(agent) ? std::nullopt : std::optional(agent.isStopping ? End::Stopped : End::Done); });
    } else if (subtype.starts_with("task_") && !isPast) {
        TakeTask(message, subtype);
    }
}

Timeline::News Timeline::Take(const Json& message, bool isPast) {
    News news;
    const std::string type = TextOf(message, "type");
    const bool isInner = !TextOf(message, "parent_tool_use_id").empty();
    const size_t before = m_entries.size();
    // What another maker says again of a conversation that it opens. Without a time the entry has none.
    const bool isRepeated = message.contains("past_time");
    const auto repeated = static_cast<int64_t>(NumberOf(message, "past_time"));
    if (type == "stream_event") {
        if (!isInner) TakePiece(PartOf(message, "event"), isRepeated ? repeated : Now());
        return news;
    }
    if (isInner) SetMoved(BegunBy(TextOf(message, "parent_tool_use_id")), "");
    if (type == "assistant") {
        CountTokens(BegunBy(TextOf(message, "parent_tool_use_id")), PartOf(message, "message"));
        TakeAssistant(message, PlaceOf(message), news);
    }
    else if (type == "user") TakeUser(message, isInner, news);
    else if (type == "system") TakeSystem(message, isPast);
    if (!isPast) {
        const auto find = [&](const std::string& id) -> const ToolUse* { const ChatEntry* entry = FindTool(id); return entry ? &entry->tool : nullptr; };
        m_background.Take(message, find, TaskClock());
        FollowWaiting();
    }
    if (isRepeated)
        for (size_t i = before; i < m_entries.size(); ++i) m_entries[i].time = m_entries[i].tool.started = repeated;
    if (const int64_t time = isPast ? TimeOf(TextOf(message, "timestamp")) : 0)
        for (size_t i = before; i < m_entries.size(); ++i) m_entries[i].time = m_entries[i].tool.started = time;
    if ((type == "assistant" || type == "user") && !isInner)
        if (std::string id = TextOf(message, "uuid"); !id.empty()) m_last = std::move(id);
    return news;
}

void Timeline::EndTurn() {
    m_live.clear();
    std::erase_if(m_entries, [](const ChatEntry& entry) { return entry.isLive && entry.kind != Kind::Tool && entry.text.empty(); });
    EndAgents([&](const RunningAgent& agent) -> std::optional<End> { // the answer waited for the others, so they ended with it
        const ChatEntry* entry = FindTool(agent.tool);
        if (agent.isBackground || (entry && entry->tool.state == State::Done)) return std::nullopt;
        return entry && entry->tool.state == State::Failed ? End::Failed : End::Stopped;
    });
    Finish(m_entries, m_agents, m_background.Shown());
}

std::vector<LostAgent> Timeline::EndProcess() {
    std::vector<LostAgent> lost;
    for (const RunningAgent& agent : m_agents)
        if (agent.ComesAlong()) lost.push_back({agent.name, agent.task});
    EndAgents([](const RunningAgent&) { return std::optional(End::Stopped); });
    m_background.Clear();
    ForgetTasks(m_entries);
    EndTurn();
    return lost;
}

void Timeline::LeaveAgents() {
    m_agents.clear(), m_ended.clear(), m_background.Clear();
    ForgetTasks(m_entries);
    EndTurn();
}

void Timeline::CutFrom(size_t index) {
    if (index >= m_entries.size()) return;
    m_last = m_entries[index].before;
    m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index), m_entries.end());
    m_live.clear(), m_todos.clear();
    m_tokens[""].ForgetContext();
    std::erase_if(m_ended, [&](const EndedAgent& ended) { return !FindTool(ended.agent.tool); });
}

void Timeline::Remove(const std::string& id) {
    if (id.empty()) return;
    std::erase_if(m_entries, [&](const ChatEntry& entry) { return (entry.kind == Kind::Person || entry.kind == Kind::Relayed) && entry.id == id; });
}

void Timeline::Clear() {
    m_entries.clear(), m_todos.clear(), m_live.clear(), m_agents.clear(), m_ended.clear(), m_begun.clear(), m_calledAgain.clear();
    m_last.clear();
}

} // namespace next

#pragma once
#include "agent/background_tasks.h"
#include "agent/diff.h"
#include "agent/markdown.h"
#include "agent/tokens.h"
#include "platform/json_text.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace next {

struct ChatEntry;

/// Grows with each entry that is made, so that entries of different lists, such as the steps of agents, keep the order
/// in which they came.
inline uint64_t NextEntryNumber() {
    static uint64_t last = 0;
    return ++last;
}

/// Something that goes with a message besides its text.
struct Attachment {
    enum class Kind {
        /// A file or folder, by its path. Claude Code reads it.
        File,
        /// A picture that is sent whole.
        Picture,
        /// Text that is sent with the message, such as a selection.
        Text,
    };
    Kind kind = Kind::File;
    std::string name;
    /// The path of a file, or the text.
    std::string text;
    /// Of a picture, in base64.
    std::string data;
    std::string media;
};

/// One step of the list that the agent makes for itself.
struct TodoStep {
    enum class State { Waiting, Working, Done };
    std::string id;
    std::string text;
    State state = State::Waiting;
};

/// A tool that was used, from the first letter of its input to its answer.
struct ToolUse {
    enum class State { Writing, Working, Asking, Done, Failed, Refused };
    std::string id;
    std::string name;
    Json input = Json::object();
    /// The input while it arrives.
    std::string arriving;
    State state = State::Writing;
    std::string output;
    /// Pictures of the answer, in base64.
    std::vector<std::string> pictures;
    /// What Claude Code tells about the answer besides its text, such as the lines that changed.
    Json details;
    /// What a subagent said and did.
    std::vector<ChatEntry> steps;
    /// What a long task does now.
    std::string progress;
    /// Of a task that goes on by itself, to stop it.
    std::string task;
    /// The name of the agent that this use called, when the use that started it is not in the conversation any more.
    std::string agent;
    int64_t started = 0;
};

/// It has what an agent says and does in its steps.
bool IsOfAgent(const ToolUse& tool);
/// The name of that agent. Its face comes from it, so the list, the chips, the steps and the filter all take it from here.
std::string AgentNameOf(const ToolUse& tool);
/// One of the tools of that agent runs now, which can say nothing until it ends.
bool IsInStep(const ToolUse& tool);

/// An agent that Claude started and that works now, in front of the answer or behind it.
struct RunningAgent {
    /// To stop it.
    std::string task;
    /// The use of the tool that started it, which has what it says and does.
    std::string tool;
    std::string name;
    /// Such as "Explore".
    std::string kind;
    /// What it is for, in a few words.
    std::string about;
    /// As Claude Code tells it.
    std::string doing;
    int64_t started = 0;
    /// The agent that started it, by its task. Empty for one of the conversation itself.
    std::string owner;
    /// It ended its turn, and a command or an agent that it started still works. Claude Code wakes it after that, and tells
    /// until then that it ended.
    bool isWaiting = false;
    /// When what it waits for was last seen to work, by TaskClock.
    int64_t waited = 0;
    /// It goes on after the answer ends.
    bool isBackground = false;
    bool isStopping = false;
    /// The last sign of it, by TaskClock: something that it was told, said, used or wrote into its file.
    int64_t moved = 0;
    /// False for one of Kimi and Grok, which have no way to stop it.
    bool canStop = true;
    /// False for one of Kimi, which tells only its call and its result, so that it is silent says nothing.
    bool tellsMoves = true;
    /// The next process can resume it. One that the person stops stays stopped, also when the process ends before it did.
    bool ComesAlong() const { return canStop && !isStopping; }
};

/// How long an agent that works gave no sign, such as "no sign for 7 min". Empty before 2 minutes, while one of its tools runs or
/// it waits for something of its own, and for one that never tells what it does.
std::string StillText(const RunningAgent& agent, const ToolUse* tool);
/// So long that it may have stopped.
bool IsStillLong(const RunningAgent& agent);

/// An agent that was working when its process ended.
struct LostAgent {
    std::string name;
    /// To resume it. Empty when an editor of before did not keep it.
    std::string id;
};

/// An agent that ended since the conversation opened here, as it was then.
struct EndedAgent {
    /// Ended: it is gone, and nobody told how.
    enum class End { Done, Failed, Stopped, Ended };
    RunningAgent agent;
    End end = End::Done;
    int64_t time = 0;
};

/// The use of a tool in one line, as the extension of VS Code tells it.
struct ToolLook {
    /// "Read", "Bash", or the server of a tool that is not of Claude Code.
    std::string name;
    /// The file, the command in words, or what was searched.
    std::string what;
    /// Paler, such as the folder of the file.
    std::string note;
    /// File that a click on it opens, with ":12" for a line. Empty for none.
    std::string link;
    /// If there is nothing to see until the person asks.
    bool isClosed = true;
    /// `what` is only the first text that a tool of another kind got, which can be from a message or an answer.
    bool isGuess = false;
};

/// One line of a conversation, as it is shown.
struct ChatEntry {
    enum class Kind {
        /// What the person wrote.
        Person,
        Text,
        Thinking,
        Tool,
        /// The answer of a command such as /context, in Markdown.
        Local,
        /// Something that happened to the conversation, such as another account.
        Notice,
        Problem,
        /// Came as a message of the person, and the person did not write it: another session, an agent that reports, a
        /// notice of a task or of Claude Code. It goes to the work, and not to the chat.
        Relayed,
    };
    Kind kind = Kind::Text;
    std::string text;
    /// Who sent what is relayed, such as the name of an agent.
    std::string from;
    /// Of the message in the file of the conversation.
    std::string id;
    /// The last message before this one, where the conversation can be cut. Only for what the person wrote.
    std::string before;
    /// Seconds since 1970.
    int64_t time = 0;
    uint64_t number = NextEntryNumber();
    /// How long the thinking took.
    double seconds = 0;
    std::vector<Attachment> attachments;
    ToolUse tool;
    /// Still being written.
    bool isLive = false;
    /// Opened or closed by the person, over what it would be by itself.
    /// Part is open with only the first lines, for what is closed by itself.
    enum class Fold { Own, Open, Closed, Part };
    Fold fold = Fold::Own;
    /// Changes with what is shown.
    int revision = 0;

    /// What the screen made of it, for as long as nothing changes.
    struct Drawn {
        int revision = -1;
        std::vector<MarkBlock> blocks;
        Json input;
        ToolLook look;
        std::vector<DiffLine> diff;
        /// What a tool was asked and what it answered, in lines.
        std::vector<std::string> code;
        std::vector<std::string> output;
        /// Whole paths of the pictures that an answer names, which are shown under it.
        std::vector<std::string> pictures;
        /// Of the whole entry in a panel of this width, 0 before it was measured.
        float width = 0;
        float height = 0;
        int measured = -1;
        /// As it was when it was measured: what the person opened, the kind of view, and if it was the last one, which has the time under it.
        ChatEntry::Fold fold = Fold::Own;
        bool isEnd = false;
        int view = -1;
        /// The name over it.
        std::string speaker;
    };
    Drawn drawn;
};

/// The messages of a conversation turned into what is shown. It takes them live, from Claude Code, and from the file of an
/// older one: both have the same shape.
class Timeline {
public:
    /// What a message meant for the turn.
    struct News {
        /// Something was answered or done, so the request cannot simply be sent again.
        bool didSomething = false;
        bool changedFiles = false;
    };

    std::vector<ChatEntry>& Entries() { return m_entries; }
    const std::vector<ChatEntry>& Entries() const { return m_entries; }
    const std::vector<TodoStep>& Todos() const { return m_todos; }
    /// Counts each change that the model made to its list.
    int TodoChanges() const { return m_todoChanges; }
    /// The list of before, for a conversation whose messages do not have it any more.
    void KeepTodos(std::vector<TodoStep> todos) { m_todos = std::move(todos); }
    /// Each frame asks for this one, and so an agent that nothing wakes goes from it here: no message tells that.
    std::vector<RunningAgent>& Agents() {
        FollowWaiting();
        return m_agents;
    }
    const std::vector<RunningAgent>& Agents() const { return m_agents; }
    /// An agent works itself. One that only waits is no reason to put off a change of account: a server that it left running
    /// would put it off for ever. The same for one that cannot be stopped, whose end may never be told.
    bool HasAgentAtWork() const;
    /// In the order in which they ended. One that is called again is not here while it works.
    const std::vector<EndedAgent>& Ended() const { return m_ended; }
    /// The commands that work behind the answer, and nothing of them for a conversation that is only read.
    BackgroundTasks& Background() { return m_background; }
    const BackgroundTasks& Background() const { return m_background; }
    /// How many of both work, without the agents that only wait for something of their own.
    size_t Behind() const { return m_background.Working() + static_cast<size_t>(std::ranges::count(m_agents, false, &RunningAgent::isWaiting)); }
    /// What the conversation used, and each agent by the use of the tool that started it. "" is the conversation itself.
    const std::map<std::string, TokenCount>& Tokens() const { return m_tokens; }
    TokenUse TokensOf(const std::string& tool) const;
    /// How long the conversation of an agent is, in tokens.
    int64_t ContextOf(const std::string& tool) const;
    void CountTokens(const std::string& tool, const Json& message);
    /// The last message that belongs to the conversation, to cut it there.
    const std::string& Last() const { return m_last; }
    void SetLast(std::string id) { m_last = std::move(id); }

    ChatEntry& Add(ChatEntry::Kind kind, std::string text);
    /// Takes a message of the stream or a line of the file.
    News Take(const Json& message, bool isPast);
    /// The use of a tool, also inside of a subagent. Null when nobody told of it.
    ChatEntry* FindTool(const std::string& id);
    const ChatEntry* FindTool(const std::string& id) const { return const_cast<Timeline*>(this)->FindTool(id); }
    /// The use of the Agent tool of the agent that used this tool. Null for the conversation itself, and when nobody told.
    const ChatEntry* AgentOf(const std::string& tool) const;
    /// The use of the tool that has the steps of an agent: the one that began it, also for the one that called it again.
    const std::string& BegunBy(const std::string& id) const;
    /// The same, made now when the question about it comes before it.
    ChatEntry& ToolOf(const std::string& id, const std::string& name, const Json& input);
    /// Ends what was still open, when nobody will finish it. The agents behind the answer go on.
    void EndTurn();
    /// The same for a process that ended, and everything ends with it. Returns the agents that were working.
    std::vector<LostAgent> EndProcess();
    /// For a fork: the agents go on in the conversation from which it was copied, and are not of this one.
    void LeaveAgents();
    /// Takes away this entry and what comes after it.
    void CutFrom(size_t index);
    /// Removes a user or relayed message by its id (used when cancelling or editing a queued message).
    void Remove(const std::string& id);
    void Clear();

private:
    std::vector<ChatEntry>& PlaceOf(const Json& message);
    void TakePiece(const Json& event, int64_t now);
    void TakeAssistant(const Json& message, std::vector<ChatEntry>& place, News& news);
    void TakeUser(const Json& message, bool isInner, News& news);
    void TakeResult(const Json& part, const Json& message, News& news);
    void TakePerson(const Json& message, const Json& content);
    void TakeSystem(const Json& message, bool isPast);
    void TakeTask(const Json& message, const std::string& subtype);
    void TakeAgent(const Json& message, const std::string& subtype, bool isOver);
    /// Ends the agents for which `endOf` has an end. One that is done and has work of its own behind it waits for that.
    template <typename EndOf>
    void EndAgents(EndOf endOf);
    /// What this agent waits for, in words. Empty when nothing of its own works.
    std::string WaitOf(const std::string& agent) const;
    /// Ends those that waited, have nothing to wait for any more, and were not woken.
    void FollowWaiting();
    void FollowTodos(const ToolUse& tool);
    /// The agent that this use of a tool began, or this task is, gave a sign.
    void SetMoved(const std::string& tool, const std::string& task);

    std::vector<ChatEntry> m_entries;
    std::vector<TodoStep> m_todos;
    int m_todoChanges = 0;
    std::vector<RunningAgent> m_agents;
    std::vector<EndedAgent> m_ended;
    BackgroundTasks m_background;
    /// The use of the tool that began each agent. One that is called again goes on in the same place.
    std::map<std::string, std::string> m_begun;
    /// For the use of a tool that called an agent again, such as SendMessage, the one that began it.
    std::map<std::string, std::string> m_calledAgain;
    std::string m_last;
    std::map<std::string, TokenCount> m_tokens;
    /// The message that is being written, whose use comes at its end without its name.
    std::string m_writing;
    /// Place in m_entries of each block of the message that is being written.
    std::vector<std::pair<int, size_t>> m_live;
};

/// What a relayed message says, without the frame of a notice of a task: what the agent answered, or else its summary.
std::string ReportText(const std::string& relayed);
/// The text of the answer of a tool, which is one string or a list of parts.
std::string AnswerText(const Json& content);
/// The line between brackets in front of a message, that says what is open in the editor.
inline constexpr const char* kSeenStart = "[Open in the editor: ";
/// What the editor says for the person when a request goes on in another process. A notice stands for it on the screen.
inline constexpr const char* kGoOn =
    "Continue from where you left off. The conversation was moved to another process in the middle of your answer, so the last tool may or may not have run: "
    "look at the state before you repeat a change.";
/// The same when the editor started again in the middle of the work. An editor of before said more after this.
inline constexpr const char* kAfterRestart =
    "Continue from where you left off. The editor restarted, or ended, in the middle of your work and runs again now, so the last tool may or may not have run: "
    "look at the state before you repeat a change.";

} // namespace next

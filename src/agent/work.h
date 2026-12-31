#pragma once

#include "agent/timeline.h"

#include <cstdint>
#include <string>
#include <vector>

namespace next {

/// The work of a conversation, as the editor keeps it, so that it does not hang on the model that does it: what began it, what is
/// open, and how often it was told to go on. It says when a conversation that ended its turn may rest. docs/specs/work.md
class Work {
public:
    /// Something of the conversation that goes on without it.
    struct Running {
        std::string name;
        /// The last sign of it, by TaskClock.
        int64_t moved = 0;
        bool isAgent = false;
        /// It is a command or in the middle of one, which can say nothing until it ends, or nobody tells what it does.
        bool isInCommand = false;
    };
    /// What the editor sees by itself, for a conversation that has no turn, no question in the box and nothing in its queue.
    struct Facts {
        /// By TaskClock.
        int64_t now = 0;
        /// Seconds without a sign after which an agent stands still. A command has more.
        double still = 300;
        /// A model that often ends its turn with work left and no list. It rests as done only when it said so, with the tool or with its list.
        bool isAskedWithoutList = false;
        /// Something of it is on the Board and has no answer.
        bool waitsForPerson = false;
        /// The last text ends with a question to the person.
        bool asksInText = false;
        /// The last request ended with a problem that is no limit and no login, and can go again.
        bool hasFailed = false;
        /// When the last turn ended, by TaskClock.
        int64_t ended = 0;
        std::vector<Running> running;
    };
    enum class Step { Nothing, Ask, Repeat, GiveUp };
    /// Why it rests, for `windows` and the tests.
    enum class Rest { None, Working, Stopped, Asks, Done, Waits, Limit, GaveUp, Person };

    /// Somebody wrote to it. Another window does not take back what the person stopped, and does not begin the counts again: two
    /// conversations that answer each other would never end.
    void TakeWords(const std::string& text, bool isPerson);
    /// The conversation itself used a tool. Only one that changes something, an agent or an entry of the list begins work.
    void TakeTool(const std::string& name);
    /// The list of the model, whenever it changed.
    void TakeList(const std::vector<TodoStep>& list);
    /// What the model says with the tool `work`: entries that are open, and those that are done, by their words. Gives the ones that are not in the list.
    std::vector<std::string> TakeEntries(const std::vector<std::string>& open, const std::vector<std::string>& done);
    /// It says that all is done. Gives what is open, and only when that is empty it counts.
    std::string SayDone();
    /// It asked the person on the Board.
    void SayAsked() { m_mayGoOnMeanwhile = true; }
    /// Something of its own runs that the editor does not see, since `now` by TaskClock. It has the patience of a command.
    void SayOwn(const std::string& name, int64_t now) { m_own = {name, now, true, true}; }
    /// That, with an empty name for nothing.
    const Running& Own() const { return m_own; }
    /// An agent handed back in the middle of a turn. It is open until the conversation does something after it, or was told once.
    void TakeReport(const std::string& agent, const std::string& text);
    /// The person stopped it or lets it rest: nothing goes on until the person writes.
    void StopHere() { m_isStopped = true, m_hasBegun = m_waitsForAdvice = false, m_limitUntil = m_stuckSince = 0, m_rest = Rest::Stopped; }
    /// The person closed the window. One that stood still before is still for the person to see.
    void LeaveHere() { if (m_rest != Rest::GaveUp) StopHere(); }
    /// The limit of its model ended the request. It goes on at `until`, in seconds since 1970, at most twice.
    void TakeLimit(int64_t until);
    /// True once, when that time is over.
    bool HasLimitEnded(int64_t time);
    /// Something was sent, such as with another account, so there is no limit to wait for.
    void LeaveLimit();

    Step Next(const Facts& facts);
    /// The message for the step Ask. What it names counts as told.
    std::string Text(const Facts& facts);
    /// After the step GiveUp, at `time` in seconds since 1970. It stands still until the person writes, it moves, or it may rest.
    void StandStill(const Facts& facts, int64_t time);
    /// A larger model is asked at most once for the same words of the person.
    bool MayAskLarger() const { return !m_wasAdvised; }
    void WaitForAdvice() { m_wasAdvised = m_waitsForAdvice = true; }
    /// What the larger model said, empty when it did not answer. True when the conversation gets it, and has three messages more.
    bool TakeAdvice(const std::string& act, bool needsPerson);
    bool IsStuck() const { return m_rest == Rest::GaveUp && m_stuckSince && !m_waitsForAdvice; }
    int64_t StuckSince() const { return m_stuckSince; }
    /// What is open, or what only the person can do.
    const std::string& Needs() const { return m_needs; }
    /// In a few words, for the notice in the conversation.
    std::string Why(const Facts& facts) const;

    const std::vector<TodoStep>& List() const { return m_list; }
    Rest State() const { return m_rest; }
    int64_t LimitUntil() const { return m_limitUntil; }

    Json Saved() const;
    /// For `windows` and the tests: why it rests, what is open and how often it was told.
    Json Told() const;
    void Restore(const Json& saved);

private:
    size_t CountOpen() const;
    /// The entries of the list that are open, at most `most` of them.
    std::string Named(size_t most) const;

    std::string m_words;
    /// Of the model, and those that it gave with the tool, whose ids begin with "work:".
    std::vector<TodoStep> m_list;
    struct Report {
        std::string agent;
        std::string line;
    };
    std::vector<Report> m_reports;
    /// Something was changed, given to an agent or written into the list since the work was done the last time.
    bool m_hasBegun = false;
    bool m_isStopped = false;
    /// The model said that all is done, and changed nothing after that.
    bool m_saidDone = false;
    /// It asked the person and did nothing since then, so it is told once to do what does not need the answer.
    bool m_mayGoOnMeanwhile = false;
    /// Not saved: a restart of the editor may have ended it.
    Running m_own;
    int m_entries = 0;
    /// All that it was told since the person wrote, and those since it last used a tool.
    int m_told = 0;
    int m_inARow = 0;
    /// Those since the last entry was closed.
    int m_withoutLess = 0;
    bool m_wasAdvised = false;
    /// Not saved: the question ends with the window.
    bool m_waitsForAdvice = false;
    /// Since when nothing moves, 0 when it does.
    int64_t m_stuckSince = 0;
    std::string m_needs;
    int64_t m_lastTold = 0;
    int64_t m_limitUntil = 0;
    int m_limits = 0;
    Rest m_rest = Rest::None;
};

/// Begins what the editor says to a conversation that ended with work left. A notice stands for it on the screen.
inline constexpr const char* kWorkStart = "[From the editor NextEditor, not from the person, and no yes of theirs]";

/// The tool with which a model says what is open and why it rests.
inline constexpr const char* kWorkTool = "mcp__nexteditor__work";

/// If this use of a tool changes something, so that a plain question and its answer are no work.
bool BeginsWork(const std::string& tool);

} // namespace next

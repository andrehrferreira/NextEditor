#pragma once
#include "agent/claude_link.h"
#include "nexthost/assistant/orders.h"
#include <atomic>
#include <deque>

namespace next {

/// Id of this host, for the programs that a part starts.
std::string IdOf(const HostBase& host);
/// A text of others in one line of at most so many bytes, so that it never looks like a line of the program.
std::string InOneLine(const std::string& text, size_t most);

/// The talk between the person and the assistant: a Claude Code that has only the tools of its role in the host. It costs tokens only when
/// the person says something. See docs/specs/assistant.md.
class Talk {
public:
    struct Line {
        /// "you" or "assistant".
        std::string who;
        std::string text;
    };

    ~Talk() { End(); }
    /// Goes with the next request. While an answer is made, sentences wait and go together.
    void Say(std::string text);
    /// The same for what the voice heard. `confidence` says how sure its program is of the words.
    void Hear(std::string text, double confidence);
    /// Ends the answer that is being made. False when there is none.
    bool Stop();
    /// `tellNow` gives the lines of the program for a request: the windows, and what became of the orders.
    void Update(HostBase& host, const std::function<std::string()>& tellNow);
    /// The program ends, and what was said is forgotten by it. The lines on the bar stay.
    void End();
    /// Nothing waits and nothing runs, because the person turned the assistant off.
    void Close();

    bool IsAnswering() const { return m_isAnswering; }
    /// A sentence that the assistant got in this talk, null for any other number.
    const Sentence* Find(long long number) const;
    /// True once after an answer or a problem.
    bool TakeNews() { return std::exchange(m_hasNews, false); }
    /// Something that the program says by itself, without a request.
    void AddLine(std::string who, std::string text);
    const std::deque<Line>& Lines() const { return m_lines; }
    const std::string& LastAnswer() const { return m_lastAnswer; }
    /// Why the last sentence got no answer.
    std::string problem;
    /// Without a word of the talk.
    Json Describe() const;

private:
    void Add(Sentence sentence);
    void Read(HostBase& host);
    void TakeMessage(HostBase& host, const Json& message);
    void Finish(const std::string& answer, const std::string& wrong);
    void Start(HostBase& host);
    void Send(HostBase& host, const std::string& now);
    /// The person chose another model or account since it started, or no window knows its account any more.
    bool IsOutdated(HostBase& host) const;
    void SetAnswering(HostBase* host, bool isAnswering);

    ClaudeLink m_link;
    bool m_isOpen = false;
    bool m_isAnswering = false;
    bool m_isStopped = false;
    bool m_hasNews = false;
    /// Wakes the host while an answer comes, because the pipe of a program does not.
    std::shared_ptr<std::atomic<bool>> m_wakes;

    /// Those that this talk got, and those that wait for the next request.
    std::vector<Sentence> m_sentences, m_waiting;
    long long m_lastNumber = 0;
    std::deque<Line> m_lines;
    std::string m_text, m_lastAnswer;

    /// The settings that it started with.
    std::string m_model, m_wantedAccount;
    std::string m_account;
    int m_answers = 0;
    /// When it last said a line, and when somebody last said a word, by SteadySeconds.
    double m_heardAt = 0, m_usedAt = 0;
    /// Of all the talks since the host began.
    int64_t m_input = 0, m_cache = 0, m_output = 0;
};

/// What the person asked the assistant to remember, a line for each, in a file that a new talk reads.
class TalkNotes {
public:
    static std::string All(const HostBase& host);
    /// Both throw with what to do.
    static void Add(const HostBase& host, const std::string& text);
    static void Forget(const HostBase& host, const std::string& text);
};

} // namespace next

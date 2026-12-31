#pragma once
#include "agent/claude_link.h"
#include "agent/steps.h"
#include "agent/timeline.h"
#include "platform/later.h"
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace next {

class App;
class Conversation;
struct Account;

/// What the supervisor said, or why there is no answer.
struct Verdict {
    /// Advice is for one that is stuck, and opens nothing.
    enum class Kind { Go, Again, Person, Limit, Failed, Advice };
    Kind kind = Kind::Failed;
    std::string cause;
    /// One line for each fault, ready for a model: where, what, and what to do.
    std::vector<std::string> faults;
    /// No title is none.
    StepLesson lesson;
    /// For Advice: what to do next, and if only the person can do it.
    std::string act;
    bool needsPerson = false;
    /// For Limit and Failed, for people.
    std::string why;
    int64_t until = 0;
    int64_t in = 0, out = 0;
    double cost = 0;
};
/// Reads the field structured_output of the message at the end. Whatever has another form is Failed, and never Go.
Verdict VerdictFrom(const Json& answer);

/// What goes to the supervisor, made on another thread.
struct Handed {
    /// For the worker, when a free check says no. Nothing was spent.
    std::string problem;
    std::vector<HandedFile> files;
    std::vector<Attachment> pictures;
    std::string directive;
    std::string directiveHash;
    std::string results;
    /// The files with their sizes, and which of them are not in the message.
    std::string list;
    /// The step went so well before that no larger model looks at this piece.
    bool isEarned = false;
};

/// One question to a larger model: a process of its own without tools, server, hook or history. It ends with this object.
class SupervisorWork {
public:
    /// `start` has the program, the folder of the account and the model, and it is a check when it has no role. `content` is the message.
    SupervisorWork(ClaudeStart start, std::string account, Json content);
    ~SupervisorWork();
    /// True when it ended and Result() says how. Call once per frame.
    bool Update(App& app, double now);
    const Verdict& Result() const { return m_verdict; }
    bool HasStarted() const { return m_hasStarted; }
private:
    void Take(App& app, const Json& message);
    void End(Verdict verdict);
    ClaudeLink m_claude;
    std::string m_account;
    Verdict m_verdict;
    double m_giveUp = 0;
    bool m_hasStarted = false, m_isLimited = false, m_hasEnded = false;
};

/// Checks each step of a smaller model with a larger one, and keeps the next step shut until it is good.
/// "Not reached" is never "passed", and only the supervisor or a click of the person opens a step.
class Supervisor {
public:
    Steps steps;

    /// Once per frame, after the conversations.
    void Update(App& app);
    /// Off, only advise, or on, by the setting.
    enum class Level { Off, Advise, On };
    static Level LevelNow();
    /// The tool and the lock are for this conversation: Claude Code with a model of another company, Kimi, Grok, or a helper, in a
    /// trusted folder with a list of steps.
    bool Applies(const App& app, const Conversation& chat) const;
    /// A step of this conversation is checked, waits for the check or the person, or a larger model does it, so it rests with a reason.
    bool HoldsUp(const App& app, const Conversation& chat) const;
    /// The tools besides commands that the hook has to see, for its matcher.
    std::vector<std::string> LockedTools() const;
    /// Why the use of a tool is refused, empty when it is not.
    std::string WhatShuts(const App& app, const Conversation& chat, const std::string& tool, const Json& input, const std::string& folder);

    /// Begins a check. Gives its ticket. Throws std::runtime_error with what the model has to do instead.
    int HandIn(App& app, Conversation& chat, const Json& parameters);
    /// The answer for the model, null while it is checked. It is given once.
    std::optional<std::string> TakeAnswer(int ticket);
    /// The tool does not wait any more: the answer goes to the conversation as a message.
    void SendLater(int ticket);

    /// Asks a larger model once what a conversation does next that ended with work left. The conversation gets it by TakeAdvice.
    /// False when none may be asked: this conversation has a large model, no account has room, or the checks of today are over.
    bool AdviseWork(App& app, const Conversation& chat);

    /// The id of what the Board asks about this step.
    static std::string QuestionOf(const std::string& work, const std::string& step);
    /// What the person says on the Board or on the page Steps. Only this and a "go" open a step. False when it could not be written.
    bool PersonSays(App& app, const std::string& work, const std::string& step, bool isYes, const std::string& words);

private:
    struct Ticket {
        std::string work, step;
        /// Who handed it in: a session, because a tab can close.
        std::string caller;
        /// Its model, for the numbers.
        std::string model;
        bool isOfHelper = false, isLate = false;
        std::string note;
        Later<Handed> preparing;
        Handed handed;
        std::unique_ptr<SupervisorWork> asking;
        int failures = 0;
        double since = 0, next = 0;
        /// What was said and is not in the record yet, because another window held the file.
        std::optional<Verdict> verdict;
        /// The tab that OpenHelper made for it.
        std::string helper;
        bool isWaiting = false, isDone = false;
        /// Stays a while, because two agents can ask with the same ticket.
        std::optional<std::string> answer;
        double answered = 0;
    };
    struct Stuck {
        std::string chat, model;
        std::unique_ptr<SupervisorWork> asking;
        double since = 0;
    };
    void Advance(App& app, Ticket& ticket, double now);
    void Ask(App& app, Ticket& ticket, double now);
    void Wait(Ticket& ticket, int64_t until, double now);
    /// False when the record could not be changed: it is tried again.
    bool Decide(App& app, Ticket& ticket, const Verdict& verdict, double now);
    void Count(const Ticket& ticket, const Verdict& verdict, const std::string& name, double now) const;
    static void Answer(App& app, Ticket& ticket, std::string text);
    static void Tell(App& app, const std::string& chat, const std::string& text);
    void GiveToLarger(App& app, Ticket& ticket, const StepRecord& record) const;
    void AskList(App& app, const Conversation& chat);
    /// Puts each question on the Board that waits for the person and is not there.
    void AskPerson(App& app);
    void TakeAnswersOfPerson(App& app);
    void WatchHelpers(App& app, double now);
    /// A smaller model that repeats a command that fails, or that works at a step for much too long, gets one question to a larger model.
    void WatchStuck(App& app, double now);
    void LookAtWorker(App& app, const Conversation& chat, double passed, double now);
    void TakeAdvice(App& app, const std::string& work, const std::string& step, double now);
    void WatchAdvising(App& app, double now);
    /// Begins the question. False when it did not start, and then it is no check.
    bool AskAdvice(const App& app, const Conversation& chat, const Account& account, const std::string& text, double now, Stuck& stuck);
    void CountAdvice(const Stuck& stuck, const std::string& step, double now) const;
    /// Seconds, from the pieces of work that have it already.
    double UsualTime(const std::string& work, const std::string& step) const;
    ClaudeStart StartWith(const App& app, const Account& account) const;
    void ShowLines(App& app);
    /// The Claude account that pays, null when none has room; `until` says when one has.
    static Account* AccountFor(App& app, int64_t& until);
    std::map<int, Ticket> m_tickets;
    int m_last = 0;
    double m_next = 0;
    /// Since when a helper does nothing, by its step.
    std::map<std::string, double> m_rests;
    /// By work and step.
    std::map<std::pair<std::string, std::string>, Stuck> m_stuck;
    /// Those of AdviseWork.
    std::vector<Stuck> m_advising;
    /// Seconds of work that are not in the record yet, and when to try again after there was no room for a question.
    std::map<std::pair<std::string, std::string>, double> m_worked, m_askAgain;
    double m_looked = 0, m_learns = 0;
    /// Who handed something in before the person accepted the list.
    std::string m_askedList;
    std::set<std::string> m_noticed;
};

} // namespace next

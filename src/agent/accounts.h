#pragma once
#include "agent/claude_link.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Part of what an account may use, as Claude Code tells it.
struct AccountLimit {
    /// Name of Claude Code, such as "five_hour".
    std::string kind;
    /// From 0 to 1.
    double used = 0;
    /// Seconds since 1970 when it starts again, 0 when nobody said.
    int64_t returns = 0;
};

/// The person lets the editor use the whole week of an account.
inline constexpr int kNoCeiling = 100;
/// It counts a week, of all models or of one.
bool IsOfWeek(const AccountLimit& limit);
/// Until when a ceiling holds these back: the end of each week of which `ceiling` percent are used, for a request with this model. Without a
/// model the weeks of all models count. 0 when it holds nothing back.
int64_t CeilingUntil(const std::vector<AccountLimit>& limits, int ceiling, std::string_view model, int64_t now);
/// After how many seconds the use of an account with this ceiling is read again while something works with it: the sooner the nearer it is.
int64_t PaceAtCeiling(const std::vector<AccountLimit>& limits, int ceiling);
/// "the 60% that you allow for a week".
std::string CeilingText(int ceiling);

/// A login of Claude Code: a folder that belongs to that program, and what the program says about it. Of what is
/// inside the editor reads only the conversations, the notes about a project, and the one setting that says where those are.
struct Account {
    enum class State { Unknown, In, Out, Failed };

    /// Folder for CLAUDE_CONFIG_DIR. Empty is the one that Claude Code uses by itself.
    std::filesystem::path folder;
    std::string name;
    /// Empty for a login of Claude, or kOpenRouterAccount or kRouterAccount. Such an account has no login and no limits, and nothing changes to it or away
    /// from it by itself.
    std::string service;
    /// The model of a service that a new conversation begins with.
    std::string model;
    /// Offered when a limit ends.
    bool isOn = true;
    /// The person made it here and never logged in with it.
    bool isNew = false;
    /// Another window took it out of the list, and it is here only until nothing uses it.
    bool isTakenOut = false;
    /// When a login or a logout of the editor last ended, in seconds since 1970, so that the other windows ask who it is.
    int64_t loginEnded = 0;

    State state = State::Unknown;
    /// Who it is and with which plan, or what went wrong.
    std::string detail;
    /// The subscription, such as "team" or "max". Empty while nobody said.
    std::string plan;
    std::vector<AccountLimit> limits;
    /// When the limits were read, in seconds since 1970. 0 is never.
    int64_t limitsRead = 0;
    /// When they were last asked for, also when no answer came.
    int64_t limitsAsked = 0;
    /// Claude Code refused a message for a limit, and that limit did not return yet.
    bool isSpent = false;
    /// When it returns, 0 while nobody said.
    int64_t spentUntil = 0;
    /// Claude Code refused a message because this login is not good any more, whatever its status says.
    bool isLoginLost = false;
    /// Up to how many percent of the week the editor may use it, as AccountCeilings has it, and since when that holds it back.
    int ceiling = kNoCeiling;
    int64_t ceilingSince = 0;
    /// When all limits were last told together, by this window or another one. An answer tells only one of them.
    int64_t usageRead = 0;
    /// Questions for the limits that had no answer since the last one that had.
    int lostAsks = 0;

    ChildProcess status;
    ChildProcess login;
    ClaudeLink usage;
    bool isAskingStatus = false;
    bool isAskingUsage = false;
    /// The login waits for the person, in a window of its own and in their browser.
    bool isLoggingIn = false;
    bool isLoggingOut = false;

    /// Name of it in the file of the editor.
    std::string Id() const;
    bool IsBusy() const { return isAskingStatus || isAskingUsage; }
    /// The fullest limit that did not return yet, null when none was told.
    const AccountLimit* Fullest(int64_t now) const;
    /// When the limits that ended return, 0 when none did.
    int64_t LimitUntil(int64_t now) const;
    /// When the week that it counts now ends, the first of them when it has several, and 0 when none tells it or all are over.
    int64_t WeekEnds(int64_t now) const;
    /// When it can be used again, 0 when it can now. It cannot at the end of a limit, and not at the ceiling of the person.
    int64_t FullUntil(int64_t now) const;
    /// The part of what the editor may use that is used, from 0 on, so that a ceiling of 60% is full at 60%.
    double Fill(int64_t now) const;
};
/// Why a request with this model does not go to the account, for what does not go on by itself in the next week. Empty when its ceiling holds nothing back.
std::string HeldText(const Account& account, std::string_view model);

/// The accounts of the person, in the order that they chose. One is in use in this window, which is the one of its project. The
/// person changes it, or lets the editor do that when a limit ends.
class Accounts {
public:
    /// `home` is the folder of the person, where the accounts are looked for. In a check it is another one, or none.
    void Open(const std::filesystem::path& home, bool isOwnHome, const Json& saved);
    /// The list and its switch, which are the same for every project. The one in use belongs to the project.
    Json Saved() const;
    /// Takes the list and its switch as another window saved them. The accounts that stay are the same objects. One that is not in it
    /// any more stays until Drop, and one that is used here keeps its model.
    void Follow(const Json& saved, const std::function<bool(const Account&)>& isUsed);
    /// Lets go of those that another window took out and that nothing uses.
    void Drop(const std::function<bool(const Account&)>& isUsed);
    /// Reads what the processes said. `program` is Claude Code.
    void Update(const std::filesystem::path& program);
    bool IsBusy() const;

    const std::vector<std::unique_ptr<Account>>& All() const { return m_all; }
    Account& InUse() { return *m_all[m_inUse]; }
    const Account& InUse() const { return *m_all[m_inUse]; }
    /// The login of Claude in use, or the last one that was before a service. Null when the list has none.
    const Account* OfClaude() const;
    Account* Find(const std::string& id) const;
    /// Changes each time that the person uses another one.
    void Use(const Account& account);
    /// Folder with what Claude Code keeps of this account, empty in a check without one.
    std::filesystem::path FolderOf(const Account& account) const;
    /// The file where Claude Code has the MCP servers of this account, which for its own folder is beside it. Empty in a check without one.
    std::filesystem::path ConfigOf(const Account& account) const;

    /// Folders that look like accounts and are not in the list.
    std::vector<std::filesystem::path> Offers() const;
    void Add(const std::filesystem::path& folder, std::string name);
    /// Makes the folder of another account. Returns what went wrong.
    std::string AddNew(const std::string& name);
    /// The account of a service, which is made the first time. Null when there is no place for its folder.
    Account* OfService(const std::string& service, const std::string& name);
    /// Takes it out of the list. Its folder stays as it is.
    void Forget(const Account& account);
    void Move(size_t from, size_t to);

    void AskStatus(Account& account);
    void AskUsage(Account& account);
    /// The same when what is known is some minutes old. It starts a program, so not after each answer.
    void Freshen(Account& account);
    /// The same while something works with it: with a ceiling it is asked the more often the nearer that is.
    void FreshenAtWork(Account& account);
    /// Opens the login or the logout of Claude Code. One that still waits ends first, so this opens its page again too.
    void Login(Account& account, bool isLogin);
    /// Ends a login that waits. A new account leaves the list, and any other stays as it was.
    void CancelLogin(Account& account);
    /// What an answer told about the limits of its account.
    void TakeLimit(Account& account, const Json& info);
    /// The same for the answer to get_usage.
    static void TakeUsage(Account& account, const Json& usage);

    /// Claude Code did not answer a message because a limit of this account ended.
    void TakeRefusal(Account& account);
    /// The editor itself did not send a message, because the account reached the ceiling of the person.
    void TakeCeiling() { ++m_refusals; }
    /// Claude Code did not answer a message because the login of this account is not good any more.
    void TakeLostLogin(Account& account);
    /// How many times one of the three happened since the editor started.
    int Refusals() const { return m_refusals; }

    /// The others that are on and are not full, in order.
    std::vector<Account*> WithRoom(const Account& other) const;
    struct Choice {
        /// Null when there is none.
        const Account* account = nullptr;
        /// When its week ends, if that is why it was chosen, and 0 when it has the most room of those that are as good.
        int64_t resetsFirst = 0;
    };
    /// Which one goes on after this one, of the others that are on, logged in and have room: the one whose week ends on the soonest day, because
    /// what is left of a week is lost then. Of the same day the one with the most room. A week that tells no end comes after those,
    /// and an account that did not tell its limits is the last.
    Choice NextAfter(const Account& other) const;
    /// When the first of all can be used again, 0 when one can now.
    int64_t FirstReturn() const;

    /// The person wants the conversations to go on with another account by themselves when a limit ends or a login is lost.
    bool isAutomatic = false;

private:
    /// What the file says of this account.
    static void Take(Account& account, const Json& saved);
    /// What was known of its limits and its login is of before.
    void AskAfterLogin(Account& account);
    /// Folder of an account as the list has it.
    std::filesystem::path InList(const std::filesystem::path& folder) const;
    void ReadStatus(Account& account);

    std::filesystem::path m_home;
    bool m_isOwnHome = false;
    std::filesystem::path m_program;
    std::vector<std::unique_ptr<Account>> m_all;
    size_t m_inUse = 0;
    /// The login of Claude that was in use before the one of now.
    std::string m_lastOfClaude;
    int m_refusals = 0;
};

/// Seconds since 1970.
int64_t Now();
/// "15:45", or "Fri 15:45" when it is not today.
std::string ClockText(int64_t time);
/// "2026-12-26T22:33:13.079Z" as seconds since 1970, 0 when it is something else.
int64_t TimeOf(const std::string& text);
/// "now", "12m", "3h", "5d" since then.
std::string AgoText(int64_t time);
/// Name of a limit for people, such as "Session" or "Week".
std::string LimitName(const std::string& kind);
/// What the status bar says of an account, such as "work · Team · 55%": the name, the plan, and the fullest limit or when
/// it can be used again.
std::string StatusText(const Account& account);

} // namespace next

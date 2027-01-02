#pragma once
#include "agent/accounts.h"
#include "agent/agy_link.h"
#include "agent/agent_link.h"
#include "agent/provider_accounts.h"
#include "platform/process.h"
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace next {

class App;
class Assistant;

/// The accounts of the person: who they are, how much of their limits is used, and the login of Claude Code itself.
class AccountsPage {
public:
    /// Asks what is not known yet about them. Called when the page opens.
    void Open(Assistant& assistant);
    void Draw(App& app, Assistant& assistant);
    /// What the cards of the other providers say of their logins, for the checks.
    std::string State() const { return m_loginState; }

private:
    /// A card of the grid.
    struct Card {
        /// Name of its window, by which its height is kept too.
        std::string key;
        bool isUsed = false;
        std::function<void()> draw;
    };
    /// Up to three in a row, and fewer where they would be too narrow.
    void DrawGrid(App& app, const std::vector<Card>& cards);
    void StartFoot(float width);
    void DrawTop(Assistant& assistant);
    void DrawSwitch(Assistant& assistant);
    void DrawEnd(Assistant& assistant);
    void DrawOne(App& app, Assistant& assistant, size_t index);
    void DrawName(Assistant& assistant, Account& account);
    /// How much of the week the editor may use of this account, below its limits. `key` is that of AccountCeilings.
    void DrawCeiling(App& app, const std::string& key, const std::string& name, const std::vector<AccountLimit>& limits, int64_t read);
    bool DrawButtons(App& app, Assistant& assistant, Account& account);
    void DrawMenu(App& app, Assistant& assistant, Account& account, size_t index);
    void DrawOffers(App& app, Assistant& assistant);
    void DrawNew(Assistant& assistant);
    bool DrawAntigravity(Assistant& assistant, const ProviderAccount& account);
    void DrawOtherProviders(App& app, Assistant& assistant);
    void DrawProvider(App& app, Assistant& assistant, const ProviderSpec& spec, const ProviderAccount& account, bool isOpening, Json& logins);
    /// Kimi or Grok without its program. Returns if the programs have to be looked for again.
    bool DrawMissing(App& app, Assistant& assistant, const ProviderSpec& spec);
    /// Asks all of them once more.
    void ReadAgain(Assistant& assistant);
    void AskAntigravity(Assistant& assistant, const std::string& onlyId = {}, bool onlyOne = false);
    void StartNextAgyUsage(Assistant& assistant);
    void UpdateAntigravity(Assistant& assistant);

    /// Account whose name is being written, or whose login is about to end.
    std::string m_renamed;
    std::string m_name;
    bool m_isRenaming = false;
    bool m_wantsName = false;
    std::string m_leaving;
    bool m_isLeaving = false;
    /// The account that is being added: its name, its provider, and why it could not be.
    std::string m_new;
    std::string m_newOf = "claude";
    std::string m_problem;
    /// The account whose part of the week is being written and the text, and the one where that failed and why.
    std::string m_ceilingOf, m_ceiling, m_ceilingFailed, m_ceilingProblem;
    /// How high each card has to be, by its key, and the one that is being drawn.
    std::map<std::string, float, std::less<>> m_heights;
    float m_needed = 0;

    struct AgyUsageQuery {
        ChildProcess process;
        std::string buffer;
        std::string accountId;
        bool isAsking = false;
    };
    AgyUsageQuery m_agyUsage;
    std::vector<std::string> m_agyUsageQueue;
    std::optional<std::string> m_agySavedBeforeRefresh;
    ChildProcess m_providerLogin;
    std::string m_providerLoginAccountId;
    bool m_providerLoginIsLogin = true;
    bool m_providerLoginRunning = false;
    /// The installation of a provider, by its id, and how it ended.
    struct Installation {
        ChildProcess process;
        bool isRunning = false;
        std::string problem;
    };
    std::map<std::string, Installation, std::less<>> m_installs;
    std::string m_loginState = "{}";
    /// The last frame in which the page was there.
    int m_seen = -2;
};

/// The switch that lets the conversations go on with another account by themselves, with what the person should know first.
/// Returns if it was changed now.
bool DrawAutomatic(Assistant& assistant, const char* label);
/// The buttons of a login that waits: to open its page again, and to end it. Returns if it ended now, and then the account
/// can be gone.
bool DrawWaitingLogin(Assistant& assistant, Account& account);
/// "full until Tue 14:00", or "at your 60% until Tue 14:00" when only the part of the week that the person allows is used. Empty with room.
std::string FullText(const Account& account);
/// The only place that changes how much of a week the editor may use, for a press of the person: while an agent has the mouse and the keys of the
/// window it changes nothing. Returns what went wrong.
std::string SetCeiling(App& app, const std::string& key, int percent, const std::vector<AccountLimit>& limits, int64_t read);
/// The button "Raise to 70%" of an account that reached its ceiling, with the line going on after it. Nothing when the whole week is used.
void DrawRaise(App& app, const std::string& key, const std::vector<AccountLimit>& limits, int64_t read);
/// Who it is, or what it needs.
std::string AccountStateText(const Account& account);

} // namespace next

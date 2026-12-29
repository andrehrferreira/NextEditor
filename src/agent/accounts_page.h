#pragma once
#include "agent/accounts.h"
#include "agent/agy_link.h"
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

private:
    void DrawOne(App& app, Assistant& assistant, size_t index);
    void DrawName(Assistant& assistant, Account& account);
    void DrawButtons(App& app, Assistant& assistant, Account& account, size_t index);
    void DrawOffers(App& app, Assistant& assistant);
    void DrawNew(App& app, Assistant& assistant);
    void DrawAntigravity(App& app, Assistant& assistant);
    void DrawOtherProviders(App& app, Assistant& assistant);
    void UpdateAntigravity(Assistant& assistant);

    /// Account whose name is being written, or whose login is about to end.
    std::string m_renamed;
    std::string m_name;
    bool m_isRenaming = false;
    bool m_wantsName = false;
    std::string m_leaving;
    bool m_isLeaving = false;
    std::string m_new;
    std::string m_problem;

    ChildProcess m_agyUsage;
    ChildProcess m_agyLogin;
    ChildProcess m_providerLogin;
    std::map<std::string, std::string, std::less<>> m_providerNew;
    std::map<std::string, std::string, std::less<>> m_providerProblem;
    std::string m_agyUsageBuffer;
    bool m_agyAskingUsage = false;
};

/// How much of a limit is used, as a line that fills, with when it starts again.
void DrawLimit(const AccountLimit& limit, float width);
/// The switch that lets the conversations go on with another account by themselves, with what the person should know first.
/// Returns if it was changed now.
bool DrawAutomatic(Assistant& assistant, const char* label);
/// The buttons of a login that waits: to open its page again, and to end it. Returns if it ended now, and then the account
/// can be gone.
bool DrawWaitingLogin(Assistant& assistant, Account& account);
/// Who it is, or what it needs.
std::string AccountStateText(const Account& account);

} // namespace next

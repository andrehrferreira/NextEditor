#include "agent/account_change.h"
#include "agent/assistant.h"
#include "app/app.h"
#include "platform/host.h"
#include <algorithm>
#include <imgui.h>

namespace next {
namespace {

/// An account that does not say in this time how much room it has comes after those that did.
constexpr double kLooksFor = 30;

} // namespace

void AccountChange::Update(App& app, Assistant& assistant) {
    Accounts& accounts = assistant.shared.accounts;
    // One that leaves already goes on with the account in use when its answer ends, without a choice here.
    const auto isStopped = [](const auto& tab) { return tab->IsBlocked() && !tab->WillLeave(); };
    for (const auto& tab : assistant.Tabs()) { // the person logged in again. A login that does not hold is lost once more, and then it stops
        const Account& account = tab->GoesOnWith();
        if (isStopped(tab) && tab->IsLoggedOut() && account.state == Account::State::In && !account.isLoginLost && !account.isLoggingIn) tab->Continue(app);
    }
    const auto waiting = std::ranges::find_if(assistant.Tabs(), [&](const auto& tab) { return isStopped(tab) && tab->CanContinue(); });
    // Claude Code tells of one more agent that ended at the limit, and the choice comes after that.
    if (accounts.isAutomatic && waiting == assistant.Tabs().end() && std::ranges::any_of(assistant.Tabs(), isStopped)) return;
    if (!accounts.isAutomatic || waiting == assistant.Tabs().end()) {
        m_lookUntil = 0;
        m_answered = accounts.isAutomatic ? accounts.Refusals() : 0; // turned on over a refusal, it still deals with that one
        return;
    }
    if (m_answered == accounts.Refusals()) return; // no account had room, so the person decides
    app.host.Wake();
    const double now = ImGui::GetTime();
    const Account& spent = (*waiting)->GoesOnWith();
    const auto isAsked = [&](const auto& account) { return account->isOn && account.get() != &spent; };
    if (!IsLooking()) {
        m_lookUntil = now + kLooksFor;
        for (const auto& account : accounts.All())
            if (isAsked(account)) accounts.AskStatus(*account), accounts.AskUsage(*account);
    }
    if (now < m_lookUntil && std::ranges::any_of(accounts.All(), [&](const auto& account) { return isAsked(account) && account->IsBusy(); })) return;
    m_lookUntil = 0;
    m_answered = accounts.Refusals();
    const std::string why = spent.name + ((*waiting)->IsLoggedOut() ? " is logged out" : " reached " + ((*waiting)->IsAtCeiling() ? CeilingText(spent.ceiling) : "its limit"));
    if (const Accounts::Choice next = accounts.NextAfter(spent); next.account) {
        const std::string clock = ClockText(next.resetsFirst); // of today it has no day
        const std::string reason = next.resetsFirst ? ", whose week resets first (" + (clock.contains(' ') ? clock : "today at " + clock) + ")" : "";
        return assistant.UseAccount(app, *next.account, false, why + ", so this goes on with " + next.account->name + reason);
    }
    app.Log(LogLevel::Warning, "Agent", why + ", and no other account of the list can go on");
}

} // namespace next

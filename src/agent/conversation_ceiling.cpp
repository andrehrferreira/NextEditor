#include "agent/conversation.h"
#include "agent/conversation_parts.h"
#include "app/app.h"
#include "platform/host.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <ranges>
#include <utility>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

} // namespace

std::pair<std::string, int> Conversation::CeilingOf() const {
    if (m_providerId == "claude") {
        const Account* ofProcess = m_link ? m_shared.accounts.Find(m_processAccount) : nullptr;
        const Account& account = ofProcess ? *ofProcess : GoesOnWith();
        return {account.Id(), account.service.empty() ? account.ceiling : kNoCeiling};
    }
    // The process goes on with the account that it was started with, also when the person chose another one since then.
    const std::vector<ProviderAccount>& all = m_shared.providerAccounts.List(m_providerId);
    const auto ofProcess = m_link && m_isWorking ? std::ranges::find(all, m_processHome, &ProviderAccount::folder) : all.end();
    const std::string key = m_providerId + "/" + (ofProcess == all.end() ? m_shared.providerAccounts.Active(m_providerId).id : ofProcess->id);
    return {key, m_shared.ceilings.Of(key)};
}

int64_t Conversation::CeilingUntil(const App& app) const {
    const auto [account, ceiling] = CeilingOf();
    if (ceiling >= kNoCeiling) return 0;
    const std::string& model = m_model.empty() || m_model == "default" ? m_modelInUse : m_model;
    if (m_providerId == "claude") return next::CeilingUntil(m_shared.accounts.Find(account)->limits, ceiling, model, Now());
    // What another window read counts too, and what was read before the editor started.
    const AccountCeilings::Entry* kept = m_shared.ceilings.Find(account);
    const auto use = app.chat.planUse.find(account);
    const bool isNewer = use != app.chat.planUse.end() && use->second.ReadAt() >= kept->read;
    return next::CeilingUntil(isNewer ? use->second.Limits() : kept->limits, ceiling, model, Now());
}

void Conversation::KeepForCeiling(App& app, std::vector<Queued> messages) {
    const bool waitsInWork = m_isAtCeiling && !m_isUnsent; // what the ceiling stopped goes on first
    if (!waitsInWork && !m_isUnsent) m_open.clear(), m_didSomething = false;
    for (Queued& message : messages) message.isHeld = true;
    std::ranges::move(messages, std::back_inserter(waitsInWork ? m_queue : m_open));
    if (!waitsInWork) {
        m_isUnsent = true;
        if (std::exchange(m_isTaken, false)) m_toldAgents.clear();
    }
    StopAtCeiling(app);
}

void Conversation::StopAtCeiling(App& app) {
    const bool isNew = !std::exchange(m_isAtCeiling, true);
    m_isBlocked = m_providerId == "claude", m_isLoggedOut = false;
    m_isAtLimit = m_endedBadly = true;
    if (const int64_t until = CeilingUntil(app); isNew && until) {
        const auto [account, ceiling] = CeilingOf();
        const std::string name = m_providerId == "claude" ? m_shared.accounts.Find(account)->name : ProviderName();
        m_timeline.Add(Kind::Notice, std::format("{} reached {}, so {} by itself at {}, or when you allow more", name, CeilingText(ceiling), m_isUnsent ? "this was not sent. It goes" : "the work stopped here. It goes on", ClockText(until)));
    }
    if (m_providerId == "claude") m_shared.accounts.TakeCeiling();
    Changed();
}

bool Conversation::IsInTool() const {
    return std::ranges::any_of(m_timeline.Entries() | std::views::reverse, [&](const ChatEntry& entry) {
        return entry.kind == Kind::Tool && (entry.tool.state == ToolUse::State::Working || entry.tool.state == ToolUse::State::Asking) && !std::ranges::contains(m_timeline.Agents(), entry.tool.id, &RunningAgent::tool);
    });
}

void Conversation::HoldAtCeiling(App& app) {
    const bool hasAgent = m_timeline.HasAgentAtWork(), isAtWork = m_isWorking || hasAgent;
    // Claude Code begins a turn by itself for a message that it has already.
    const bool readsOn = m_providerId == "claude" && std::ranges::any_of(m_queue, [](const Queued& message) { return !message.isHeld; });
    if (!m_link || (!isAtWork && !readsOn) || IsStopping() || IsReading() || !CeilingUntil(app)) return void(m_holdBy = 0);
    app.host.Wake();
    const double now = ImGui::GetTime();
    const bool isInTool = m_isWorking && IsInTool();
    if (m_holdBy <= 0) m_holdBy = now + kRequestEndsWithin, m_isBetween = false;
    if (isInTool && !hasAgent) m_holdBy = now + kRequestEndsWithin; // the tool may end its work, which takes nothing of the account
    if (isAtWork && now < m_holdBy && (isInTool || !m_isBetween)) return;
    m_holdBy = 0;
    if (m_leaves) return Leave(app);
    for (Queued& message : m_queue) message.isHeld = true;
    CloseProcess();
    EndTurn();
    m_questions.clear(); // of an agent or a tool that ended with it
    if (!m_isUnsent && isAtWork && m_open.empty()) TellToGoOn();
    if (!isAtWork) return KeepForCeiling(app, std::exchange(m_queue, {}));
    StopAtCeiling(app);
}

void Conversation::LeaveCeiling(App& app) {
    if (!m_isAtCeiling || IsWorking() || IsReading() || m_leaves || CeilingUntil(app)) return;
    if (CanContinue()) return Repeat(app, "The ceiling of the account does not hold it back any more");
    m_isAtCeiling = m_isUnsent = m_isBlocked = m_isAtLimit = m_endedBadly = false, m_work.LeaveLimit();
}

void Conversation::TitleFrom(const App& app, const std::string& text) {
    if (!m_title.empty() || text.empty()) return;
    if (CeilingUntil(app)) m_title = ShortTitle(text), m_titleFrom = text, Changed(); // a model makes the better one, when it may
    else if (m_link && m_link->IsRunning()) AskTitle(text);
}

} // namespace next

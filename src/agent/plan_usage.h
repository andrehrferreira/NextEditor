#pragma once
#include "agent/accounts.h"
#include "agent/agent_link.h"
#include "platform/later.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace next {

class ProviderLogin;

/// How much of the plan of one account of Kimi, Codex or Grok is used, as its own program tells it. A question costs no tokens and starts one
/// process, which ends with the answer: `codex app-server` or `grok agent` for about a second, `kimi web`, a server of this computer, for about six.
class PlanUsage {
public:
    struct Answer {
        std::vector<AccountLimit> limits;
        /// Name of the plan, such as "Free". Empty when nobody said.
        std::string plan;
        /// Why there are no limits.
        std::string problem;
    };
    /// The program of this provider tells how much is used.
    static bool IsTold(std::string_view providerId) { return providerId == "kimi" || providerId == "codex" || providerId == "grok"; }
    /// To ask as soon as the pause since the last question allows it.
    void Want() { m_isWanted = true; }
    /// The same for an account with a ceiling, where `pace` seconds after the last reading are enough. `read` is when another window read it.
    void WantAfter(int64_t pace, int64_t read);
    /// Nobody looked for longer than that. After a question without an answer the next one waits for the usual pause.
    bool IsOld(int64_t pace, int64_t read) const;
    /// To call in every frame where the account is shown. Asks when nothing was asked yet or it is wanted, and only with a login.
    void Update(const ProviderSpec& spec, const std::filesystem::path& folder, const ProviderLogin& login);

    bool IsAsking() const { return m_asked.IsWorking(); }
    /// Those of the last good answer.
    const std::vector<AccountLimit>& Limits() const { return m_limits; }
    const std::string& Plan() const { return m_plan; }
    /// When the limits were read, 0 for never.
    int64_t ReadAt() const { return m_readAt; }
    /// Why the last question had no answer.
    const std::string& Problem() const { return m_problem; }
    /// "5 h 3% · week 0%", empty when nothing is known.
    std::string Text() const;
    /// One of the limits is used from 90 % on.
    bool IsNearlyFull() const;

private:
    static Answer Ask(const ProviderSpec& spec, const std::filesystem::path& folder);

    std::vector<AccountLimit> m_limits;
    std::string m_plan;
    std::string m_problem;
    Later<Answer> m_asked;
    int64_t m_readAt = 0;
    int64_t m_askedAt = 0;
    /// When the last question ended, with an answer or without one.
    int64_t m_triedAt = 0;
    /// Seconds between two questions when that is less than usual, or 0.
    int64_t m_pause = 0;
    bool m_isWanted = false;
};

} // namespace next

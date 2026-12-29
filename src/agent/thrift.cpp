#include "agent/thrift.h"
#include "agent/claude_link.h"
#include "settings/settings.h"
#include <cstdlib>
#include <format>

namespace next {
namespace {

constexpr double kMinute = 60'000;

} // namespace

int64_t HandOverAt() { return static_cast<int64_t>(GetSettings().Number("agent.hand-over-at")) * 1000; }

Json Thrift::BeforeCommand(const std::string& agent, const Json& input) const {
    const double minutes = GetSettings().Number("agent.longest-wait"), limit = minutes * kMinute;
    // Where Claude Code has no background, the limit would end the command.
    if (std::getenv("CLAUDE_CODE_DISABLE_BACKGROUND_TASKS")) return nullptr;
    // The main conversation has a cache of 1 hour, as the agents have with that setting. For a command in the background the
    // number is when it ends, and a command without one ends its wait after 2 minutes.
    if (agent.empty() || limit <= 0 || GetSettings().On("agent.hour-cache") || FlagOf(input, "run_in_background") || NumberOf(input, "timeout") <= limit) return nullptr;
    Json held = input;
    held["timeout"] = limit;
    return {{"hookEventName", "PreToolUse"},
            {"updatedInput", held},
            {"additionalContext", std::format("If this went on in the background, wait for its end in calls of at most {:g} minutes each, and end your turn only after it: a longer pause loses your cache.", minutes)}};
}

std::string Thrift::TakeWord(const std::string& agent, int64_t context) {
    const int64_t limit = HandOverAt();
    if (agent.empty() || limit <= 0 || context < limit) return "";
    const auto told = m_told.find(agent);
    if (told != m_told.end() && context >= told->second && context < told->second + limit / 3) return "";
    m_told[agent] = context;
    return std::format("Your context has {} thousand tokens, and each step pays for reading them. Finish the step of now, write what is done, what comes next, the files and the checks into a file that git ignores, "
                       "and hand back with its name, so that a new agent goes on from it. If less than about 5 steps are left, just finish.", context / 1000);
}

} // namespace next

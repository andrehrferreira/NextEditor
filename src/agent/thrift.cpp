#include "agent/thrift.h"
#include "agent/claude_link.h"
#include "platform/files.h"
#include "settings/settings.h"
#include <algorithm>
#include <cstdlib>
#include <format>
#include <string_view>
#include <utility>

namespace next {
namespace {

constexpr double kMinute = 60'000;
/// Claude Code takes no smaller window.
constexpr int64_t kLeastWindow = 100'000;
/// And no larger one.
constexpr int64_t kMostWindow = 1'000'000;

/// A setting in thousands of tokens.
int64_t ThousandsOf(std::string_view id) { return static_cast<int64_t>(GetSettings().Number(id)) * 1000; }

} // namespace

int64_t HandOverAt() { return ThousandsOf("agent.hand-over-at"); }

int64_t CompactAt(int64_t room) {
    int64_t window = ThousandsOf("agent.compact-at");
    if (room > 0) window = std::min(window > 0 ? window : kMostWindow, room);
    return window > 0 ? std::max(window, kLeastWindow) : 0;
}

std::filesystem::path ModelCounts() {
    const std::filesystem::path& settings = GetSettings().Path(SettingLayer::Editor);
    return settings.empty() ? settings : settings.parent_path() / "model-table.jsonl";
}

std::vector<std::string> ModelTable() {
    constexpr const char* kPositions[] = {"", "count", "on"};
    const int position = GetSettings().Choice("agent.model-table");
    const std::filesystem::path counts = ModelCounts();
    if (position <= 0 || counts.empty()) return {};
    std::vector<std::string> table = {kPositions[position], PathText(counts)};
    constexpr std::pair<const char*, const char*> kLines[] = {{"search", "agent.model-search"}, {"docs", "agent.model-docs"}, {"tests", "agent.model-tests"}, {"mechanical", "agent.model-mechanical"}};
    for (const auto& [kind, setting] : kLines) table.push_back(std::format("{}={}", kind, GetSettings().Text(setting)));
    if (GetSettings().On("agent.model-judge")) table.emplace_back("judge=on");
    return table;
}

Json Thrift::BeforeCommand(const std::string& agent, const Json& input) const {
    const double minutes = GetSettings().Number("agent.longest-wait"), limit = minutes * kMinute;
    // Where Claude Code has no background, the limit would end the command.
#ifdef _WIN32
    if (_wgetenv(L"CLAUDE_CODE_DISABLE_BACKGROUND_TASKS")) return nullptr;
#else
    if (std::getenv("CLAUDE_CODE_DISABLE_BACKGROUND_TASKS")) return nullptr;
#endif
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

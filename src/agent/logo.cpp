#include "agent/logo.h"
#include "agent/conversation.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include <algorithm>

namespace next {
namespace {

constexpr ImU32 kClaudeTint = IM_COL32(217, 119, 87, 255);

struct Known {
    /// How the maker is called here, and how the names of its models begin at a router.
    std::string_view provider, models;
    const char* sign;
};
constexpr Known kLogos[] = {{"claude", "anthropic/", icon::kLogoClaude}, {"kimi", "moonshotai/", icon::kLogoKimi}, {"codex", "openai/", icon::kLogoOpenAi}, {"grok", "x-ai/", icon::kLogoGrok},
                            {"gemini", "google/", icon::kLogoGemini}, {"antigravity", "", icon::kLogoAntigravity}, {"opencode", "", icon::kLogoOpenCode}};

} // namespace

Logo LogoOf(std::string_view provider) {
    const auto known = std::ranges::find(kLogos, provider, &Known::provider);
    return {known == std::end(kLogos) ? icon::kBot : known->sign, provider == "claude" ? kClaudeTint : color::kText};
}

Logo LogoOf(const Conversation& conversation) {
    if (!conversation.HasOtherModel()) return LogoOf(conversation.ProviderId());
    const auto maker = std::ranges::find_if(kLogos, [&](const Known& each) { return !each.models.empty() && conversation.Model().starts_with(each.models); });
    return LogoOf(maker == std::end(kLogos) ? "" : maker->provider);
}

} // namespace next

#include "nexthost/services/adapters.h"
#include "nexthost/services/questions.h"
#include "nexthost/services/replies.h"
#include <format>

/// Written after https://platform.kimi.ai/docs/api/chat, /errors and /balance, as of 2026-12-29.
namespace next::services {
namespace {

WebRequest BeginQuestion(const Service& service, const Work& work) {
    // Without an effort it thinks as much as it can, which is paid.
    return PostJson(service.addresses.front() + "v1/chat/completions", {{"model", work.model}, {"messages", MessagesOf(work)}, {"max_completion_tokens", kMostWritten}, {"reasoning_effort", "low"}}, kPatience);
}

Outcome ReadAnswer(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false), error = ObjectAt(answer, "error");
    if (reply.status == 200) {
        Outcome outcome = ReadMessage(answer);
        const Json usage = ObjectAt(answer, "usage");
        if (!usage.empty()) outcome.cost = std::format("{:.0f} tokens in and {:.0f} out", NumberAt(usage, "prompt_tokens"), NumberAt(usage, "completion_tokens"));
        return outcome;
    }
    const std::string reason = TextAt(error, "message");
    switch (reply.status) {
    case 400:
    case 413:
    case 422: return {.answer = Answer::Refused, .reason = reason};
    case 401:
    case 403: return {.answer = Answer::BadKey, .reason = reason};
    case 404: return Unknown(reply, reason, false); // the model
    case 429: return Resting(TextAt(error, "type") == "exceeded_current_quota_error" ? Answer::Empty : Answer::Slow, reply, reason, now);
    default: return Unknown(reply, reason, true);
    }
}

std::string PriceOf(const Work& work) { return TokenWords(work) + ". What they cost is at platform.kimi.ai"; }

WebRequest AskBalance(const Service& service) { return GetJson(service.addresses.front() + "v1/users/me/balance"); }

std::optional<Credit> ReadCredit(const WebReply& reply) {
    if (reply.status == 401) return Credit{.isKeyWrong = true};
    const Json data = ObjectAt(Json::parse(reply.body, nullptr, false), "data");
    if (reply.status != 200 || !data.contains("available_balance")) return std::nullopt;
    const double left = NumberAt(data, "available_balance");
    return Credit{.words = std::format("{:.2f} left", left), .left = left}; // it does not say of which money
}

} // namespace

Service Kimi() {
    return {.id = "kimi", .name = "Kimi", .kinds = {Kind::Chat}, .ready = {Kind::Chat}, .addresses = {"https://api.moonshot.ai/"}, .variables = {"MOONSHOT_API_KEY"}, .models = {{Kind::Chat, "kimi-k3.2-flash"}},
            .isPaidByUse = true, .price = PriceOf, .begin = BeginQuestion, .read = ReadAnswer, .balance = AskBalance, .credit = ReadCredit};
}

} // namespace next::services

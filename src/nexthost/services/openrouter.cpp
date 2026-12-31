#include "nexthost/services/adapters.h"
#include "nexthost/services/questions.h"
#include "nexthost/services/replies.h"
#include <format>
#include <string_view>

/// Written after https://openrouter.ai/docs/api/reference/overview, parameters and errors-and-debugging, as of 2026-12-29.
namespace next::services {
namespace {

constexpr std::string_view kUsualModel = "minimax/minimax-m3";
/// The dearest of its providers in https://openrouter.ai/minimax/minimax-m3 on 2026-12-29, US$ for a token.
constexpr double kUsualIn = 0.45e-6, kUsualOut = 1.80e-6;

/// The usual model knows no effort: it thinks as long as it likes, which once was until the limit, or not at all.
/// Another model may refuse to answer without a thought.
Json ThinkingOf(const std::string& model) { return model == kUsualModel ? Json{{"enabled", false}} : Json{{"effort", "low"}}; }

WebRequest BeginQuestion(const Service& service, const Work& work) {
    return PostJson(service.addresses.front() + "v1/chat/completions", {{"model", work.model}, {"messages", MessagesOf(work)}, {"max_tokens", kMostWritten}, {"reasoning", ThinkingOf(work.model)}}, kPatience);
}

/// "0.0021 credits", without the zeros at the end.
std::string CostWords(double credits) {
    std::string number = std::format("{:.6f}", credits);
    number.erase(number.find_last_not_of('0') + 1);
    if (number.ends_with('.')) number.pop_back();
    return number + " credits";
}

Outcome ReadAnswer(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false), error = ObjectAt(answer, "error");
    if (reply.status == 200 && error.empty()) {
        Outcome outcome = ReadMessage(answer);
        if (const double cost = NumberAt(ObjectAt(answer, "usage"), "cost"); cost > 0) outcome.cost = CostWords(cost);
        return outcome;
    }
    // An error of the model behind it can come with the status 200.
    const int status = reply.status == 200 ? static_cast<int>(NumberAt(error, "code")) : reply.status;
    const std::string reason = TextAt(error, "message"), limit = TextAt(ObjectAt(error, "metadata"), "limit_source");
    switch (status) {
    case 400:
    case 413:
    case 422: return {.answer = Answer::Refused, .reason = reason};
    case 401: return {.answer = Answer::BadKey, .reason = reason};
    case 402: return Resting(limit == "openrouter_in_flight_budget" ? Answer::Slow : Answer::Empty, reply, reason, now);
    case 403:
        if (limit == "openrouter_key_limit") return Resting(Answer::Empty, reply, reason, now);
        return {.answer = Answer::Refused, .reason = reason};
    case 404: // the model
    case 503: return Unknown(reply, reason, false);
    case 429: return Resting(Answer::Slow, reply, reason, now);
    default: return Unknown(reply, reason, true);
    }
}

std::string PriceOf(const Work& work) {
    if (work.model != kUsualModel) return TokenWords(work) + ". What they cost is on the page of the model at openrouter.ai";
    return std::format("less than US${:.2f}: {} (openrouter.ai, 2026-12-29)", static_cast<double>(TokensOf(work)) * kUsualIn + kMostWritten * kUsualOut + 0.01, TokenWords(work));
}

WebRequest AskBalance(const Service& service) { return GetJson(service.addresses.front() + "v1/key"); }

std::optional<Credit> ReadCredit(const WebReply& reply) {
    if (reply.status == 401) return Credit{.isKeyWrong = true};
    const Json data = ObjectAt(Json::parse(reply.body, nullptr, false), "data");
    const auto left = data.find("limit_remaining");
    if (reply.status != 200 || left == data.end() || !left->is_number()) return std::nullopt; // a key without a limit says nothing
    return Credit{.words = CreditWords(left->get<double>()) + " until the limit of the key", .left = left->get<double>()};
}

} // namespace

Service OpenRouter() {
    return {.id = "openrouter", .name = "OpenRouter", .kinds = {Kind::Chat}, .ready = {Kind::Chat}, .addresses = {"https://openrouter.ai/api/"}, .variables = {"OPENROUTER_API_KEY"}, .models = {{Kind::Chat, kUsualModel.data()}},
            .isPaidByUse = true, .price = PriceOf, .begin = BeginQuestion, .read = ReadAnswer, .balance = AskBalance, .credit = ReadCredit};
}

} // namespace next::services

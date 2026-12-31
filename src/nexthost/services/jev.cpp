#include "nexthost/services/adapters.h"
#include "nexthost/services/questions.h"
#include "nexthost/services/replies.h"
#include <cmath>
#include <format>

/// Written after https://docs.typesafe.ai/api/system-one.md, /api/errors.md and /models.md, as of 2026-12-29. What it answers when a
/// credit ended, and the form of its errors, are not in there.
namespace next::services {
namespace {

/// US$ for a token that goes out, and what comes back is free, by its page of models.
constexpr double kPrice = 0.042e-6;

std::string NameOf(size_t number) { return "q" + std::to_string(number); }

WebRequest BeginDecisions(const Service& service, const Work& work) {
    Json state = {{"about", work.prompt}}, questions = Json::object();
    for (const Work::File& file : work.files) state["files"][file.name] = file.text;
    for (const std::string& each : work.questions) {
        Json& question = questions[NameOf(questions.size() + 1)] = {{"type", !work.options.empty() ? "choice" : !work.levels.empty() ? "score" : "noul"}, {"instructions", each}};
        for (const std::string& option : work.options) question["criteria"][option] = nullptr; // its name says what it is
        if (!work.levels.empty()) question["criteria"] = work.levels;
    }
    return PostJson(service.addresses.front() + "v1/systemone", {{"model", work.model}, {"state", std::move(state)}, {"questions", std::move(questions)}}, kPatience);
}

double Rounded(double number) { return std::round(number * 100) / 100; }

/// One decision for the session, null for an answer that nobody knows.
Json DecisionOf(const Json& answer) {
    const auto isNumber = [&](const char* name) { return answer.contains(name) && answer[name].is_number(); };
    const std::string type = TextAt(answer, "type");
    if (type == "noul" && isNumber("noul")) return {{"answer", NumberAt(answer, "noul") >= 0.5 ? "yes" : "no"}, {"yes", Rounded(NumberAt(answer, "noul"))}};
    const double sure = Rounded(NumberAt(answer, "confidence"));
    if (type == "choice" && !TextAt(answer, "choice").empty()) return {{"answer", TextAt(answer, "choice")}, {"confidence", sure}};
    // The score counts the levels from 0.
    if (const size_t levels = ObjectAt(answer, "legend").size(); type == "score" && isNumber("score") && levels > 1) return {{"answer", Rounded(NumberAt(answer, "score") / static_cast<double>(levels - 1))}, {"confidence", sure}};
    return nullptr;
}

/// The words of an error, wherever they are.
std::string ReasonOf(const Json& answer) {
    for (const std::string& text : {TextAt(ObjectAt(answer, "error"), "message"), TextAt(answer, "message"), TextAt(answer, "detail"), TextAt(answer, "error")})
        if (!text.empty()) return text;
    return {};
}

Outcome ReadDecisions(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false);
    const std::string reason = ReasonOf(answer);
    switch (reply.status) {
    case 200: break;
    case 400:
    case 413:
    case 415:
    case 422: return {.answer = Answer::Refused, .reason = reason};
    case 401: return {.answer = Answer::BadKey, .reason = reason};
    case 402: return Resting(Answer::Empty, reply, reason, now); // what this status is for, though its page does not have it
    case 403: return Unknown(reply, reason, false);
    case 429:
    case 529: return Resting(Answer::Slow, reply, reason, now);
    default: return Unknown(reply, reason, true);
    }
    const Json answers = ObjectAt(answer, "answers");
    Json decisions = Json::array();
    for (size_t number = 1; answers.contains(NameOf(number)); ++number) {
        decisions.push_back(DecisionOf(answers[NameOf(number)]));
        if (decisions.back().is_null()) return {.answer = Answer::Broken, .reason = "Its answer was not understood", .mayBeMade = true};
    }
    if (decisions.empty()) return {.answer = Answer::Broken, .reason = "It answered without a decision", .mayBeMade = true};
    Outcome outcome{.answer = Answer::Done, .text = decisions.dump(-1, ' ', false, Json::error_handler_t::replace)};
    if (const double tokens = NumberAt(ObjectAt(answer, "usage"), "input_tokens"); tokens > 0) outcome.cost = std::format("{:.0f} tokens", tokens);
    return outcome;
}

std::string PriceOf(const Work& work) {
    // The least that is worth showing, so that it is never less than what it costs.
    return std::format("less than US${:.4f}, by US$0.042 for a million tokens (docs.typesafe.ai, 2026-12-29)", static_cast<double>(TokensOf(work)) * kPrice + 0.0001);
}

} // namespace

Service Jev() {
    return {.id = "jev", .name = "Jev", .kinds = {Kind::Judge}, .ready = {Kind::Judge}, .addresses = {"https://api.typesafe.ai/"}, .variables = {"TYPESAFE_API_KEY"}, .models = {{Kind::Judge, "jev-latest"}},
            .isPaidByUse = true, .price = PriceOf, .begin = BeginDecisions, .read = ReadDecisions};
}

} // namespace next::services

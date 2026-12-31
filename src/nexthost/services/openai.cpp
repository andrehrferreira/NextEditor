#include "nexthost/services/adapters.h"
#include "nexthost/services/replies.h"
#include <format>

/// Written after https://developers.openai.com/api/docs/guides/image-generation, the reference of images/edits and guides/error-codes.
namespace next::services {
namespace {

WebRequest BeginImage(const Service& service, const Work& work) {
    Json body = {{"model", work.model}, {"prompt", work.prompt}};
    if (!work.size.empty()) body["size"] = work.size;
    if (work.format != "png") body["output_format"] = work.format;
    for (const Work::Picture& picture : work.from) body["images"].push_back({{"image_url", DataAddress(picture)}});
    return PostJson(service.addresses.front() + (work.from.empty() ? "v1/images/generations" : "v1/images/edits"), body, kPatience);
}

Outcome ReadImage(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false);
    if (reply.status == 200) return ReadPictures(answer);
    const Json error = ObjectAt(answer, "error");
    const std::string reason = TextAt(error, "message"), code = TextAt(error, "code"), type = TextAt(error, "type");
    // The credit, and the limits of money of the organization, the project and the key. The guide of the errors names the codes, and
    // the type is the one of its other pages.
    const bool isOver = code == "credit_balance_exhausted" || code.ends_with("_spend_limit_exceeded") || code == "organization_usage_limit_exceeded" || code == "insufficient_quota" || type == "insufficient_quota";
    switch (reply.status) {
    case 400:
    case 413:
    case 422: return {.answer = Answer::Refused, .reason = reason};
    case 401: return {.answer = Answer::BadKey, .reason = reason};
    case 403:
        if (code.contains("policy")) return {.answer = Answer::Refused, .reason = reason};
        break; // the country, or a model that this account does not have
    case 404: break; // the same for a model
    case 429:
        if (isOver) return Resting(Answer::Empty, reply, reason, now);
        return Resting(Answer::Slow, reply, reason, now);
    case 503: return Resting(Answer::Slow, reply, reason, now); // server_is_overloaded: it did not begin
    default: return Unknown(reply, reason, true);
    }
    return Unknown(reply, reason, false);
}

/// From the table "Calculating costs" of the first page above, for gpt-image-2.6 without pictures to start from. The adapter does not
/// ask for a quality, so OpenAI chooses it, and the price is between the ones of `low` and of `max`.
std::string PriceOfImage(const Work& work) {
    if (!work.model.starts_with("gpt-image-2.6")) return {};
    const char* range = work.size == "1024x1024" ? "0.02 to 0.21" : work.size == "1536x1024" || work.size == "1024x1536" ? "0.02 to 0.16" : nullptr;
    if (!range) return {};
    return std::format("US$ {} for each picture{}, by the page of OpenAI on 2026-12-28", range, work.from.empty() ? "" : " and more for the pictures that it starts from");
}

} // namespace

Service OpenAi() {
    return {.id = "openai", .name = "GPT", .kinds = {Kind::Image}, .ready = {Kind::Image}, .addresses = {"https://api.openai.com/"}, .variables = {"OPENAI_API_KEY"}, .models = {{Kind::Image, "gpt-image-2.6-sunburst"}}, .isPaidByUse = true, .price = PriceOfImage, .mostPictures = 16,
            .begin = BeginImage, .read = ReadImage};
}

} // namespace next::services

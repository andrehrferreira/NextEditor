#include "nexthost/models/router_list.h"
#include "nexthost/services/adapters.h"
#include "nexthost/services/questions.h"
#include "nexthost/services/replies.h"

/// Written after the source of the router, open-sse/handlers/imageGenerationCore.js and src/sse/handlers/imageGeneration.js: it
/// speaks as the images of OpenAI do, takes pictures to start from in `images`, and says `retry-after` when every login rests.
/// A question goes to it as to the chat of OpenAI. The one of a person has not answered one of the host yet.
namespace next::services {
namespace {

/// A plan that comes back later than this has ended for now. Sooner, it is the limit of the moment.
constexpr int64_t kLongestSlow = 120;
/// Seconds for the connection of a question. It is on this computer, so it is there at once or it is off.
constexpr double kConnects = 1;

/// The words of an error, wherever they are.
std::string ReasonOf(const Json& answer) {
    if (!answer.is_object()) return {};
    const Json error = answer.value("error", Json());
    if (error.is_string()) return error.get<std::string>();
    return TextAt(error, "message");
}

WebRequest BeginImage(const Service& service, const Work& work) {
    Json body = {{"model", work.model}, {"prompt", work.prompt}};
    // What nobody asked for is left out: with a size or a format it goes another way inside of the router, which takes longer.
    if (!work.size.empty()) body["size"] = work.size;
    if (work.format != "png") body["output_format"] = work.format;
    for (const Work::Picture& picture : work.from) body["images"].push_back(DataAddress(picture));
    return PostJson(service.addresses.front() + "v1/images/generations", body, kPatience);
}

WebRequest BeginQuestion(const Service& service, const Work& work) {
    // By its number, because Windows tries the name in two ways, and each takes its time when the router is off.
    WebRequest request = PostJson(service.addresses.back() + "v1/chat/completions", {{"model", work.model}, {"messages", MessagesOf(work)}, {"stream", false}, {"max_tokens", MostWritten(work)}, {"reasoning_effort", "low"}}, kPatience);
    request.connects = kConnects;
    return request;
}

WebRequest Begin(const Service& service, const Work& work) { return work.kind == Kind::Chat ? BeginQuestion(service, work) : BeginImage(service, work); }

Outcome ReadResult(const Json& answer) {
    if (answer.is_object() && answer.contains("choices")) return ReadMessage(answer);
    if (answer.is_object() && answer.contains("data")) return ReadPictures(answer);
    return {.answer = Answer::Broken, .reason = "It answered without a result", .mayBeMade = true};
}

Outcome Read(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false);
    if (reply.status == 200) return ReadResult(answer);
    const std::string reason = ReasonOf(answer), words = Lower(reason);
    const int64_t rest = RestOf(reply);
    const auto says = [&](std::string_view part) { return words.contains(part); };
    // Every login of the plan rests, or the plan behind says so in its own words.
    const bool isOver = rest > kLongestSlow || says("usage limit") || says("insufficient_quota") || says("quota") || says("credit");
    switch (reply.status) {
    case 400:
    case 404:
    case 413:
    case 422:
        // Nothing is wrong with the work then: this router has no login for it.
        if (says("no credentials for provider")) break;
        return {.answer = Answer::Refused, .reason = reason};
    case 401: return {.answer = Answer::BadKey, .reason = reason};
    case 402: return Resting(Answer::Empty, reply, reason, now);
    case 403:
    case 429:
    case 503:
        if (isOver) return Resting(Answer::Empty, reply, reason, now);
        if (reply.status == 429 || rest) return Resting(Answer::Slow, reply, reason, now);
        break;
    default:
        // Something went wrong in the middle, so it may have been made and counted.
        return Unknown(reply, reason, true);
    }
    return Unknown(reply, reason, false);
}

std::string WhyNotModel(Kind kind, const std::string& model) {
    if (kind != Kind::Chat || models::IsOfRouter(model)) return {};
    return "For questions the router is used only with Grok and Kimi, whose names begin with xai/ and kimi/";
}

} // namespace

Service LocalRouter() {
    return {.id = "router", .name = "Local router", .kinds = {Kind::Image, Kind::Chat}, .ready = {Kind::Image, Kind::Chat}, .addresses = {"http://localhost:20128/", "http://127.0.0.1:20128/"}, .isOfLogins = true, .isKeyOptional = true,
            .withKey = {Kind::Chat}, .ofPlan = {Kind::Chat}, .models = {{Kind::Image, "cx/gpt-image-2.6-sunburst"}, {Kind::Chat, "kimi/kimi-for-coding"}}, .whyNotModel = WhyNotModel, .mostPictures = 4, .begin = Begin, .read = Read};
}

} // namespace next::services

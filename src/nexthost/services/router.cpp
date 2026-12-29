#include "nexthost/services/adapters.h"
#include "nexthost/services/replies.h"

/// Written after the source of the router, open-sse/handlers/imageGenerationCore.js and src/sse/handlers/imageGeneration.js: it
/// speaks as the images of OpenAI do, takes pictures to start from in `images`, and says `retry-after` when every login rests.
namespace next::services {
namespace {

/// A plan that comes back later than this has ended for now. Sooner, it is the limit of the moment.
constexpr int64_t kLongestSlow = 120;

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

Outcome ReadImage(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false);
    if (reply.status == 200) return ReadPictures(answer);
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
        // Something went wrong in the middle, so the picture may be there and counted.
        return Unknown(reply, reason, true);
    }
    return Unknown(reply, reason, false);
}

} // namespace

Service LocalRouter() {
    return {.id = "router", .name = "Local router", .kinds = {Kind::Image, Kind::Chat}, .ready = {Kind::Image}, .addresses = {"http://localhost:20128/"}, .isKeyOptional = true,
            .models = {{Kind::Image, "cx/gpt-image-2.6-sunburst"}}, .mostPictures = 4, .begin = BeginImage, .read = ReadImage};
}

} // namespace next::services

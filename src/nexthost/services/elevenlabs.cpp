#include "nexthost/services/adapters.h"
#include "nexthost/services/replies.h"
#include <algorithm>
#include <utility>

/// Written after https://elevenlabs.io/docs/api-reference/text-to-speech/convert, text-to-sound-effects/convert,
/// user/subscription/get and https://elevenlabs.io/docs/eleven-api/resources/errors.
namespace next::services {
namespace {

/// "George", the one of the first page of its documentation.
constexpr const char* kUsualVoice = "JBFqnCBsd6RMkjVDRZzb";

WebRequest WithKey(WebRequest request) {
    std::erase_if(request.headers, [](const auto& header) { return header.first == "Authorization"; });
    request.headers.emplace_back("xi-api-key", "{key}");
    return request;
}

WebRequest BeginAudio(const Service& service, const Work& work) {
    Json body = {{"model_id", work.model}, {"text", work.prompt}};
    if (work.kind == Kind::Speech) return WithKey(PostJson(service.addresses.front() + "v1/text-to-speech/" + (work.voice.empty() ? kUsualVoice : work.voice), body, kPatience));
    if (work.seconds > 0) body["duration_seconds"] = work.seconds;
    return WithKey(PostJson(service.addresses.front() + "v1/sound-generation", body, kPatience));
}

/// The cause of an error. `status` is where it was before `code`.
std::string CodeOf(const Json& detail) {
    const std::string code = TextAt(detail, "code");
    return code.empty() ? TextAt(detail, "status") : code;
}

Outcome ReadAudio(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    if (reply.status == 200) {
        if (reply.body.empty() || reply.body.starts_with('{')) return {.answer = Answer::Broken, .reason = "It answered without a sound", .mayBeMade = true};
        return {.answer = Answer::Done, .results = {{.bytes = reply.body}}};
    }
    const Json answer = Json::parse(reply.body, nullptr, false), detail = ObjectAt(answer, "detail");
    const std::string code = CodeOf(detail);
    std::string reason = TextAt(detail, "message");
    // What is wrong with a parameter comes as a list.
    if (const auto list = answer.is_object() ? answer.find("detail") : answer.end(); reason.empty() && answer.is_object() && list != answer.end() && list->is_array() && !list->empty()) reason = TextAt(list->front(), "msg");
    if (code == "quota_exceeded" || code == "insufficient_credits" || code == "daily_generation_limit_reached") return Resting(Answer::Empty, reply, reason, now);
    switch (reply.status) {
    case 400:
    case 404: // the voice
    case 413:
    case 422: return {.answer = Answer::Refused, .reason = reason};
    case 401: return {.answer = Answer::BadKey, .reason = reason};
    case 402: return Resting(Answer::Empty, reply, reason, now);
    case 403:
        if (code == "feature_not_available" || code == "subscription_required") return Unknown(reply, reason, false);
        return {.answer = Answer::BadKey, .reason = reason};
    case 429: return Resting(Answer::Slow, reply, reason, now);
    default: return Unknown(reply, reason, true);
    }
}

WebRequest AskBalance(const Service& service) { return WithKey(GetJson(service.addresses.front() + "v1/user/subscription")); }

std::optional<Credit> ReadCredit(const WebReply& reply) {
    const Json answer = Json::parse(reply.body, nullptr, false);
    // A key may be allowed to speak and not to ask this, so another refusal says nothing about it.
    if (reply.status == 401 && CodeOf(ObjectAt(answer, "detail")) == "invalid_api_key") return Credit{.isKeyWrong = true};
    if (reply.status != 200 || !answer.is_object() || !answer.contains("character_limit")) return std::nullopt;
    const double left = std::max(0.0, NumberAt(answer, "character_limit") - NumberAt(answer, "character_count"));
    const auto more = answer.find("max_credit_limit_extension");
    const bool isPaidAfter = more != answer.end() && (more->is_string() || (more->is_number() && more->get<double>() > 0));
    return Credit{.words = CreditWords(left) + (isPaidAfter ? ", then paid by use" : ""), .left = left};
}

} // namespace

Service ElevenLabs() {
    return {.id = "elevenlabs", .name = "ElevenLabs", .kinds = {Kind::Speech, Kind::Sound}, .ready = {Kind::Speech, Kind::Sound}, .addresses = {"https://api.elevenlabs.io/"}, .variables = {"ELEVENLABS_API_KEY", "ELEVEN_API_KEY"},
            .models = {{Kind::Speech, "eleven_multilingual_v2"}, {Kind::Sound, "eleven_text_to_sound_v3"}}, .takesCredit = true, .begin = BeginAudio, .read = ReadAudio, .balance = AskBalance, .credit = ReadCredit};
}

} // namespace next::services

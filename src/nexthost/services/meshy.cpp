#include "nexthost/services/adapters.h"
#include "nexthost/services/replies.h"

/// Written after version 2 of its API, because version 1 ends on 2027-03-15: https://docs.meshy.ai/en/api/text-to-3d and
/// https://docs.meshy.ai/en/api/v2/ with image-to-3d, multi-image-to-3d, tasks, errors and balance.
namespace next::services {
namespace {

WebRequest BeginModel(const Service& service, const Work& work) {
    const std::string root = service.addresses.front() + "openapi/v2/";
    // A model with a texture has to say which one makes the texture.
    Json body = {{"ai_model", work.model}, {"texture_model", "meshy-7"}, {"target_formats", {"glb"}}};
    if (work.from.empty()) return body["prompt"] = work.prompt, PostJson(root + "text-to-3d", body);
    if (work.from.size() == 1) return body["image_url"] = DataAddress(work.from.front()), PostJson(root + "image-to-3d", body, kPatience);
    for (const Work::Picture& picture : work.from) body["image_urls"].push_back(DataAddress(picture));
    return PostJson(root + "multi-image-to-3d", body, kPatience);
}

WebRequest LookAtTask(const Service& service, const std::string& handle) { return GetJson(service.addresses.front() + "openapi/v2/tasks/" + handle); }

Outcome ReadTask(const Json& task, const WebReply& reply, int64_t now) {
    const std::string id = TextAt(task, "id"), status = TextAt(task, "status");
    const Json error = ObjectAt(task, "task_error");
    const std::string reason = TextAt(error, "message");
    if (status == "PENDING" || status == "IN_PROGRESS") {
        if (!IsPlainName(id)) return {.answer = Answer::Broken, .reason = "It gave no name to ask with", .mayBeMade = true};
        Outcome outcome = Resting(Answer::Working, reply, {}, now);
        outcome.handle = id;
        return outcome;
    }
    if (status == "SUCCEEDED") {
        const std::string address = TextAt(ObjectAt(ObjectAt(task, "output"), "model_urls"), "glb");
        if (address.empty()) return {.answer = Answer::Broken, .reason = "It answered without a model", .mayBeMade = true, .isOver = true};
        const double credits = NumberAt(task, "consumed_credits");
        return {.answer = Answer::Done, .cost = credits > 0 ? CreditWords(credits) : "", .results = {{.address = address}}};
    }
    if (status == "CANCELED") return {.answer = Answer::Refused, .reason = "It was cancelled there"};
    // One that failed costs nothing there.
    if (status == "FAILED") return TextAt(error, "type") == "invalid_input" ? Outcome{.answer = Answer::Refused, .reason = reason} : Outcome{.answer = Answer::Broken, .reason = reason, .isOver = true};
    return {.answer = Answer::Broken, .reason = "Its answer was not understood", .mayBeMade = true};
}

Outcome ReadModel(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false);
    if (reply.status == 200 || reply.status == 202) return ReadTask(answer, reply, now);
    const std::string reason = TextAt(answer, "message"), code = TextAt(answer, "code");
    switch (reply.status) {
    case 400:
    case 413:
    case 422: return {.answer = Answer::Refused, .reason = reason};
    case 401: return {.answer = Answer::BadKey, .reason = reason};
    case 402: return Resting(Answer::Empty, reply, reason, now); // also a plan that has no tasks at all
    case 403:
        if (code.starts_with("moderation_blocked")) return {.answer = Answer::Refused, .reason = reason};
        if (code == "plan_upgrade_required") return Resting(Answer::Empty, reply, reason, now);
        return {.answer = Answer::BadKey, .reason = reason};
    case 404: return Unknown(reply, reason, false);
    case 429: return Resting(Answer::Slow, reply, reason, now);
    default: return Unknown(reply, reason, true);
    }
}

WebRequest AskBalance(const Service& service) { return GetJson(service.addresses.front() + "openapi/v2/balance"); }

std::optional<Credit> ReadCredit(const WebReply& reply) {
    if (reply.status == 401) return Credit{.isKeyWrong = true};
    const Json answer = Json::parse(reply.body, nullptr, false);
    if (reply.status != 200 || !answer.is_object() || !answer.contains("balance")) return std::nullopt;
    const double left = NumberAt(answer, "balance");
    return Credit{.words = CreditWords(left), .left = left};
}

} // namespace

Service Meshy() {
    return {.id = "meshy", .name = "Meshy", .kinds = {Kind::Model3d}, .ready = {Kind::Model3d}, .addresses = {"https://api.meshy.ai/"}, .variables = {"MESHY_API_KEY"}, .models = {{Kind::Model3d, "latest"}}, .takesCredit = true, .mostPictures = 4,
            .begin = BeginModel, .look = LookAtTask, .read = ReadModel, .balance = AskBalance, .credit = ReadCredit};
}

} // namespace next::services

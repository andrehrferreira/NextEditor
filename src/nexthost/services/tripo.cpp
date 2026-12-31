#include "nexthost/services/adapters.h"
#include "nexthost/services/replies.h"
#include <array>

/// Written after https://developers.tripo3d.com/en/docs/ with generation-text-to-model/standard, generation-image-to-model/standard,
/// generation-multiview-to-model/standard, files, task-query, task-lifecycle, error-handling and account.
namespace next::services {
namespace {

// Its own codes, which say more than the status.
constexpr int kNoCredit = 2010, kForbiddenContent = 2008, kForbiddenByCopyright = 20081;
constexpr std::array kViews = {"front", "left", "back", "right"};

WebRequest BeginModel(const Service& service, const Work& work) {
    const std::string root = service.addresses.front() + "v3/generation/";
    Json body = {{"model", work.model}};
    if (work.from.empty()) return body["prompt"] = work.prompt, PostJson(root + "text-to-model", body);
    if (work.from.size() == 1) return body["input"] = work.from.front().handle, PostJson(root + "image-to-model", body);
    for (size_t i = 0; i < work.from.size() && i < kViews.size(); ++i) body["inputs"].push_back({{kViews[i], work.from[i].handle}});
    return PostJson(root + "multiview-to-model", body);
}

WebRequest LookAtTask(const Service& service, const std::string& handle) { return GetJson(service.addresses.front() + "v3/tasks/" + handle); }

/// Its generations take an address of the network or the name of a file that it has, so a picture goes there first.
WebRequest UploadPicture(const Service& service, const Work::Picture& picture) {
    std::string border = "next-editor-file";
    while (picture.bytes.contains(border)) border += "-x";
    WebRequest request{.method = "POST", .address = service.addresses.front() + "v3/files", .headers = {{"Content-Type", "multipart/form-data; boundary=" + border}, {"Authorization", "Bearer {key}"}}, .seconds = kPatience};
    const std::string end = picture.type.substr(picture.type.find('/') + 1);
    request.body = "--" + border + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"picture." + (end == "jpeg" ? "jpg" : end) + "\"\r\nContent-Type: " + picture.type + "\r\n\r\n" + picture.bytes + "\r\n--" + border + "--\r\n";
    return request;
}

Outcome ReadTask(const Json& task) {
    const std::string id = TextAt(task, "task_id"), status = TextAt(task, "status"), reason = TextAt(task, "error_message");
    if (status == "success") {
        const std::string address = TextAt(ObjectAt(task, "output"), "model_url");
        if (address.empty()) return {.answer = Answer::Broken, .reason = "It answered without a model", .mayBeMade = true, .isOver = true};
        const double credits = NumberAt(task, "credits_consumed");
        return {.answer = Answer::Done, .cost = credits > 0 ? CreditWords(credits) : "", .results = {{.address = address}}};
    }
    if (status == "cancelled") return {.answer = Answer::Refused, .reason = "It was cancelled there"};
    if (status == "failed" || status == "banned" || status == "expired") {
        const int code = static_cast<int>(NumberAt(task, "error_code"));
        if (code == kForbiddenContent || code == kForbiddenByCopyright || status == "banned") return {.answer = Answer::Refused, .reason = reason};
        return {.answer = Answer::Broken, .reason = reason, .isOver = true}; // its credits go back
    }
    // Other words, such as "unknown", are not an end there.
    if (!IsPlainName(id)) return {.answer = Answer::Broken, .reason = "It gave no name to ask with", .mayBeMade = true};
    return {.answer = Answer::Working, .handle = id};
}

Outcome ReadModel(const WebReply& reply, int64_t now) {
    if (!reply.status) return Unanswered(reply);
    const Json answer = Json::parse(reply.body, nullptr, false), data = ObjectAt(answer, "data");
    const std::string reason = TextAt(answer, "message");
    const int code = static_cast<int>(NumberAt(answer, "code"));
    if (code == kNoCredit) return Resting(Answer::Empty, reply, reason, now);
    switch (reply.status) {
    case 200:
        if (code) return Unknown(reply, reason, true);
        if (const std::string file = TextAt(data, "file_token"); !file.empty()) return {.answer = Answer::Done, .handle = file};
        return ReadTask(data);
    case 400:
    case 413:
    case 422: return {.answer = Answer::Refused, .reason = reason};
    case 401:
    case 403: return {.answer = Answer::BadKey, .reason = reason};
    case 404: return Unknown(reply, reason, false);
    case 429:
    case 503: return Resting(Answer::Slow, reply, reason, now);
    default: return Unknown(reply, reason, true);
    }
}

WebRequest AskBalance(const Service& service) { return GetJson(service.addresses.front() + "v3/account/balance"); }

std::optional<Credit> ReadCredit(const WebReply& reply) {
    if (reply.status == 401) return Credit{.isKeyWrong = true};
    const Json answer = Json::parse(reply.body, nullptr, false), data = ObjectAt(answer, "data");
    if (reply.status != 200 || !data.contains("balance")) return std::nullopt;
    const double left = NumberAt(data, "balance");
    return Credit{.words = CreditWords(left), .left = left};
}

} // namespace

Service Tripo() {
    return {.id = "tripo", .name = "Tripo", .kinds = {Kind::Model3d}, .ready = {Kind::Model3d}, .addresses = {"https://openapi.tripo3d.com/"}, .variables = {"TRIPO_API_KEY"}, .models = {{Kind::Model3d, "v3.5-20261108"}}, .takesCredit = true, .mostPictures = 4,
            .begin = BeginModel, .look = LookAtTask, .upload = UploadPicture, .read = ReadModel, .balance = AskBalance, .credit = ReadCredit};
}

} // namespace next::services

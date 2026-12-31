#include "nexthost/services/replies.h"
#include "nexthost/services/file_kinds.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>
#include <optional>
#include <utility>

namespace next::services {

WebRequest PostJson(const std::string& address, const Json& body, double seconds) {
    return {.method = "POST", .address = address, .headers = {{"Content-Type", "application/json"}, {"Authorization", "Bearer {key}"}}, .body = body.dump(-1, ' ', false, Json::error_handler_t::replace), .seconds = seconds};
}

WebRequest GetJson(const std::string& address) { return {.address = address, .headers = {{"Authorization", "Bearer {key}"}}}; }

std::string DataAddress(const Work::Picture& picture) { return "data:" + picture.type + ";base64," + ToBase64(picture.bytes); }

std::string TextAt(const Json& object, const char* name) {
    if (!object.is_object()) return {};
    const auto found = object.find(name);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
}

Json ObjectAt(const Json& object, const char* name) {
    if (!object.is_object()) return Json::object();
    const auto found = object.find(name);
    return found != object.end() && found->is_object() ? *found : Json::object();
}

double NumberAt(const Json& object, const char* name) {
    if (!object.is_object()) return 0;
    const auto found = object.find(name);
    return found != object.end() && found->is_number() ? found->get<double>() : 0;
}

std::string Lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

std::string CutText(const std::string& text, size_t most) {
    if (text.size() <= most) return text;
    while (most && (static_cast<unsigned char>(text[most]) & 0xC0) == 0x80) --most;
    return text.substr(0, most);
}

bool IsPlainName(std::string_view name) {
    return !name.empty() && name.size() <= 200 && std::ranges::all_of(name, [](unsigned char letter) { return std::isalnum(letter) || letter == '-' || letter == '_'; });
}

int64_t RestOf(const WebReply& reply) {
    const auto after = reply.headers.find("retry-after");
    return after == reply.headers.end() ? 0 : std::max<int64_t>(0, std::strtoll(after->second.c_str(), nullptr, 10));
}

Outcome Resting(Answer answer, const WebReply& reply, std::string reason, int64_t now) {
    const int64_t rest = RestOf(reply);
    return {.answer = answer, .reason = std::move(reason), .until = rest ? now + rest : 0};
}

Outcome Unanswered(const WebReply& reply) { return {.answer = Answer::Broken, .reason = reply.problem, .mayBeMade = reply.mayHaveArrived}; }

Outcome Unknown(const WebReply& reply, std::string reason, bool mayBeMade) {
    return {.answer = Answer::Broken, .reason = reason.empty() ? std::format("It failed with the status {}", reply.status) : std::move(reason), .mayBeMade = mayBeMade};
}

Outcome ReadPictures(const Json& answer) {
    Outcome outcome{.answer = Answer::Done};
    const Json data = answer.is_object() ? answer.value("data", Json::array()) : Json::array();
    for (const Json& each : data.is_array() ? data : Json::array()) {
        std::string base64 = TextAt(each, "b64_json"), address = TextAt(each, "url");
        if (address.starts_with("data:")) base64 = address.substr(std::min(address.find(',') + 1, address.size())), address.clear();
        if (std::optional<std::string> bytes = FromBase64(base64)) outcome.results.push_back({std::move(*bytes), {}});
        else if (!address.empty()) outcome.results.push_back({{}, std::move(address)});
    }
    if (outcome.results.empty()) return {.answer = Answer::Broken, .reason = "It answered without a picture", .mayBeMade = true};
    return outcome;
}

std::string CreditWords(double credits) { return std::format("{:.{}f} credits", credits, credits == std::floor(credits) ? 0 : 2); }

} // namespace next::services

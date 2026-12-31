#include "nexthost/models/answers.h"
#include "platform/json_text.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <utility>

namespace next::models {
namespace {

constexpr std::string_view kMark = "[1m]", kData = "data:";
constexpr size_t kLongestMessage = 300;

/// The status that each error in the middle of a stream would have had.
constexpr std::pair<std::string_view, int> kErrors[] = {{"invalid_request_error", 400}, {"authentication_error", 401}, {"billing_error", 402}, {"permission_error", 403},
                                                        {"not_found_error", 404},      {"rate_limit_error", 429},     {"api_error", 500},     {"overloaded_error", 529}};

std::string Small(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

/// The router of the person has the plans of the person, so nothing here is about money.
std::string WordsOfRouter(int status, std::string_view type, const std::string& small, const std::string& message, const std::string& said, const std::string& model) {
    if (type == "no-key") return "Your router has no key here yet. Type it in the page AI Services, at Local router";
    if (!status) return "Your router did not answer to the end: " + message + ". Look if it runs and send the message again, or choose another model";
    if (status == 401) return "Your router does not take the key. Type it again in the page AI Services, at Local router";
    if (small.contains("no credentials for provider")) return std::format("Your router has no login for {}. Log in there, or choose another model", model);
    if (status == 402 || status == 429 || small.contains("usage limit") || small.contains("quota")) return std::format("The plan behind {} is at its limit, or takes no more requests at this moment. Wait, or choose another model. No other one was used.{}", model, said);
    if ((status == 404 || status == 400) && small.contains("tool")) return std::format("The model {} cannot use tools, and without them it cannot work on a project. Choose another model", model);
    if (status == 404 || (status == 400 && small.contains("model"))) return std::format("Your router has no model {}. Choose another one.{}", model, said);
    if (status >= 500) return std::format("The model {} is not answering at your router now. Send the message again, or choose another model.{}", model, said);
    return std::format("Your router refused the request ({}).{}", status, said);
}

} // namespace

std::string PlainModel(std::string name) {
    if (name.ends_with(kMark)) name.resize(name.size() - kMark.size());
    return name;
}

void AnswerReader::Take(std::string_view piece) {
    if (!m_isStream && m_whole.empty()) m_isStream = piece.starts_with("event:") || piece.starts_with(kData) || piece.starts_with(':');
    if (!m_isStream) return void(m_whole += piece);
    while (!piece.empty()) {
        const size_t end = std::min(piece.find('\n'), piece.size());
        const std::string_view line = piece.substr(0, end);
        // Most of a stream is text of the answer, which nobody has to take apart here.
        if (line.starts_with(kData) && (line.contains("\"usage\"") || line.contains("\"error\""))) TakeJson(line.substr(kData.size()));
        piece.remove_prefix(std::min(end + 1, piece.size()));
    }
}

void AnswerReader::TakeJson(std::string_view text) {
    const Json said = Json::parse(text, nullptr, false);
    if (!said.is_object()) return;
    if (const Json usage = said.value("usage", Json()); usage.is_object() && usage.contains("cost") && usage["cost"].is_number()) m_read.cost = usage["cost"].get<double>(); // the last one counts all
    const Json error = said.value("error", Json());
    if (!error.is_object()) return;
    const auto word = [&](const char* name) { return error.contains(name) && error[name].is_string() ? error[name].get<std::string>() : ""; };
    m_read.type = word("type"), m_read.message = word("message");
    const auto known = std::ranges::find(kErrors, std::string_view(m_read.type), &std::pair<std::string_view, int>::first);
    m_read.status = known == std::end(kErrors) ? 500 : known->second;
}

AnswerReader::Read AnswerReader::End(int status) {
    if (!m_isStream) TakeJson(m_whole);
    if (status != 200 || !m_read.status) m_read.status = status;
    return m_read;
}

std::string WordsOf(std::string_view service, int status, std::string_view type, const std::string& message, const std::string& model) {
    const std::string small = Small(message), said = message.empty() ? "" : " It said: " + message.substr(0, kLongestMessage);
    if (service == "router") return WordsOfRouter(status, type, small, message, said, model);
    if (type == "no-key") return "There is no key of OpenRouter yet. Type it in the page AI Services";
    if (!status) return "OpenRouter did not answer to the end: " + message + ". Send the message again";
    if (status == 401) return "OpenRouter does not take the key. Type it again in the page AI Services";
    if (status == 402 || small.contains("key limit")) return "The credit at OpenRouter ended, or the key reached its own limit. Add credit at openrouter.ai/settings/credits";
    if ((status == 404 || status == 400) && small.contains("tool")) return std::format("The model {} cannot use tools, and without them it cannot work on a project. Choose another model", model);
    if (status == 404 || (status == 400 && small.contains("model"))) return std::format("OpenRouter has no model {} for this key. Look at the name in openrouter.ai/models, or choose another one.{}", model, said);
    if (status == 429) return "OpenRouter, or the company of the model, takes no more requests at this moment. Wait a little and send the message again." + said;
    if (status >= 500) return std::format("The model {} is not answering at OpenRouter now. Send the message again, or choose another model.{}", model, said);
    return std::format("OpenRouter refused the request ({}).{}", status, said);
}

} // namespace next::models

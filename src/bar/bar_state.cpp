#include "bar/bar_state.h"

namespace next {
namespace {

std::string TextIn(const Json& json, const char* name) { return json.value(name, std::string()); }

} // namespace

std::optional<BarState> BarStateFrom(const Json& json) {
    if (!json.is_object()) return std::nullopt;
    try {
        BarState state;
        state.opens = json.value("opens", 0LL), state.isShown = json.value("isShown", false), state.isAsked = json.value("isAsked", false);
        state.microphone = json.value("microphone", "none");
        state.canWrite = json.value("canWrite", false), state.problem = TextIn(json, "problem");
        for (const Json& each : json.value("projects", Json::array())) state.projects.push_back({each.value("process", 0UL), TextIn(each, "session"), TextIn(each, "project"), TextIn(each, "title"), TextIn(each, "state")});
        for (const Json& each : json.value("talk", Json::array())) state.talk.push_back({TextIn(each, "who"), TextIn(each, "text")});
        if (json.contains("question")) {
            const Json& asked = json["question"];
            state.question = {TextIn(asked, "id"), TextIn(asked, "project"), TextIn(asked, "title"), TextIn(asked, "detail"), asked.value("choices", std::vector<std::string>()), asked.value("isRisky", false)};
        }
        if (json.contains("order")) state.order = {TextIn(json["order"], "id"), TextIn(json["order"], "project"), TextIn(json["order"], "text"), TextIn(json["order"], "note")};
        return state;
    } catch (const Json::exception&) {
        return std::nullopt;
    }
}

} // namespace next

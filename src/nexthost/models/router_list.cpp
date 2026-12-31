#include "nexthost/models/router_list.h"
#include "nexthost/services/replies.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace next::models {

using services::NumberAt, services::ObjectAt, services::TextAt;

namespace {

struct Wish {
    std::string_view maker;
    /// The one that is offered as long as the router has it. Without it, the newest of its kind.
    std::string_view id;
    bool isForCode;
};
constexpr Wish kWishes[] = {{"xai/", "xai/grok-4.7", false}, {"xai/", "xai/grok-code-fast-1", true}, {"kimi/", "kimi/k3.1-pro", false}, {"kimi/", "kimi/kimi-for-coding", true}};
/// A larger number in a name is a date.
constexpr double kLargestVersion = 100;

bool IsForCode(std::string_view id) { return id.contains("code") || id.contains("coding"); }

/// The first number in a name: 4.7 of "xai/grok-4.7", 0 without one.
double VersionOf(const std::string& id) {
    const auto digit = std::ranges::find_if(id, [](unsigned char letter) { return std::isdigit(letter); });
    const double version = std::strtod(id.c_str() + (digit - id.begin()), nullptr);
    return version < kLargestVersion ? version : 0;
}

} // namespace

bool IsOfRouter(std::string_view model) {
    return std::ranges::any_of(kWishes, [&](const Wish& wish) { return model.starts_with(wish.maker) && model.size() > wish.maker.size(); });
}

Json RouterModels(const Json& list) {
    Json models = Json::array();
    const auto all = list.is_object() ? list.find("data") : list.end();
    if (!list.is_object() || all == list.end() || !all->is_array()) return models;
    for (const Json& each : *all) {
        const std::string id = TextAt(each, "id");
        if (!IsOfRouter(id) || ObjectAt(each, "capabilities").value("tools", Json(true)) == false) continue;
        models.push_back({{"id", id}, {"size", static_cast<int64_t>(std::max(0.0, NumberAt(each, "context_length")))}, {"isOffered", false}});
    }
    for (const Wish& wish : kWishes) {
        Json* best = nullptr;
        for (Json& each : models) {
            const std::string id = each["id"];
            if (!id.starts_with(wish.maker) || IsForCode(id) != wish.isForCode) continue;
            if (id == wish.id || !best || ((*best)["id"] != wish.id && VersionOf(id) > VersionOf((*best)["id"]))) best = &each;
        }
        if (best) (*best)["isOffered"] = true;
    }
    return models;
}

} // namespace next::models

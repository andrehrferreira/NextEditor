#include "nexthost/lend/their_services.h"
#include "nexthost/lend/checks.h"
#include "nexthost/lend/uses.h"
#include "nexthost/services/replies.h"
#include "nexthost/team/members.h"
#include <algorithm>
#include <set>

namespace next::lend {
namespace {

/// Letters of a reason, and the most of a service and a kind in one name.
constexpr size_t kLongestWhy = 200, kLongestKind = 80;

bool IsThing(const Json& thing) {
    return HasOnly(thing, {"kind", "name", "takes", "isReady", "why", "day", "week"}) && thing["name"].is_string() && IsCount(thing["takes"], kMostPictures) && thing["isReady"].is_boolean() && thing["why"].is_string() &&
        IsUse(thing["day"], kMostOfService) && IsUse(thing["week"], kMostOfService);
}

} // namespace

ServiceKind ServiceKindOf(const Json& kind) {
    if (!kind.is_string()) return {};
    const std::string_view name = kind.get_ref<const std::string&>();
    const size_t colon = name.find(':');
    if (colon == std::string_view::npos || name.size() > kLongestKind || !services::IsPlainName(name.substr(0, colon))) return {};
    const auto found = std::ranges::find_if(services::Kinds(), [&](const services::KindWords& each) { return name.substr(colon + 1) == each.id; });
    return found == services::Kinds().end() ? ServiceKind() : ServiceKind{std::string(name.substr(0, colon)), &*found};
}

void TheirServices::Take(const std::string& pc, const Json& things) {
    Json taken = Json::array();
    std::set<std::string> kinds;
    for (const Json& each : things) {
        const ServiceKind kind = ServiceKindOf(each.is_object() ? each.value("kind", Json()) : Json());
        if (!kind.words) continue;
        if (!IsThing(each) || !kinds.insert(each["kind"]).second) return;
        taken.push_back({{"id", pc}, {"kind", each["kind"]}, {"service", kind.service}, {"serviceName", team::ShownName(each["name"].get_ref<const std::string&>())}, {"title", kind.words->title}, {"unit", services::UnitOf(kind.words->kind)}, {"takes", each["takes"]}, {"isReady", each["isReady"]}, {"why", team::ShownName(each["why"].get_ref<const std::string&>(), kLongestWhy)}, {"day", each["day"]}, {"week", each["week"]}});
    }
    if (taken.empty()) m_things.erase(pc);
    else m_things[pc] = std::move(taken);
}

Json TheirServices::All() const {
    Json all = Json::array();
    for (const auto& [pc, things] : m_things) all.insert(all.end(), things.begin(), things.end());
    return all;
}

} // namespace next::lend

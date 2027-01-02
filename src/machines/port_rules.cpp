#include "machines/port_rules.h"
#include <algorithm>
#include <charconv>
#include <format>
#include <string_view>

namespace next {
namespace {

/// 0 when it is no port.
int PortFrom(std::string_view text) {
    int port = 0;
    const auto [end, problem] = std::from_chars(text.data(), text.data() + text.size(), port);
    return problem == std::errc() && end == text.data() + text.size() && port > 0 && port < 65536 ? port : 0;
}

int PortFrom(const Json& json) {
    if (json.is_string()) return PortFrom(std::string_view(json.get_ref<const std::string&>()));
    return json.is_number_integer() && json > 0 && json < 65536 ? json.get<int>() : 0;
}

/// "3000", "localhost:3000" and, for appPort, "8000:3000" with the one here first.
std::optional<PortRules::Forward> ForwardFrom(const Json& json, bool isAppPort) {
    std::string_view text = json.is_string() ? std::string_view(json.get_ref<const std::string&>()) : std::string_view();
    for (const std::string_view here : {"localhost:", "127.0.0.1:"})
        if (text.starts_with(here)) text.remove_prefix(here.size());
    const size_t colon = text.find(':');
    const int inside = json.is_string() ? PortFrom(colon == std::string_view::npos ? text : text.substr(colon + 1)) : PortFrom(json);
    const int here = colon == std::string_view::npos ? inside : isAppPort ? PortFrom(text.substr(0, colon)) : 0;
    if (!inside || !here) return std::nullopt;
    return PortRules::Forward{static_cast<unsigned short>(inside), static_cast<unsigned short>(here)};
}

void AddNew(std::vector<std::string>& list, const std::string& value) {
    if (!std::ranges::contains(list, value)) list.push_back(value);
}

/// A name without the letters that are not seen or that turn the text around: strangers write these files.
std::string Seen(std::string_view text) {
    std::string seen;
    for (size_t i = 0; i < text.size();) {
        const auto at = [&](size_t place) { return i + place < text.size() ? static_cast<unsigned char>(text[i + place]) : 0u; };
        const unsigned first = at(0), pair = first << 8 | at(1), last = at(2);
        size_t hidden = first < 0x20 || first == 0x7F ? 1 : 0;
        if (first == 0xC2 && at(1) < 0xA0) hidden = 2;
        if ((pair == 0xE280 && ((last >= 0x8B && last <= 0x8F) || (last >= 0xA8 && last <= 0xAE))) || (pair == 0xE281 && last >= 0xA0 && last <= 0xAF) || (pair == 0xEFBB && last == 0xBF)) hidden = 3;
        if (!hidden) seen += text[i];
        i += std::max<size_t>(hidden, 1);
    }
    return seen;
}

PortRules::Attributes AttributesFrom(const Json& json, const std::string& name, std::vector<std::string>& notUsed) {
    PortRules::Attributes attributes;
    if (!json.is_object()) return AddNew(notUsed, name), attributes;
    for (const auto& [key, value] : json.items()) {
        const std::string text = value.is_string() ? value.get<std::string>() : "";
        if (key == "label" && value.is_string()) attributes.label = Seen(text);
        // What opens a page by itself is told as the others: the person opens it.
        else if (key == "onAutoForward" && value.is_string()) attributes.news = text == "ignore" ? PortNews::Ignore : text == "silent" ? PortNews::Silent : PortNews::Tell;
        else AddNew(notUsed, std::format("{}.{}", name, key));
    }
    return attributes;
}

} // namespace

void PortRules::Add(const Json& source, std::vector<std::string>& notUsed) {
    for (const std::string name : {"forwardPorts", "appPort"}) {
        const Json found = source.value(name, Json());
        if (found.is_null()) continue;
        for (const Json& each : found.is_array() ? found : Json::array({found})) {
            const auto forward = ForwardFrom(each, name == "appPort");
            if (!forward) AddNew(notUsed, name + ": " + each.dump());
            else if (const auto known = std::ranges::find(forwards, forward->inside, &Forward::inside); known != forwards.end()) *known = *forward;
            else forwards.push_back(*forward);
        }
    }
    std::vector<Attributes> added;
    Json of = source.value("portsAttributes", Json());
    if (!of.is_null() && !of.is_object()) AddNew(notUsed, "portsAttributes"), of = nullptr;
    for (const auto& [key, value] : of.items()) {
        const std::string name = "portsAttributes." + key;
        const size_t line = key.find('-');
        const int first = PortFrom(std::string_view(key).substr(0, line)), last = line == std::string::npos ? first : PortFrom(std::string_view(key).substr(line + 1));
        // The other kind of key is a pattern for the command of the server, which nothing here knows.
        if (!first || last < first) {
            AddNew(notUsed, name);
            continue;
        }
        Attributes attributes = AttributesFrom(value, name, notUsed);
        attributes.first = first, attributes.last = last;
        added.push_back(attributes);
    }
    std::ranges::stable_sort(added, {}, [](const Attributes& each) { return each.last - each.first; }); // one port says more than many
    attributes.insert(attributes.begin(), added.begin(), added.end());
    if (const Json rest = source.value("otherPortsAttributes", Json()); !rest.is_null()) {
        const Attributes read = AttributesFrom(rest, "otherPortsAttributes", notUsed);
        if (read.label) others.label = read.label;
        if (read.news) others.news = read.news;
    }
}

std::string PortRules::LabelOf(int port) const {
    bool isNamed = false;
    for (const Attributes& each : attributes) {
        if (port < each.first || port > each.last) continue;
        if (each.label) return *each.label;
        isNamed = true;
    }
    return isNamed ? "" : others.label.value_or("");
}

PortNews PortRules::NewsOf(int port) const {
    bool isNamed = false;
    for (const Attributes& each : attributes) {
        if (port < each.first || port > each.last) continue;
        if (each.news) return *each.news;
        isNamed = true;
    }
    return isNamed ? PortNews::Tell : others.news.value_or(PortNews::Tell);
}

} // namespace next

#include "platform/web_keys.h"
#include <cctype>

namespace next {
namespace {

constexpr std::string_view kHidden = "[key]";

/// The places of keys in a value: from, to and the name between the braces.
struct Place {
    size_t from, size;
    std::string name;
};
std::vector<Place> PlacesOf(const std::string& value) {
    std::vector<Place> places;
    for (size_t from = value.find('{'); from != std::string::npos; from = value.find('{', from + 1)) {
        const size_t end = value.find('}', from);
        if (end == std::string::npos) break;
        places.push_back({from, end - from + 1, value.substr(from + 1, end - from - 1)});
    }
    return places;
}

void Replace(std::string& text, std::string_view what, std::string_view with) {
    if (what.empty()) return;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size())) text.replace(at, what.size(), with);
}

} // namespace

bool HasPlaceOfKey(const std::string& value) { return !PlacesOf(value).empty(); }

bool WriteHeader(const std::string& name, const std::string& value, const WebKeys& keys, Wiped& line) {
    const std::vector<Place> places = PlacesOf(value);
    size_t size = name.size() + value.size() + 2;
    bool isWhole = true;
    for (const Place& place : places) {
        const auto key = keys.keys.find(place.name);
        if (key == keys.keys.end()) isWhole = false;
        else size += key->second->Size();
    }
    if (!isWhole) return false;
    line.text.reserve(size); // it never moves to more room, which would leave a copy behind
    line.text.append(name).append(": ");
    size_t at = 0;
    for (const Place& place : places) {
        line.text.append(value, at, place.from - at);
        keys.keys.at(place.name)->AppendTo(line);
        at = place.from + place.size;
    }
    line.text.append(value, at);
    return true;
}

/// Every way in which a service could write the key back: as it is, inside of JSON and inside of an address.
void HideKeys(std::string& text, const WebKeys& keys) {
    for (const auto& [name, key] : keys.keys) {
        constexpr std::string_view kDigits = "0123456789ABCDEF";
        Wiped plain, json, web;
        plain.text.reserve(key->Size()), json.text.reserve(key->Size() * 2), web.text.reserve(key->Size() * 3);
        key->AppendTo(plain);
        for (const char letter : plain.text) {
            if (letter == '/' || letter == '"' || letter == '\\') json.text += '\\';
            json.text += letter;
            if (std::isalnum(static_cast<unsigned char>(letter)) || std::string_view("-_.~").contains(letter)) web.text += letter;
            else web.text += '%', web.text += kDigits[static_cast<unsigned char>(letter) >> 4], web.text += kDigits[static_cast<unsigned char>(letter) & 15];
        }
        for (const Wiped* each : {&plain, &json, &web}) Replace(text, each->text, kHidden);
    }
}

} // namespace next

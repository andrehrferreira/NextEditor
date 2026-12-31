#pragma once
#include "platform/json_text.h"
#include <algorithm>
#include <string>

namespace next {

// What a server sends can be anything, so nothing here throws for a value of another kind.

/// The value of a name, or null when it is not there or `json` is no object.
inline const Json& At(const Json& json, const char* name) {
    static const Json none;
    const auto found = json.is_object() ? json.find(name) : json.end();
    return json.is_object() && found != json.end() ? *found : none;
}

inline std::string TextOf(const Json& json) { return json.is_string() ? json.get<std::string>() : std::string(); }
inline int NumberOf(const Json& json, int other) { return json.is_number() ? static_cast<int>(std::clamp(json.get<double>(), -1e9, 1e9)) : other; }

} // namespace next

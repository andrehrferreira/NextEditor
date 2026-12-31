#pragma once
#include "platform/web_send.h"

/// The places of the keys in a request, and the keys that come back in an answer. For both ways to send one.
namespace next {

/// If a value has the place of a key, such as "Bearer {key}".
bool HasPlaceOfKey(const std::string& value);
/// Writes "name: value" with the keys in their places. Returns false when a key is not there, and then the header is left out.
bool WriteHeader(const std::string& name, const std::string& value, const WebKeys& keys, Wiped& line);
/// Changes every way in which a service could write a key back to [key].
void HideKeys(std::string& text, const WebKeys& keys);

} // namespace next

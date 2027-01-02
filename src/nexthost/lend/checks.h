#pragma once
#include "platform/json_text.h"
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

/// What the PC that lends and the one that asks both look at. Each word of another PC can be anything.
namespace next::lend {

/// Letters of the id of a request and of a file.
inline constexpr size_t kIdSize = 32, kFileIdSize = 64;
inline constexpr size_t kMostPictures = 4, kLongestWords = 800;
inline constexpr uint64_t kLargestPicture = 16 << 20;
/// The most lines of a history that go to another PC.
inline constexpr size_t kNewest = 200;

inline bool IsHex(const Json& text, size_t size) {
    return text.is_string() && text.get_ref<const std::string&>().size() == size && std::ranges::all_of(text.get_ref<const std::string&>(), [](char letter) { return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'f'); });
}

/// These members and no other one.
inline bool HasOnly(const Json& json, std::initializer_list<std::string_view> names) {
    return json.is_object() && json.size() == names.size() && std::ranges::all_of(names, [&](std::string_view name) { return json.contains(name); });
}

inline bool IsNumber(const Json& json, double most) { return json.is_number() && json.get<double>() >= 0 && json.get<double>() <= most; }
inline bool IsCount(const Json& json, double most) { return json.is_number_unsigned() && IsNumber(json, most); }

/// What was used and the limit.
inline bool IsUse(const Json& json, double most) {
    return json.is_array() && json.size() == 2 && std::ranges::all_of(json, [&](const Json& each) { return IsNumber(each, most); });
}

inline bool IsPictureType(std::string_view type) { return type == "image/png" || type == "image/jpeg" || type == "image/webp"; }

/// Such as "0.png", for a picture of one of these types.
inline std::string PictureName(size_t number, std::string_view type) { return std::to_string(number) + "." + std::string(type.substr(6)); }

} // namespace next::lend

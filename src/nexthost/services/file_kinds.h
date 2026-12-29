#pragma once
#include "nexthost/services/service.h"
#include <optional>
#include <string>
#include <string_view>

/// The files that the services send and take: pictures, 3D models and sounds.
namespace next::services {

std::string ToBase64(std::string_view bytes);
/// Nothing when it is not that.
std::optional<std::string> FromBase64(std::string_view text);
/// "png", "jpeg", "webp", "glb" or "mp3" by its first bytes, empty for what is none of these.
std::string FormatOf(std::string_view bytes);
/// The same by the end of the name of a file.
std::string FormatOfName(std::string_view name);
/// If a file of this format is what this kind of work makes.
bool Makes(Kind kind, std::string_view format);
/// The ends of its names, for the one who asks: ".png, .jpg or .webp".
const char* EndsOf(Kind kind);
/// "a picture", "a 3D model" or "a sound".
const char* ThingOf(Kind kind);

} // namespace next::services

#include "nexthost/services/file_kinds.h"
#include <algorithm>
#include <cctype>
#include <windows.h>

#include <wincrypt.h>

namespace next::services {

std::string ToBase64(std::string_view bytes) {
    const auto* from = reinterpret_cast<const BYTE*>(bytes.data());
    DWORD size = 0;
    if (bytes.empty() || !CryptBinaryToStringA(from, static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &size)) return {};
    std::string text(size, '\0');
    if (!CryptBinaryToStringA(from, static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, text.data(), &size)) return {};
    text.resize(size); // now without the zero at its end
    return text;
}

std::optional<std::string> FromBase64(std::string_view text) {
    DWORD size = 0;
    if (text.empty() || !CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr)) return std::nullopt;
    std::string bytes(size, '\0');
    if (!CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(bytes.data()), &size, nullptr, nullptr)) return std::nullopt;
    bytes.resize(size);
    return bytes;
}

std::string FormatOf(std::string_view bytes) {
    if (bytes.starts_with("\x89PNG\r\n\x1a\n")) return "png";
    if (bytes.starts_with("\xFF\xD8\xFF")) return "jpeg";
    if (bytes.starts_with("RIFF") && bytes.substr(std::min<size_t>(8, bytes.size())).starts_with("WEBP")) return "webp";
    if (bytes.starts_with("glTF")) return "glb";
    // An MP3 begins with its title or with a frame, whose first 11 bits are set.
    if (bytes.starts_with("ID3") || (bytes.size() > 1 && bytes[0] == '\xFF' && (static_cast<unsigned char>(bytes[1]) & 0xE0) == 0xE0)) return "mp3";
    return {};
}

std::string FormatOfName(std::string_view name) {
    std::string end(name.substr(std::min(name.rfind('.'), name.size())));
    std::ranges::transform(end, end.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return end == ".png" ? "png" : end == ".jpg" || end == ".jpeg" ? "jpeg" : end == ".webp" ? "webp" : end == ".glb" ? "glb" : end == ".mp3" ? "mp3" : "";
}

bool Makes(Kind kind, std::string_view format) {
    switch (kind) {
    case Kind::Image: return format == "png" || format == "jpeg" || format == "webp";
    case Kind::Model3d: return format == "glb";
    case Kind::Speech:
    case Kind::Sound: return format == "mp3";
    case Kind::Chat:
    case Kind::Judge: break;
    }
    return false;
}

const char* EndsOf(Kind kind) { return kind == Kind::Image ? ".png, .jpg or .webp" : kind == Kind::Model3d ? ".glb" : ".mp3"; }

const char* ThingOf(Kind kind) { return kind == Kind::Image ? "a picture" : kind == Kind::Model3d ? "a 3D model" : "a sound"; }

} // namespace next::services

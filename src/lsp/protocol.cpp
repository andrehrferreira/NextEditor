#include "lsp/protocol.h"
#include "platform/files.h"
#include <algorithm>
#include <charconv>
#ifdef _WIN32
#include <windows.h>
#else
#include <cctype>
#endif

namespace next {
namespace {

constexpr std::size_t kMostNoise = 64 << 10;
constexpr std::size_t kMostMessage = 32 << 20;
constexpr std::string_view kHeader = "content-length:";

char Small(char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter; }

/// Where the header begins, at the start of a line or after text without its end, which a program that prints leaves there.
std::size_t FindHeader(std::string_view text) {
    const auto found = std::ranges::search(text, kHeader, {}, Small);
    return found.empty() ? std::string_view::npos : static_cast<std::size_t>(found.begin() - text.begin());
}

/// How many bytes the letter has that begins with this one, and how many units of UTF-16.
struct Letter {
    int bytes;
    int units;
};
Letter LetterOf(std::string_view line, std::size_t at) {
    const auto first = static_cast<unsigned char>(line[at]);
    const int bytes = first < 0xC0 ? 1 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
    return {static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(bytes), line.size() - at)), bytes == 4 ? 2 : 1};
}

/// Small letters as Windows compares the names of files.
std::string SmallLetters(const std::string& text) {
#ifdef _WIN32
    std::wstring wide = PathFrom(text).wstring();
    CharLowerBuffW(wide.data(), static_cast<DWORD>(wide.size()));
    return PathText(wide);
#else
    std::string lower = text;
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
#endif
}

} // namespace

bool FrameReader::Read(std::string_view text, const std::function<void(std::string_view message)>& take) {
    m_text += text;
    std::size_t at = 0;
    for (;;) {
        const std::string_view rest = std::string_view(m_text).substr(at);
        if (m_hasSize) {
            if (rest.size() < m_size) break;
            m_hasSize = false;
            at += m_size;
            take(rest.substr(0, m_size));
            continue;
        }
        const std::size_t header = FindHeader(rest);
        if (header == std::string_view::npos) {
            if (rest.size() > kMostNoise) return false;
            break;
        }
        if (header > kMostNoise) return false;
        std::size_t end = rest.find("\r\n\r\n", header), after = 4;
        if (const std::size_t bare = rest.find("\n\n", header); bare < end) end = bare, after = 2;
        if (end == std::string_view::npos) {
            if (rest.size() - header > kMostNoise) return false;
            break;
        }
        std::size_t number = header + kHeader.size();
        while (number < end && rest[number] == ' ') ++number;
        const auto [stop, problem] = std::from_chars(rest.data() + number, rest.data() + end, m_size);
        if (problem != std::errc() || stop == rest.data() + number || m_size > kMostMessage) return false;
        m_hasSize = true;
        at += end + after;
        m_text.reserve(m_text.size() + m_size);
    }
    m_text.erase(0, at);
    return true;
}

std::string Framed(const Json& message) {
    const std::string text = message.dump(-1, ' ', false, Json::error_handler_t::replace);
    return "Content-Length: " + std::to_string(text.size()) + "\r\n\r\n" + text;
}

int UnitsFromBytes(std::string_view line, int bytes) {
    int units = 0;
    for (std::size_t at = 0; at < line.size();) {
        const Letter letter = LetterOf(line, at);
        at += static_cast<std::size_t>(letter.bytes);
        if (static_cast<int>(at) > bytes) break;
        units += letter.units;
    }
    return units;
}

int BytesFromUnits(std::string_view line, int units) {
    std::size_t at = 0;
    while (at < line.size()) {
        const Letter letter = LetterOf(line, at);
        units -= letter.units;
        if (units < 0) break;
        at += static_cast<std::size_t>(letter.bytes);
    }
    return static_cast<int>(at);
}

std::string AddressOf(const std::filesystem::path& file) {
    constexpr std::string_view kPlain = "-._~/:", kDigits = "0123456789ABCDEF";
    const std::string text = PathText(file);
    const bool isShared = text.starts_with("//"); // \\computer\folder is file://computer/folder
    std::string address = isShared ? "file:" : "file:///";
    for (const char letter : text) {
        const auto byte = static_cast<unsigned char>(letter);
        const bool isPlain = (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || kPlain.contains(letter);
        if (isPlain) address += letter;
        else (address += '%') += {kDigits[byte >> 4], kDigits[byte & 15]};
    }
    return address;
}

std::string PathOfAddress(std::string_view address) {
    constexpr std::string_view kScheme = "file://";
    if (address.size() < kScheme.size() || !std::ranges::equal(address.substr(0, kScheme.size()), kScheme, {}, Small)) return {};
    address.remove_prefix(kScheme.size());
    const bool isShared = !address.starts_with('/');
    if (!isShared) address.remove_prefix(1);
    return (isShared ? "//" : "") + Decoded(address);
}

std::string FileKeyOfAddress(std::string_view address) { return SmallLetters(PathOfAddress(address)); }

std::string FileKeyOf(const std::filesystem::path& file) { return SmallLetters(PathText(file)); }

} // namespace next

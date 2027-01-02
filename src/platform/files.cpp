#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace next {
namespace {

constexpr int kTries = 10;
constexpr unsigned long kBetweenTries = 10;

#ifndef _WIN32
bool CheckUtf8(std::string_view bytes) {
    size_t i = 0;
    while (i < bytes.size()) {
        const auto c = static_cast<unsigned char>(bytes[i]);
        size_t need = 0;
        uint32_t cp = 0;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            need = 1;
            cp = c & 0x1F;
            if (cp < 0x02) return false;
        } else if ((c & 0xF0) == 0xE0) {
            need = 2;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            need = 3;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + need >= bytes.size()) return false;
        for (size_t j = 1; j <= need; ++j) {
            const auto cont = static_cast<unsigned char>(bytes[i + j]);
            if ((cont & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cont & 0x3F);
        }
        if (need == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
        if (need == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
        i += need + 1;
    }
    return true;
}
#endif

} // namespace

std::string ReadFile(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

bool IsText(std::string_view bytes) {
    constexpr size_t kLooked = 8000;
    return !bytes.substr(0, kLooked).contains('\0');
}

bool IsUtf8(std::string_view bytes) {
#ifdef _WIN32
    return bytes.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0) > 0;
#else
    return CheckUtf8(bytes);
#endif
}

std::string InUtf8(std::string text) {
    if (IsUtf8(text)) return text;
#ifdef _WIN32
    std::wstring wide(text.size(), L'\0');
    wide.resize(static_cast<std::size_t>(MultiByteToWideChar(CP_OEMCP, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()))));
    text.resize(wide.size() * 3);
    text.resize(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), static_cast<int>(text.size()), nullptr, nullptr)));
    return text;
#else
    std::string out;
    out.reserve(text.size());
    for (unsigned char ch : text) {
        if (ch < 0x80) {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return out;
#endif
}

std::string Decoded(std::string_view text) {
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned int letter = 0;
        const char* const digits = text.data() + i + 1;
        if (text[i] == '%' && i + 2 < text.size() && std::from_chars(digits, digits + 2, letter, 16).ptr == digits + 2) plain += static_cast<char>(letter), i += 2;
        else plain += text[i];
    }
    return plain;
}

std::string SortKey(std::string_view text) {
    if (text.empty()) return "";
#ifdef _WIN32
    std::wstring wide(text.size(), 0);
    wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()))));
    constexpr DWORD kOrder = LCMAP_SORTKEY | SORT_STRINGSORT;
    const auto keyOf = [&](wchar_t* key, int room) { return LCMapStringEx(LOCALE_NAME_USER_DEFAULT, kOrder, wide.data(), static_cast<int>(wide.size()), key, room, nullptr, nullptr, 0); };
    std::string key(static_cast<size_t>(keyOf(nullptr, 0)), 0); // its size is in bytes
    keyOf(reinterpret_cast<wchar_t*>(key.data()), static_cast<int>(key.size()));
    return key;
#else
    std::string key(text);
    std::ranges::transform(key, key.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return key;
#endif
}

std::string WriteWhole(const std::filesystem::path& file, const std::string& text) {
    std::error_code problem;
    std::filesystem::create_directories(file.parent_path(), problem);
    std::filesystem::path unfinished = file;
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = getpid();
#endif
    unfinished += "." + std::to_string(pid) + ".new"; // another editor may be writing the same file
    {
        std::ofstream stream(unfinished, std::ios::binary);
        stream << text;
        stream.close();
        if (!stream) {
            std::filesystem::remove(unfinished, problem); // on a full disk the half of it would only take more of it
            return "the file cannot be written";
        }
    }
    for (int i = 0; i < kTries; ++i) {
        std::filesystem::rename(unfinished, file, problem);
        if (!problem) return "";
        std::this_thread::sleep_for(std::chrono::milliseconds(kBetweenTries)); // somebody is reading it, such as another editor or an antivirus
    }
    std::error_code ignored;
    std::filesystem::remove(unfinished, ignored);
    return problem.message();
}

FileTurn::FileTurn(const std::filesystem::path& file, unsigned long wait) {
    std::error_code problem;
    std::filesystem::create_directories(file.parent_path(), problem);
    std::filesystem::path lock = file;
    lock += ".lock";
    for (unsigned long waited = 0; !m_lock && waited <= wait; waited += kBetweenTries) {
        if (waited) std::this_thread::sleep_for(std::chrono::milliseconds(kBetweenTries));
#ifdef _WIN32
        const HANDLE opened = CreateFileW(lock.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (opened != INVALID_HANDLE_VALUE) m_lock = opened;
#else
        const int fd = ::open(lock.c_str(), O_CREAT | O_RDWR, 0600);
        if (fd >= 0) {
            if (::flock(fd, LOCK_EX | LOCK_NB) == 0) {
                m_lock = reinterpret_cast<void*>(static_cast<intptr_t>(fd + 1));
            } else {
                ::close(fd);
            }
        }
#endif
    }
}

FileTurn::~FileTurn() {
    if (!m_lock) return;
#ifdef _WIN32
    CloseHandle(m_lock);
#else
    const int fd = static_cast<int>(reinterpret_cast<intptr_t>(m_lock)) - 1;
    ::flock(fd, LOCK_UN);
    ::close(fd);
#endif
}

std::string PathText(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::filesystem::path PathFrom(const std::string& text) { return std::u8string(text.begin(), text.end()); }

std::string NameOfFolder(const std::filesystem::path& folder) {
    std::string path = PathText(folder.lexically_normal());
    std::ranges::transform(path, path.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    uint64_t number = 14695981039346656037ull; // FNV-1a, the same on every run
    for (const char letter : path) number = (number ^ static_cast<unsigned char>(letter)) * 1099511628211ull;
    return std::format("{}-{:016x}", folder.has_filename() ? PathText(folder.filename()) : "drive", number);
}

} // namespace next

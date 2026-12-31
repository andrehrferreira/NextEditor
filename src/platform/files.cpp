#include "platform/files.h"
#include <fstream>
#include <iterator>
#include <string>
#include <windows.h>

namespace next {
namespace {

constexpr int kTries = 10;
constexpr unsigned long kBetweenTries = 10;

} // namespace

std::string ReadFile(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

bool IsText(std::string_view bytes) {
    constexpr size_t kLooked = 8000;
    return !bytes.substr(0, kLooked).contains('\0');
}

bool IsUtf8(std::string_view bytes) { return bytes.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0) > 0; }

std::string SortKey(std::string_view text) {
    if (text.empty()) return "";
    std::wstring wide(text.size(), 0);
    wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()))));
    constexpr DWORD kOrder = LCMAP_SORTKEY | SORT_STRINGSORT;
    const auto keyOf = [&](wchar_t* key, int room) { return LCMapStringEx(LOCALE_NAME_USER_DEFAULT, kOrder, wide.data(), static_cast<int>(wide.size()), key, room, nullptr, nullptr, 0); };
    std::string key(static_cast<size_t>(keyOf(nullptr, 0)), 0); // its size is in bytes
    keyOf(reinterpret_cast<wchar_t*>(key.data()), static_cast<int>(key.size()));
    return key;
}

std::string WriteWhole(const std::filesystem::path& file, const std::string& text) {
    std::error_code problem;
    std::filesystem::create_directories(file.parent_path(), problem);
    std::filesystem::path unfinished = file;
    unfinished += "." + std::to_string(GetCurrentProcessId()) + ".new"; // another editor may be writing the same file
    {
        std::ofstream stream(unfinished, std::ios::binary);
        stream << text;
        stream.close();
        if (!stream) return "the file cannot be written";
    }
    for (int i = 0; i < kTries; ++i) {
        std::filesystem::rename(unfinished, file, problem);
        if (!problem) return "";
        Sleep(kBetweenTries); // somebody is reading it, such as another editor or an antivirus
    }
    std::error_code ignored;
    std::filesystem::remove(unfinished, ignored);
    return problem.message();
}

bool CanWriteIn(const std::filesystem::path& folder) {
    const std::filesystem::path file = folder / (".nexteditor-" + std::to_string(GetCurrentProcessId()) + ".tmp");
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    CloseHandle(handle);
    return true;
}

FileTurn::FileTurn(const std::filesystem::path& file, unsigned long wait) {
    std::error_code problem;
    std::filesystem::create_directories(file.parent_path(), problem);
    std::filesystem::path lock = file;
    lock += ".lock";
    for (unsigned long waited = 0; !m_lock && waited <= wait; waited += kBetweenTries) {
        if (waited) Sleep(kBetweenTries);
        const HANDLE opened = CreateFileW(lock.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (opened != INVALID_HANDLE_VALUE) m_lock = opened;
    }
}

FileTurn::~FileTurn() {
    if (m_lock) CloseHandle(m_lock);
}

std::string PathText(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::filesystem::path PathFrom(const std::string& text) { return std::u8string(text.begin(), text.end()); }

std::u16string PathUnits(const std::filesystem::path& path) { return {path.native().begin(), path.native().end()}; }

std::filesystem::path LongPath(const std::filesystem::path& path) {
    std::error_code problem;
    const std::wstring whole = std::filesystem::absolute(path, problem).lexically_normal().make_preferred().wstring();
    return whole.empty() || whole.starts_with(L"\\\\") ? path : std::filesystem::path(L"\\\\?\\" + whole);
}

} // namespace next

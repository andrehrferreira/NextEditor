#include "platform/places.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/programs.h"
#include <cctype>
#include <cwchar>
#include <windows.h>

namespace next {

std::string Variable(const std::string& name) {
    const std::wstring wide = PathFrom(name).wstring();
    std::wstring value(GetEnvironmentVariableW(wide.c_str(), nullptr, 0), L'\0');
    if (value.empty()) return "";
    value.resize(GetEnvironmentVariableW(wide.c_str(), value.data(), static_cast<DWORD>(value.size())));
    return Utf8(value);
}

std::vector<std::string> AllVariables() {
    std::vector<std::string> all;
    wchar_t* const own = GetEnvironmentStringsW();
    for (const wchar_t* each = own; *each; each += std::wcslen(each) + 1) all.push_back(Utf8(each));
    FreeEnvironmentStringsW(own);
    return all;
}

void SetVariable(const std::string& name, const std::string& value) { SetEnvironmentVariableW(PathFrom(name).c_str(), PathFrom(value).c_str()); }
void ForgetVariable(const std::string& name) { SetEnvironmentVariableW(PathFrom(name).c_str(), nullptr); }

std::filesystem::path HomeFolder() { return PathFrom(Variable("USERPROFILE")); }
std::filesystem::path SettingsFolder() { return PathFrom(Variable("APPDATA")); }

void MakeOwnFolder(const std::filesystem::path&) {}

bool IsPlain(const std::filesystem::path& path, bool isFolder) {
    const DWORD kind = GetFileAttributesW(path.c_str());
    return kind != INVALID_FILE_ATTRIBUTES && !(kind & FILE_ATTRIBUTE_REPARSE_POINT) && ((kind & FILE_ATTRIBUTE_DIRECTORY) != 0) == isFolder;
}

bool IsOnThisComputer(const std::string& path) { // with the letter of a drive
    return path.size() > 3 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':' && path[2] == '/' && path.find(':', 2) == std::string::npos && !path.contains('\0');
}

std::string FromGitBash(std::string path) {
    if (path.size() > 2 && path[0] == '/' && std::isalpha(static_cast<unsigned char>(path[1])) && path[2] == '/') return std::string(1, path[1]) + ":" + path.substr(2);
    return path;
}

bool IsSameName(const std::filesystem::path& one, const std::filesystem::path& other) { return CompareStringOrdinal(one.c_str(), -1, other.c_str(), -1, TRUE) == CSTR_EQUAL; }

std::string AsCompared(std::string_view name) {
    std::wstring wide(name.size(), L'\0');
    if (!name.empty()) wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), wide.data(), static_cast<int>(wide.size()))));
    if (!wide.empty()) LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.c_str(), static_cast<int>(wide.size()), wide.data(), static_cast<int>(wide.size()), nullptr, nullptr, 0);
    std::string small(wide.size() * 3, '\0');
    if (!wide.empty()) small.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), small.data(), static_cast<int>(small.size()), nullptr, nullptr)));
    return small;
}

std::filesystem::path FindFileInPath(const std::string& name) { return FindProgram(PathFrom(name).c_str()); }
std::filesystem::path FindInPath(const std::string& name) { return FindFileInPath(name + kProgramEnding); }

} // namespace next

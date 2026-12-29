#include "platform/places.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/programs.h"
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

bool IsSameName(const std::filesystem::path& one, const std::filesystem::path& other) { return _wcsicmp(one.c_str(), other.c_str()) == 0; }

std::filesystem::path FindFileInPath(const std::string& name) { return FindProgram(PathFrom(name).c_str()); }
std::filesystem::path FindInPath(const std::string& name) { return FindFileInPath(name + kProgramEnding); }

} // namespace next

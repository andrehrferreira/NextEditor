#include "platform/file_types.h"
#include "platform/process.h"
#include <algorithm>
#include <system_error>
#include <vector>
#include <windows.h>

#include <shlobj.h>

namespace next {
namespace {

struct Place {
    /// Kind of thing that has the menu.
    const wchar_t* kind;
    /// How Windows passes the path of it.
    const wchar_t* path;
};
/// Files, folders, and the empty space inside of an open folder.
constexpr Place kPlaces[] = {{L"*", L"%1"}, {L"Directory", L"%1"}, {L"Directory\\Background", L"%V"}};

std::wstring KeyOf(const std::wstring& classes, const Place& place) { return classes + L"\\" + place.kind + L"\\shell\\NextEditor"; }
std::wstring OpenCommand(const wchar_t* path) { return L"\"" + OwnProgram().wstring() + L"\" \"" + path + L"\""; }

/// The ending of the files, and the name of their type in Windows.
constexpr const wchar_t* kWorkspaceKeys[] = {L"\\.next-workspace", L"\\NextEditor.Workspace"};
std::wstring EndingKey(const std::wstring& classes) { return classes + kWorkspaceKeys[0]; }
std::wstring TypeKey(const std::wstring& classes) { return classes + kWorkspaceKeys[1]; }
/// The Explorer shows the icon of the type at once, and not after the next start of Windows.
void TellExplorer(const std::wstring& classes) {
    if (classes == kUserClasses) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

/// The PATH of the user, as it is written: with its variables in it, and the type that says if it has some.
struct UserPath {
    std::vector<std::wstring> folders;
    DWORD type = REG_EXPAND_SZ;
};

LSTATUS ReadPath(const std::wstring& variables, UserPath& path) {
    constexpr DWORD kFlags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND;
    DWORD size = 0;
    LSTATUS result = RegGetValueW(HKEY_CURRENT_USER, variables.c_str(), L"Path", kFlags, nullptr, nullptr, &size);
    if (result == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
    if (result != ERROR_SUCCESS) return result;
    std::vector<wchar_t> text(size / sizeof(wchar_t) + 1);
    result = RegGetValueW(HKEY_CURRENT_USER, variables.c_str(), L"Path", kFlags, &path.type, text.data(), &size);
    if (result != ERROR_SUCCESS) return result;
    const std::wstring whole = text.data();
    for (size_t from = 0; from <= whole.size();) {
        const size_t to = std::min(whole.find(L';', from), whole.size());
        path.folders.push_back(whole.substr(from, to - from));
        from = to + 1;
    }
    if (path.folders.back().empty()) path.folders.pop_back(); // it ended with a ;
    return result;
}

LSTATUS WritePath(const std::wstring& variables, const UserPath& path) {
    std::wstring whole;
    for (const std::wstring& folder : path.folders) whole += (whole.empty() ? L"" : L";") + folder;
    const LSTATUS result = RegSetKeyValueW(HKEY_CURRENT_USER, variables.c_str(), L"Path", path.type, whole.c_str(), static_cast<DWORD>((whole.size() + 1) * sizeof(wchar_t)));
    // The Explorer reads it again, so that the terminals it opens have it.
    if (result == ERROR_SUCCESS && variables == kUserVariables)
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(kUserVariables), SMTO_ABORTIFHUNG, 1000, nullptr);
    return result;
}

bool IsFolder(const std::wstring& entry, const std::wstring& folder) { return _wcsicmp(entry.c_str(), folder.c_str()) == 0 || _wcsicmp(entry.c_str(), (folder + L"\\").c_str()) == 0; }

/// An empty name is the value of the key itself.
LSTATUS Write(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

/// If the command of this key opens an editor that is still there. The program is the first part of the command, in quotes.
bool OpensAnEditor(const std::wstring& key) {
    wchar_t value[1024] = {};
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, (key + L"\\command").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS) return false;
    const std::wstring command = value;
    std::error_code problem;
    return command.starts_with(L'"') && std::filesystem::is_regular_file(command.substr(1, command.find(L'"', 1) - 1), problem);
}

/// If this folder of the PATH, with its variables in it, has the command "next" of an editor that is still there.
bool HasCommand(const std::wstring& entry) {
    std::vector<wchar_t> whole(ExpandEnvironmentStringsW(entry.c_str(), nullptr, 0) + 1);
    ExpandEnvironmentStringsW(entry.c_str(), whole.data(), static_cast<DWORD>(whole.size()));
    const std::filesystem::path folder = whole.data();
    std::error_code problem;
    return folder.is_absolute() && std::filesystem::is_regular_file(folder / L"next.cmd", problem) && std::filesystem::is_regular_file(folder / L"../nexteditor.exe", problem);
}

std::string Describe(LSTATUS result) { return result == ERROR_SUCCESS ? "" : std::system_category().message(static_cast<int>(result)); }

} // namespace

std::string RegisterMenu(const std::filesystem::path& icon, const std::wstring& classes) {
    LSTATUS result = ERROR_SUCCESS;
    for (const Place& place : kPlaces) {
        const std::wstring key = KeyOf(classes, place);
        if (result == ERROR_SUCCESS) result = Write(key, nullptr, L"Open with NextEditor");
        if (result == ERROR_SUCCESS) result = Write(key, L"Icon", icon.wstring());
        if (result == ERROR_SUCCESS) result = Write(key + L"\\command", nullptr, OpenCommand(place.path));
    }
    return Describe(result);
}

std::string UnregisterMenu(const std::wstring& classes) {
    LSTATUS result = ERROR_SUCCESS;
    for (const Place& place : kPlaces)
        if (const LSTATUS one = RegDeleteTreeW(HKEY_CURRENT_USER, KeyOf(classes, place).c_str()); one != ERROR_SUCCESS && one != ERROR_FILE_NOT_FOUND) result = one;
    return Describe(result);
}

std::string RegisterWorkspaces(const std::filesystem::path& icon, const std::wstring& classes) {
    const std::wstring type = TypeKey(classes);
    LSTATUS result = Write(type, nullptr, L"NextEditor Workspace");
    if (result == ERROR_SUCCESS) result = Write(type + L"\\DefaultIcon", nullptr, icon.wstring());
    if (result == ERROR_SUCCESS) result = Write(type + L"\\shell\\open\\command", nullptr, OpenCommand(L"%1"));
    if (result == ERROR_SUCCESS) result = Write(EndingKey(classes), nullptr, kWorkspaceKeys[1] + 1); // without its first backslash
    TellExplorer(classes);
    return Describe(result);
}

std::string UnregisterWorkspaces(const std::wstring& classes) {
    LSTATUS result = ERROR_SUCCESS;
    for (const std::wstring& key : {EndingKey(classes), TypeKey(classes)})
        if (const LSTATUS one = RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str()); one != ERROR_SUCCESS && one != ERROR_FILE_NOT_FOUND) result = one;
    TellExplorer(classes);
    return Describe(result);
}

bool OpensWorkspaces(const std::wstring& classes) { return OpensAnEditor(TypeKey(classes) + L"\\shell\\open"); }

std::string AddToPath(const std::filesystem::path& folder, const std::wstring& variables) {
    const std::wstring name = std::filesystem::path(folder).make_preferred().wstring();
    UserPath path;
    LSTATUS result = ReadPath(variables, path);
    if (result == ERROR_SUCCESS && std::ranges::none_of(path.folders, [&](const std::wstring& entry) { return IsFolder(entry, name); })) {
        path.folders.push_back(name);
        result = WritePath(variables, path);
    }
    return Describe(result);
}

std::string RemoveFromPath(const std::filesystem::path& folder, const std::wstring& variables) {
    const std::wstring name = std::filesystem::path(folder).make_preferred().wstring();
    UserPath path;
    LSTATUS result = ReadPath(variables, path);
    if (result == ERROR_SUCCESS && std::erase_if(path.folders, [&](const std::wstring& entry) { return IsFolder(entry, name); })) result = WritePath(variables, path);
    return Describe(result);
}

std::string Register(const Registration& registration) {
    std::string problem = RegisterMenu(registration.icon, registration.classes);
    if (problem.empty()) problem = RegisterWorkspaces(registration.icon, registration.classes);
    return problem.empty() ? AddToPath(registration.commands, registration.variables) : problem;
}

std::string Unregister(const Registration& registration) {
    std::string problem = UnregisterMenu(registration.classes);
    if (problem.empty()) problem = UnregisterWorkspaces(registration.classes);
    return problem.empty() ? RemoveFromPath(registration.commands, registration.variables) : problem;
}

bool IsRegistered(const Registration& registration) {
    UserPath path;
    return std::ranges::all_of(kPlaces, [&](const Place& place) { return OpensAnEditor(KeyOf(registration.classes, place)); }) && ReadPath(registration.variables, path) == ERROR_SUCCESS &&
           std::ranges::any_of(path.folders, HasCommand);
}

} // namespace next

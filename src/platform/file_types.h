#pragma once
#include <filesystem>
#include <string>

namespace next {

/// Where Windows keeps the menus of files and folders, for the current user only.
inline constexpr const wchar_t* kUserClasses = L"Software\\Classes";

/// Puts "Open with NextEditor" in the menu that the Explorer shows for files and folders. Needs no administrator, and nothing
/// calls it without the person. Returns what went wrong, or nothing.
std::string RegisterMenu(const std::filesystem::path& icon, const std::wstring& classes = kUserClasses);
/// Takes back what RegisterMenu did.
std::string UnregisterMenu(const std::wstring& classes = kUserClasses);
/// Makes *.next-workspace a type of file of this editor, so that a double click opens the project. Same rules as RegisterMenu.
std::string RegisterWorkspaces(const std::filesystem::path& icon, const std::wstring& classes = kUserClasses);
std::string UnregisterWorkspaces(const std::wstring& classes = kUserClasses);
/// If a double click on a workspace opens an editor that is still there.
bool OpensWorkspaces(const std::wstring& classes = kUserClasses);
/// Where Windows keeps the variables of the current user.
inline constexpr const wchar_t* kUserVariables = L"Environment";

/// Puts a folder at the end of the PATH of the current user, once, so that new terminals find its programs. Returns what went
/// wrong, or nothing.
std::string AddToPath(const std::filesystem::path& folder, const std::wstring& variables = kUserVariables);
/// Takes the folder out of the PATH again.
std::string RemoveFromPath(const std::filesystem::path& folder, const std::wstring& variables = kUserVariables);

/// All of them together, and where Windows keeps them.
struct Registration {
    std::filesystem::path icon;
    /// Folder of the command "next".
    std::filesystem::path commands;
    std::wstring classes = kUserClasses;
    std::wstring variables = kUserVariables;
};
std::string Register(const Registration& registration);
std::string Unregister(const Registration& registration);
/// If the menu and the command open an editor that is still there: this one, or a copy of it in another folder. The workspaces
/// are asked for apart, because who registered an older version said yes to all but them.
bool IsRegistered(const Registration& registration);

} // namespace next

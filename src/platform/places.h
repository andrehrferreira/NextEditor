#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// End of the name of a program, and the name of the system in settings/editor-default.json.
#ifdef _WIN32
inline constexpr const char* kProgramEnding = ".exe";
inline constexpr const char* kSystem = "windows";
/// What stands before the path in the address of a file, such as file:///C:/a.txt or file:///home/a.txt.
inline constexpr std::string_view kFileStart = "file:///";
/// What who looks after the computer decided for Claude Code.
/// @ref https://code.claude.com/docs/en/managed-settings
inline constexpr const char* kClaudeRules = "C:/Program Files/ClaudeCode/managed-settings.json";
#else
inline constexpr const char* kProgramEnding = "";
inline constexpr const char* kSystem = "linux";
inline constexpr std::string_view kFileStart = "file://";
inline constexpr const char* kClaudeRules = "/etc/claude-code/managed-settings.json";
#endif

/// A variable of this process, empty when it has none.
std::string Variable(const std::string& name);
/// Every variable of this process, as NAME=value.
std::vector<std::string> AllVariables();
/// For this process, and for the programs that it starts from now on.
void SetVariable(const std::string& name, const std::string& value);
void ForgetVariable(const std::string& name);

/// Folder of the person, empty when the computer does not say it.
std::filesystem::path HomeFolder();
/// Where programs keep what they remember of the person: %APPDATA%, or ~/.config. Empty when the computer does not say it.
std::filesystem::path SettingsFolder();
/// Makes the folder for what the editor remembers, when it is missing, so that no other person can read it. The one of Windows is
/// so already.
void MakeOwnFolder(const std::filesystem::path& folder);
/// A folder, or a file, that is really there and not a link to another place.
bool IsPlain(const std::filesystem::path& path, bool isFolder);
/// Whether this whole path, written with /, can only be a file of this computer. Another computer would get the name and the password
/// hash of the person.
bool IsOnThisComputer(const std::string& path);
/// A path that a program of Git Bash can have written: its "/c/folder" is "c:/folder" on Windows. Linux has it as it is.
std::string FromGitBash(std::string path);
/// Two names of files as the system compares them, which on Windows is without the difference between large and small letters.
bool IsSameName(const std::filesystem::path& one, const std::filesystem::path& other);
/// A name in UTF-8 as the system compares it: in small letters on Windows, and as it is on Linux.
std::string AsCompared(std::string_view name);
/// Looks for a program by its name without an ending, in the folders of the variable PATH. Never in the current folder, which can be one
/// that the person only opened to read. Empty when there is none.
std::filesystem::path FindInPath(const std::string& name);
/// The same with the whole name of the file, for a program that is not an .exe on Windows, such as codex.cmd.
std::filesystem::path FindFileInPath(const std::string& name);

} // namespace next

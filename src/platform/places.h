#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// End of the name of a program.
#ifdef _WIN32
inline constexpr const char* kProgramEnding = ".exe";
#else
inline constexpr const char* kProgramEnding = "";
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
/// Looks for a program by its name without an ending, in the folders of the variable PATH. Never in the current folder, which can be one
/// that the person only opened to read. Empty when there is none.
std::filesystem::path FindInPath(const std::string& name);

} // namespace next

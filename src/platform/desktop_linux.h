#pragma once
#include <filesystem>
#include <string>

/// The one desktop entry of the editor, which the menu of the programs and the "Open with" of the file manager read.
/// @ref https://specifications.freedesktop.org/desktop-entry/latest/
namespace next {

inline constexpr const char* kDesktopFile = "nexteditor.desktop";

/// ~/.local/share/applications, or the one of XDG_DATA_HOME. Empty when the person has no folder.
std::filesystem::path ApplicationsFolder();
/// If the entry of this file starts this program.
bool StartsThisProgram(const std::filesystem::path& file);
/// If this file is an entry that the editor wrote.
bool IsOurEntry(const std::filesystem::path& file);
/// Writes it, and leaves alone one that already says the same about the program, the icon and the folder. An empty folder is
/// whichever the one there says. Returns the problem.
std::string WriteDesktopEntry(const std::filesystem::path& file, const std::filesystem::path& icon, const std::filesystem::path& folder);

} // namespace next

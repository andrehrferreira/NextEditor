#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// Who knows in which folder a shell is: its process, the one that its process started, or only the shell, which then writes it
/// to the terminal.
enum class FolderFrom { Process, Child, Text, Nobody };

/// A program that a new terminal can run.
struct ShellKind {
    std::string name;
    std::filesystem::path program;
    std::vector<std::string> arguments;
    FolderFrom folder = FolderFrom::Process;
};

/// What this computer has now, looked for again in each call: a program can go away while the editor is open. The names are
/// also the options of the setting "terminal.shell".
std::vector<ShellKind> FindShells();
/// The one of the setting, or the first one when this computer does not have it.
ShellKind UsualShell();

} // namespace next

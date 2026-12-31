#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace next {

inline constexpr const char* kWorkspaceEnding = ".next-workspace";

/// A file that names a project, of this editor or of VS Code: docs/specs/workspace-files.md.
struct WorkspaceFile {
    std::filesystem::path path;
    /// The first that it names. A window has only one.
    std::filesystem::path folder;
    /// The others, as they are in the file.
    std::vector<std::string> others;
    /// Settings of this editor, as JSON. Nobody has looked yet if they may count.
    std::string settings;
    /// Why it cannot be used, empty when it can.
    std::string problem;
};

/// By its name: *.next-workspace, or *.code-workspace of VS Code.
bool IsWorkspaceFile(const std::filesystem::path& file);
WorkspaceFile ReadWorkspace(const std::filesystem::path& file);
/// Returns what went wrong, empty when nothing did.
std::string WriteWorkspace(const std::filesystem::path& file, const std::filesystem::path& folder, const std::string& settings);
/// Beside the project and with its name.
std::filesystem::path ProposedWorkspace(const std::filesystem::path& folder);

} // namespace next

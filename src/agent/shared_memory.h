#pragma once
#include <filesystem>
#include <string>
#include <vector>

/// The notes that Claude Code writes for itself about a project, which it calls auto memory. It keeps them in the folder of the
/// account, so with another account it knew nothing of them. Here they are one folder of the editor for each project.
namespace next {

/// An account whose notes come along, with the folder that Claude Code has for it.
struct NotesOwner {
    std::string name;
    std::filesystem::path folder;
};

struct SharedNotes {
    /// For the setting autoMemoryDirectory. Empty is to leave Claude Code as it is.
    std::filesystem::path folder;
    /// How many notes came along now.
    int taken = 0;
    std::string problem;
};

/// The folder whose notes count here. Claude Code has the same ones for all folders and all worktrees of a repository.
std::filesystem::path NotesProject(const std::filesystem::path& folder);
/// The person or the project chose a place for the notes, in the settings of Claude Code.
bool HasOwnNotes(const std::filesystem::path& account, const std::filesystem::path& folder);
/// The folder in `store` for the notes about `folder`. What the accounts have and did not give yet is copied to it. Nothing there is
/// written over but the index, which only gets more lines, and nothing of the accounts is changed.
SharedNotes ShareNotes(const std::filesystem::path& store, const std::vector<NotesOwner>& owners, const std::filesystem::path& folder);

} // namespace next

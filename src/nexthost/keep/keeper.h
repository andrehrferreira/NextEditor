#pragma once
#include <filesystem>
#include <string>

/// The keeper of a program: a small process that holds its input and output while the windows come and go, so that a restart or a
/// crash of the editor does not end it. See docs/specs/nexthost.md, Keepers.
namespace next::keep {

struct KeeperOptions {
    /// The name that the window made up for it, of letters and digits.
    std::string id;
    /// Folder of what the editor remembers.
    std::filesystem::path store;
    /// The program whose windows may talk to it.
    std::filesystem::path editor;
    /// The keeper ends with this process, 0 for none, and it and what it started count as windows. Only a check has one.
    unsigned long owner = 0;
    /// Seconds without a window after which the program gets no more input, so that it ends after its answer. After as long again
    /// it is ended.
    double idle = 2 * 60 * 60;
};

/// Keeps one program until a window ends it, or until nobody came back for it. Returns the exit code of this process.
int RunKeeper(const KeeperOptions& options);

} // namespace next::keep

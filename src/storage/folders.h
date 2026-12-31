#pragma once
#include "platform/move_files.h"
#include "storage/tree.h"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace next {

/// Where to look for the caches and temporary files of a project: docs/specs/storage.md. Nothing here asks the person, and all of it
/// takes time, so it belongs on another thread.
struct StorageScope {
    std::filesystem::path project;
    /// The two folders of the settings, empty when they are not set.
    std::filesystem::path temporary, builds;
    /// More folders of the project, from it: "tools/old".
    std::vector<std::string> more;

    bool operator==(const StorageScope&) const = default;
};

enum class StorageKind {
    Folder,      ///< In the project
    Moved,       ///< A link in the project to the folder of a setting, made by Move
    Interrupted, ///< Put aside by a move that the end of the editor cut: only PutStorageBack is for it
    Old,         ///< What a move did not delete any more of the old folder
    Rest,        ///< Moved, but nothing in the project leads there
    Cache,       ///< What the editor gave to the programs of this project
    Shared,      ///< What the editor gave to those of all projects
};

struct StorageRow {
    StorageKind kind = StorageKind::Folder;
    /// From the project, or the name of the cache.
    std::string name;
    /// `place` is where the project looks for it, and `files` where they really are.
    std::filesystem::path place, files;
    /// Where Move takes it, empty when it goes nowhere.
    std::filesystem::path target;
    TreeSize size;
    /// Why the button does nothing, empty when it can be pressed.
    std::string noMove, noClean, noBack;
};

/// All of a project, without their sizes and the reasons.
std::vector<StorageRow> FindStorage(const StorageScope& scope, const std::atomic<bool>& isStopped);
/// Counts what is inside, and says what may be done with it.
void LookAtStorage(const StorageScope& scope, StorageRow& row, const std::atomic<bool>& isStopped);
/// Only says it, for a folder whose size is known.
void JudgeStorage(const StorageScope& scope, StorageRow& row);
/// "1.2 GB", counted as the Explorer of Windows does.
std::string StorageText(uint64_t bytes);

enum class StorageStep { Look, Copy, Compare, Aside, Link, Check, Delete };

/// What a work on another thread tells, and how it is stopped.
struct StorageWork {
    /// Its isStopped is the one of all the work.
    CopyWork copy;
    std::atomic<uint64_t> deleted = 0;
    std::atomic<StorageStep> step = StorageStep::Look;
    /// Called at the start of each step, for the tests.
    std::function<void(StorageStep)> onStep;
};

struct StorageResult {
    bool isDone = false;
    /// What went wrong. Also when it is done, when something of the old one stayed.
    std::string problem;
};
/// Each of them looks at the folder again before it touches it, and refuses it for the same reasons as above.
StorageResult MoveStorage(const StorageScope& scope, StorageRow row, StorageWork& work);
StorageResult CleanStorage(const StorageScope& scope, StorageRow row, StorageWork& work);
/// Gives a folder that an interrupted move put aside its place again.
StorageResult PutStorageBack(const StorageScope& scope, StorageRow row);

} // namespace next

#if !defined(_WIN32)

#include "storage/folders.h"
#include "platform/files.h"
#include "platform/move_files.h"
#include <format>

namespace next {
namespace {
namespace fs = std::filesystem;

fs::path AsidePath(const fs::path& place) {
    return place.parent_path() / (PathText(place.filename()) + ".next-aside");
}

} // namespace

std::vector<StorageRow> FindStorage(const StorageScope& scope, const std::atomic<bool>& isStopped) {
    std::vector<StorageRow> rows;
    if (scope.project.empty()) return rows;
    for (const FolderIn& entry : FoldersIn(scope.project)) {
        if (isStopped) break;
        const std::string name = PathText(entry.name);
        if (name != "build" && name != "zig-out" && name != ".zig-cache" && name != "node_modules" && name != "target") continue;
        StorageRow row;
        row.kind = entry.isLink ? StorageKind::Moved : StorageKind::Folder;
        row.name = name;
        row.place = scope.project / entry.name;
        row.files = entry.isLink ? TargetOf(row.place) : row.place;
        if (!scope.builds.empty() && row.kind == StorageKind::Folder) {
            row.target = scope.builds / PathFrom(NameOfFolder(scope.project)) / entry.name;
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

void LookAtStorage(const StorageScope& scope, StorageRow& row, const std::atomic<bool>& isStopped) {
    row.size = LookInside(row.files, isStopped);
    JudgeStorage(scope, row);
}

void JudgeStorage(const StorageScope& scope, StorageRow& row) {
    if (row.size.hasRepository) row.noClean = "Contains a git repository";
    if (scope.builds.empty() && row.kind == StorageKind::Folder) row.noMove = "No builds folder configured";
}

std::string StorageText(uint64_t bytes) {
    if (bytes < 1024) return std::format("{} B", bytes);
    if (bytes < 1024 * 1024) return std::format("{:.1f} KB", static_cast<double>(bytes) / 1024.0);
    if (bytes < 1024ull * 1024 * 1024) return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return std::format("{:.2f} GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
}

StorageResult MoveStorage(const StorageScope& scope, StorageRow row, StorageWork& work) {
    JudgeStorage(scope, row);
    if (!row.noMove.empty()) return {false, row.noMove};
    if (row.target.empty()) return {false, "No destination folder configured"};

    std::error_code ec;
    fs::create_directories(row.target.parent_path(), ec);
    if (ec) return {false, ec.message()};

    work.step = StorageStep::Copy;
    if (work.onStep) work.onStep(StorageStep::Copy);
    if (const std::string err = CopyOnDisk(row.place, row.target, work.copy); !err.empty()) {
        DeleteOnDisk(row.target);
        return {false, err};
    }

    work.step = StorageStep::Aside;
    if (work.onStep) work.onStep(StorageStep::Aside);
    const fs::path aside = AsidePath(row.place);
    if (const std::string err = MoveOnDisk(row.place, aside); !err.empty()) {
        return {false, err};
    }

    work.step = StorageStep::Link;
    if (work.onStep) work.onStep(StorageStep::Link);
    if (const std::string err = MakeJunction(row.place, row.target); !err.empty()) {
        MoveOnDisk(aside, row.place);
        return {false, err};
    }

    work.step = StorageStep::Delete;
    if (work.onStep) work.onStep(StorageStep::Delete);
    const std::string delErr = DeleteInside(aside, work.copy.isStopped, work.deleted);
    if (delErr.empty()) fs::remove(aside, ec);
    return {true, delErr};
}

StorageResult CleanStorage(const StorageScope& scope, StorageRow row, StorageWork& work) {
    JudgeStorage(scope, row);
    if (!row.noClean.empty()) return {false, row.noClean};
    work.step = StorageStep::Delete;
    const std::string err = DeleteInside(row.files, work.copy.isStopped, work.deleted);
    return {err.empty(), err};
}

StorageResult PutStorageBack(const StorageScope&, StorageRow row) {
    const fs::path aside = AsidePath(row.place);
    if (!IsThere(aside)) return {false, "Backup folder does not exist"};
    if (IsLink(row.place)) DeleteOne(row.place);
    const std::string err = MoveOnDisk(aside, row.place);
    return {err.empty(), err};
}

} // namespace next

#endif

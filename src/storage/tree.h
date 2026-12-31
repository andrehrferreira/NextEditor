#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// What is inside of a folder. What its links lead to is not looked at.
struct TreeSize {
    uint64_t files = 0, folders = 0, links = 0, bytes = 0;
    /// Seconds since 1970 of the newest file, 0 without files.
    int64_t newest = 0;
    /// A repository of git, or a worktree of one.
    bool hasRepository = false;
    /// Numbers of all names with their sizes, and of all names with their dates: two folders with the same ones hold the same.
    uint64_t names = 0, dates = 0;
    /// Why not all of it could be read, empty when all was. Then the numbers are only of a part.
    std::string problem;
};
TreeSize LookInside(const std::filesystem::path& folder, const std::atomic<bool>& isStopped);

struct FolderIn {
    std::filesystem::path name;
    bool isLink;
};
/// The folders in this one, with the links to folders. None when it cannot be read.
std::vector<FolderIn> FoldersIn(const std::filesystem::path& folder);

/// Deletes what is inside of a folder, which stays. The path has to be the real one, without a link in it. A link goes away, and what it leads to is not touched. Ends at the first thing that it
/// cannot delete, and at a repository of git. No part of the way to it can be swapped meanwhile. Returns what went wrong, empty when nothing did.
std::string DeleteInside(const std::filesystem::path& folder, const std::atomic<bool>& isStopped, std::atomic<uint64_t>& bytes);
/// Deletes a file, an empty folder, or a link without what it leads to. Returns what went wrong, also when it is not there.
std::string DeleteOne(const std::filesystem::path& path);

/// There is a file, a folder or a link with this name, also when the link leads nowhere.
bool IsThere(const std::filesystem::path& path);
bool IsLink(const std::filesystem::path& path);
/// Makes a junction, which needs no rights of an administrator. Returns what went wrong.
std::string MakeJunction(const std::filesystem::path& link, const std::filesystem::path& target);
/// Where a junction leads, empty when it is none.
std::filesystem::path TargetOf(const std::filesystem::path& junction);
/// Where it really is, with all links followed and the names as the disk has them. Empty when it is not there.
std::filesystem::path RealPath(const std::filesystem::path& path);
bool IsSamePath(const std::filesystem::path& one, const std::filesystem::path& other);
/// A program has something of it open. Windows gives no name to a folder in which something is open, not even the one that it has.
bool IsInUse(const std::filesystem::path& folder);

} // namespace next
